// audio.cpp -- milestone 13.  See audio.h and NOTES.md section 69.
//
// Everything the original did through Miles is here: the sound cache
// (`SoundCache`, `SoundProxy::OpenSoundFile @00756d70`), the two sets of samples
// (`SoundManager::PlaySoundSampleWithPriority @0071d550` for flat sounds and
// stereo files, `Play3DSoundSample @0071d7d0` for mono files with a place in the
// world), the pass that follows them
// (`UpdateSound3DPositionsAndVolumes @0071c9e0`), and the music stream
// (`OpenAndStartMusicStream @0071be10`).
//
// Two libraries of Miles' take part, and their sums are here too: `Mss32.dll`
// mixes the samples, and `miles/Mssfast.m3d`, the positional provider `bos.cfg`
// ships with, turns a sample's place into a volume and a pan.  Their functions
// have no names, so they are cited by address, as `Mss32.dll:21113f70`.

#include "audio.h"

#include "file.h"
#include "mp3.h"
#include "vfs.h"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

// MILESTONE 20.  MP3 is decoded by minimp3 (common/mp3.cpp) on every platform.
//
// It used to be decoded by macOS's AudioToolbox, which had two consequences
// this replaces: off Apple platforms -- including the Emscripten build the
// browser lane runs -- there was no decoder at all and every music track and
// every `loc-mis_*` speech line was silently skipped; and because
// `ExtAudioFileOpenURL` takes a *file URL*, even on macOS an MP3 that lives
// inside a `.bos` archive (which is all of the speech) could not be given to
// it.  minimp3 decodes from a byte buffer, so the archive members work too.
//
// The AudioToolbox path is kept, compiled out, for a macOS build that wants to
// A/B the two decoders: `make native CXXFLAGS+=-DFOT_MP3_AUDIOTOOLBOX=1`.
#if defined(FOT_MP3_AUDIOTOOLBOX) && defined(__APPLE__) && !defined(__EMSCRIPTEN__)
#define FOT_HAVE_AUDIOTOOLBOX 1
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace ft {

namespace {

std::string Lower(std::string s) {
    for (char& c : s) {
        c = (char)std::tolower((unsigned char)c);
    }
    return s;
}

bool EndsWith(const std::string& s, const char* suffix) {
    const size_t n = std::strlen(suffix);
    return s.size() >= n && Lower(s.substr(s.size() - n)) == Lower(std::string(suffix));
}

// --- the WAV reader -------------------------------------------------------
// RIFF/WAVE, format 1 (PCM, 8 or 16 bit) and 3 (float32); every file under
// sound/Game and sound/Ambient is one of those.  Written out rather than using
// SDL_LoadWAV so the offline (`--audio-dump`, no device) path and the wasm
// build need nothing from SDL but the device itself.
bool DecodeWav(const std::vector<uint8_t>& f, int* rate, int* channels,
               std::vector<int16_t>* out) {
    auto rd32 = [&](size_t o) -> uint32_t {
        return (uint32_t)f[o] | ((uint32_t)f[o + 1] << 8) | ((uint32_t)f[o + 2] << 16) |
               ((uint32_t)f[o + 3] << 24);
    };
    auto rd16 = [&](size_t o) -> uint16_t {
        return (uint16_t)((uint32_t)f[o] | ((uint32_t)f[o + 1] << 8));
    };
    if (f.size() < 44 || std::memcmp(f.data(), "RIFF", 4) != 0 ||
        std::memcmp(f.data() + 8, "WAVE", 4) != 0) {
        return false;
    }
    size_t p = 12;
    int fmt = 0, bits = 0;
    *rate = 0;
    *channels = 0;
    while (p + 8 <= f.size()) {
        const uint32_t size = rd32(p + 4);
        const char* id = (const char*)f.data() + p;
        const size_t body = p + 8;
        if (std::memcmp(id, "fmt ", 4) == 0 && body + 16 <= f.size()) {
            fmt = rd16(body);
            *channels = rd16(body + 2);
            *rate = (int)rd32(body + 4);
            bits = rd16(body + 14);
        } else if (std::memcmp(id, "data", 4) == 0) {
            const size_t n = std::min<size_t>(size, f.size() - body);
            if (*channels <= 0 || *rate <= 0) {
                return false;
            }
            if (fmt == 1 && bits == 16) {
                out->resize(n / 2);
                for (size_t i = 0; i < out->size(); ++i) {
                    (*out)[i] = (int16_t)rd16(body + i * 2);
                }
            } else if (fmt == 1 && bits == 8) {
                out->resize(n);
                for (size_t i = 0; i < n; ++i) {
                    (*out)[i] = (int16_t)(((int)f[body + i] - 128) << 8);
                }
            } else if (fmt == 3 && bits == 32) {
                out->resize(n / 4);
                for (size_t i = 0; i < out->size(); ++i) {
                    uint32_t u = rd32(body + i * 4);
                    float v;
                    std::memcpy(&v, &u, 4);
                    v = std::max(-1.0f, std::min(1.0f, v));
                    (*out)[i] = (int16_t)std::lrint(v * 32767.0f);
                }
            } else {
                return false;
            }
            return true;
        }
        p = body + size + (size & 1);
    }
    return false;
}

#ifdef FOT_HAVE_AUDIOTOOLBOX
// --- the MP3 reader -------------------------------------------------------
// No MP3 decoder ships in this tree and none is vendored (the FO2 lane has
// stb_vorbis, which is Ogg only).  macOS's own AudioToolbox decodes MPEG-1
// layer III, and game/Makefile already links -framework AudioToolbox for
// SDL2's CoreAudio backend, so that is the decoder.  See NOTES.md 69.7 for the
// non-Apple story.
bool DecodeMp3(const std::string& path, int rate, std::vector<int16_t>* out) {
    CFStringRef cfp =
        CFStringCreateWithCString(nullptr, path.c_str(), kCFStringEncodingUTF8);
    if (cfp == nullptr) {
        return false;
    }
    CFURLRef url =
        CFURLCreateWithFileSystemPath(nullptr, cfp, kCFURLPOSIXPathStyle, false);
    CFRelease(cfp);
    if (url == nullptr) {
        return false;
    }
    ExtAudioFileRef file = nullptr;
    OSStatus st = ExtAudioFileOpenURL(url, &file);
    CFRelease(url);
    if (st != noErr || file == nullptr) {
        return false;
    }
    AudioStreamBasicDescription d;
    std::memset(&d, 0, sizeof(d));
    d.mSampleRate = rate;
    d.mFormatID = kAudioFormatLinearPCM;
    d.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    d.mChannelsPerFrame = 2;
    d.mBitsPerChannel = 16;
    d.mFramesPerPacket = 1;
    d.mBytesPerFrame = 4;
    d.mBytesPerPacket = 4;
    if (ExtAudioFileSetProperty(file, kExtAudioFileProperty_ClientDataFormat,
                                sizeof(d), &d) != noErr) {
        ExtAudioFileDispose(file);
        return false;
    }
    std::vector<int16_t> buf(8192 * 2);
    for (;;) {
        AudioBufferList bl;
        bl.mNumberBuffers = 1;
        bl.mBuffers[0].mNumberChannels = 2;
        bl.mBuffers[0].mDataByteSize = (UInt32)(buf.size() * sizeof(int16_t));
        bl.mBuffers[0].mData = buf.data();
        UInt32 n = 8192;
        if (ExtAudioFileRead(file, &n, &bl) != noErr || n == 0) {
            break;
        }
        out->insert(out->end(), buf.begin(), buf.begin() + (size_t)n * 2);
    }
    ExtAudioFileDispose(file);
    return !out->empty();
}
#endif

// Linear resample to the device rate.  The clips are short effects; the
// original let Miles do this and the method is not recoverable, so this is the
// simplest thing that does not alias audibly.
void Resample(std::vector<int16_t>* pcm, int channels, int from, int to) {
    if (from == to || from <= 0 || channels <= 0 || pcm->empty()) {
        return;
    }
    const size_t inFrames = pcm->size() / (size_t)channels;
    const size_t outFrames =
        (size_t)((double)inFrames * (double)to / (double)from + 0.5);
    if (outFrames == 0) {
        pcm->clear();
        return;
    }
    std::vector<int16_t> out(outFrames * (size_t)channels);
    for (size_t i = 0; i < outFrames; ++i) {
        const double src = (double)i * (double)from / (double)to;
        const size_t i0 = (size_t)src;
        const size_t i1 = std::min(i0 + 1, inFrames - 1);
        const double t = src - (double)i0;
        for (int c = 0; c < channels; ++c) {
            const double a = (*pcm)[i0 * (size_t)channels + (size_t)c];
            const double b = (*pcm)[i1 * (size_t)channels + (size_t)c];
            out[i * (size_t)channels + (size_t)c] =
                (int16_t)std::lrint(a + (b - a) * t);
        }
    }
    *pcm = std::move(out);
}

// MILESTONE 15.  This was its own fopen; it is now the shared reader, so a
// sound whose index entry is a `.bos` handle rather than a real path decodes
// exactly the same way.
bool ReadFile(const std::string& path, std::vector<uint8_t>* out) {
    std::string err;
    return ft::ReadWholeFile(path, out, &err);
}

// Three sounds to a channel: `PlaySoundSampleWithPriority@0071d550` and
// `Play3DSoundSample@0071d7d0` both have it.
constexpr int kMaxPerChannel = 3;
// `InitMilesSoundDrivers@0071afb0` and `InitSound3DProvider@0071e370`.
constexpr int kPlainSamples = 15;
constexpr int kSpatialSamples = 15;

// The channels' distances, in metres, at 0x008b0fc0: full volume up to `ref`,
// nothing past `cutoff`.  `PlaySound@0071cfd0` reads them for every channel but
// 0 and 5, which use the caller's.
struct ChannelDistance {
    float ref, cutoff;
};
constexpr ChannelDistance kChannelDistance[kChannelCount] = {
    {0, 0},    // flat
    {7, 20},   // voice
    {15, 70},  // blast
    {15, 50},  // attack
    {7, 50},   // blow
    {0, 0},    // ambient
    {7, 20},   // object
    {24, 60},  // engine
    {5, 20},   // footstep
};

// What the provider gives a sample nobody set distances for
// (`Mssfast.m3d:22603100`).
constexpr float kDefaultRef = 1.0f, kDefaultCutoff = 200.0f;

// `UpdateViewportFocusAndClipRegions@0065b3b0` puts the listener five metres
// back from the point the view is centred on, along the camera's line of sight.
constexpr float kListenerBack = 5.0f;
constexpr float kInvSqrt3 = 0.57735026f;

// A pass over the sources happens when the view moves, and once a second
// (`SoundManager::UpdatePauseMenuMusicState@0071c1e0`).
constexpr int64_t kPassMs = 1000;

constexpr int kPanMiddle = 64;

// What Miles makes of a sample's volume and pan (`Mss32.dll:21113f70`).  Its
// volumes run to 127, but the game hands it its own 0..100 unscaled, for the
// sample and for the master, so nothing plays louder than 78/128.  The pan
// leaves the near side alone and fades the far one.
void SampleGains(int volume, int pan, int master, float* left, float* right) {
    const int v = std::max(0, std::min(127, volume)) * master / 127;
    auto side = [v](int p) {
        const int gain = (p < 63 ? p * 2 : 128) * v / 8;
        return static_cast<float>(gain >= 0x7f0 ? 0x7ff : gain) / 2048.0f;
    };
    *left = side(127 - pan);
    *right = side(pan);
}

int Percent(int v) { return std::max(0, std::min(100, v)); }

}  // namespace

Audio::Audio() : m_plain(kPlainSamples), m_spatial(kSpatialSamples) {}
Audio::~Audio() { Shutdown(); }

uint32_t Audio::NextRandom() {
    // `Random__GetRandomValueInFloatRange`'s generator, seen inline at
    // `MaybePlayRandomAmbientSound@004dcac0`, `SoundManager::OpenRandomAmbientMusicStream@0071b820`: the MSVC LCG, taking bits 16..30.
    m_rand = m_rand * 0x343fdu + 0x269ec3u;
    return (m_rand >> 16) & 0x7fffu;
}

void Audio::IndexTree(const std::string& dir, const std::string& prefix) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end;
         it.increment(ec)) {
        const std::string name = it->path().filename().string();
        const std::string full = dir + "/" + name;
        const std::string rel = prefix.empty() ? name : prefix + "/" + name;
        std::error_code sec;
        const std::filesystem::file_status st = std::filesystem::status(full, sec);
        if (sec) {
            continue;
        }
        if (std::filesystem::is_directory(st)) {
            IndexTree(full, rel);
        } else {
            // Later entries win, which is what makes the loose patch files in
            // data/core/sound/game override the archive copies once they are
            // extracted over the top.
            m_index[Lower(rel)] = full;
        }
    }
}

bool Audio::Init(const std::string& assetRoot, bool openDevice, bool capture,
                 std::string* err) {
    m_root = assetRoot;
    while (!m_root.empty() && m_root.back() == '/') {
        m_root.pop_back();
    }
    if (ft::VfsMounted()) {
        // The mounted `.bos` archives already carry `sound/`, `music/` and
        // `locale/` under exactly the names this index is keyed by.
        for (const char* prefix : {"sound/", "music/", "locale/"}) {
            ft::VfsEnumerate(prefix, "", [&](const std::string& key) {
                std::string handle;
                if (ft::VfsResolve(key, &handle)) m_index[key] = handle;
            });
        }
    } else {
        IndexTree(m_root + "/sound", "sound");
        IndexTree(m_root + "/music", "music");
        IndexTree(m_root + "/locale", "locale");
    }
    if (m_index.empty()) {
        if (err != nullptr) {
            *err = "no sound/ or music/ under " + m_root +
                   " (mount sound_0.bos and sound_amb.bos, or extract them and "
                   "copy data/core/music)";
        }
        return false;
    }
    if (openDevice) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            if (err != nullptr) {
                *err = std::string("SDL_InitSubSystem(AUDIO): ") + SDL_GetError();
            }
            return false;
        }
        SDL_AudioSpec want;
        SDL_zero(want);
        want.freq = kRate;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 1024;
        want.callback = &Audio::SDLCallback;
        want.userdata = this;
        SDL_AudioSpec have;
        m_devId = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (m_devId == 0) {
            if (err != nullptr) {
                *err = std::string("SDL_OpenAudioDevice: ") + SDL_GetError();
            }
            return false;
        }
        m_deviceOpen = true;
        SDL_PauseAudioDevice(m_devId, 0);
    } else {
        m_capture = capture;
    }
    m_enabled = true;
    return true;
}

void Audio::Shutdown() {
    if (m_deviceOpen) {
        SDL_CloseAudioDevice(m_devId);
        m_deviceOpen = false;
        m_devId = 0;
    }
    m_enabled = false;
}

void Audio::LoadConfig(const std::string& path) {
    std::vector<uint8_t> raw;
    if (!ReadFile(path, &raw)) {
        return;
    }
    const std::string text((const char*)raw.data(), raw.size());
    // bos.cfg is a list of `{key} = {value}` lines.
    size_t p = 0;
    while (p < text.size()) {
        size_t eol = text.find('\n', p);
        if (eol == std::string::npos) {
            eol = text.size();
        }
        const std::string line = text.substr(p, eol - p);
        p = eol + 1;
        const size_t k0 = line.find('{');
        const size_t k1 = line.find('}', k0 == std::string::npos ? 0 : k0);
        if (k0 == std::string::npos || k1 == std::string::npos) {
            continue;
        }
        const size_t v0 = line.find('{', k1);
        const size_t v1 = line.find('}', v0 == std::string::npos ? k1 : v0);
        if (v0 == std::string::npos || v1 == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(k0 + 1, k1 - k0 - 1);
        const std::string val = line.substr(v0 + 1, v1 - v0 - 1);
        const int n = Percent(std::atoi(val.c_str()));
        if (key == "sound.masterVolume") {
            m_vol.master = n;
        } else if (key == "sound.musicVolume") {
            m_vol.music = n;
        } else if (key == "sound.sfxVolume") {
            m_vol.sfx = n;
        } else if (key == "sound.speechVolume") {
            m_vol.speech = n;
        }
    }
}

std::string Audio::Resolve(const std::string& relPath) const {
    std::string key = Lower(relPath);
    for (char& c : key) {
        if (c == '\\') {
            c = '/';
        }
    }
    auto it = m_index.find(key);
    if (it != m_index.end()) {
        return it->second;
    }
    // The archive is inconsistent about ".WAV" vs ".wav" and some call sites
    // spell no extension at all; try both audio extensions.
    if (key.find('.') == std::string::npos ||
        (!EndsWith(key, ".wav") && !EndsWith(key, ".mp3"))) {
        for (const char* ext : {".wav", ".mp3"}) {
            it = m_index.find(key + ext);
            if (it != m_index.end()) {
                return it->second;
            }
        }
    }
    return std::string();
}

int Audio::CountVariants(const std::string& stem) const {
    int n = 0;
    while (n < 16 && !Resolve(stem + std::to_string(n + 1)).empty()) {
        ++n;
    }
    return n;
}

std::string Audio::PickVariant(const std::string& stem) {
    const int n = CountVariants(stem);
    if (n <= 0) {
        return Resolve(stem).empty() ? std::string() : stem;
    }
    // `MaybePlayRandomAmbientSound` picks with `(seed >> 16 & 0x7fff) % count`
    // (`MaybePlayRandomAmbientSound@004dcac0`); `Actor::PlayActorAttackSound` uses the same
    // generator for its Attack1..Attack4 pick.
    return stem + std::to_string((int)(NextRandom() % (uint32_t)n) + 1);
}

std::shared_ptr<AudioClip> Audio::LoadClip(const std::string& absPath) {
    auto it = m_cache.find(absPath);
    if (it != m_cache.end()) {
        return it->second;
    }
    auto clip = std::make_shared<AudioClip>();
    bool ok = false;
    if (EndsWith(absPath, ".mp3")) {
        // MILESTONE 20.  minimp3, from the bytes -- so a loose `core/music`
        // file and an MP3 member of a mounted `.bos` decode by the same path,
        // on macOS and in the browser alike.  This was the last placeholder in
        // the audio layer (NOTES.md 69.7, 78).
        std::vector<uint8_t> raw;
        int rate = 0, ch = 0;
        std::vector<int16_t> pcm;
        std::string err;
        if (ReadFile(absPath, &raw) && DecodeMp3Buffer(raw, &rate, &ch, &pcm, &err)) {
            const size_t frames = ch > 0 ? pcm.size() / (size_t)ch : 0;
            Resample(&pcm, ch, rate, kRate);
            clip->channels = ch;
            clip->pcm = std::move(pcm);
            ok = true;
            // One line per decoded track, once (a failed or successful load is
            // cached).  In the browser stdout is the only diagnostic there is,
            // and this is what the e2e asserts on to prove music is not silent.
            std::printf("audio: mp3 %s %d Hz %d ch %.2f s (%zu samples)\n",
                        absPath.c_str(), rate, ch, ch > 0 && rate > 0
                            ? (double)frames / (double)rate : 0.0,
                        clip->pcm.size());
            std::fflush(stdout);
        } else if (!raw.empty()) {
            std::fprintf(stderr, "audio: %s: %s\n", absPath.c_str(), err.c_str());
        }
#ifdef FOT_HAVE_AUDIOTOOLBOX
        if (!ok && !ft::IsVfsHandle(absPath)) {
            std::vector<int16_t> at;
            if (DecodeMp3(absPath, kRate, &at)) {
                clip->channels = 2;
                clip->pcm = std::move(at);
                ok = true;
            }
        }
#endif
    } else {
        std::vector<uint8_t> raw;
        int rate = 0, ch = 0;
        std::vector<int16_t> pcm;
        if (ReadFile(absPath, &raw) && DecodeWav(raw, &rate, &ch, &pcm)) {
            Resample(&pcm, ch, rate, kRate);
            clip->channels = ch;
            clip->pcm = std::move(pcm);
            ok = true;
        }
    }
    if (!ok) {
        clip.reset();
    }
    // A failed load is cached too, so a missing file is reported once.
    m_cache[absPath] = clip;
    m_cacheBytes += clip ? clip->pcm.size() * sizeof(int16_t) : 0;
    // `SoundCache` is refcounted and drops a sound when
    // the last proxy releases it; the eviction policy is not in the dump.  This
    // is the same effect by a simpler rule: over the budget, drop every cached
    // clip nothing is playing, keeping the one just loaded.  It matters because
    // a music track decodes to ~24 MB of PCM and a mission can walk through
    // several.
    constexpr size_t kCacheBudget = 192u * 1024u * 1024u;
    if (m_cacheBytes > kCacheBudget) {
        for (auto it = m_cache.begin(); it != m_cache.end();) {
            bool live = it->second == clip || it->second == m_music.clip;
            if (!live && it->second && it->second.use_count() <= 1) {
                m_cacheBytes -= it->second->pcm.size() * sizeof(int16_t);
                it = m_cache.erase(it);
            } else {
                ++it;
            }
        }
    }
    return clip;
}

// --- where a sound is, and how loud that makes it ---------------------------

void Audio::SetListener(float x, float y, float z) {
    // The camera looks along (1, -1, 1).
    const float back = kListenerBack * kInvSqrt3;
    const float lx = x - back, ly = y + back, lz = z - back;
    if (lx != m_lx || ly != m_ly || lz != m_lz) {
        m_lx = lx;
        m_ly = ly;
        m_lz = lz;
        m_listenerMoved = true;
    }
}

float Audio::DistanceTo(float x, float y, float z) const {
    const float dx = x - m_lx, dy = y - m_ly, dz = z - m_lz;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

int Audio::ChannelVolume(int channel) const {
    // `PlaySound@0071cfd0`: SoundManager+0x3d for channel 1, +0x41 for the
    // rest.  The master is Miles' own (see SampleGains), and music isn't a
    // channel at all.
    return channel == kChanVoice ? m_vol.speech : m_vol.sfx;
}

// `Mssfast.m3d:22601b90`, which the provider runs whenever a sample or the
// listener moves.  A plain sample is heard as the game set it.
void Audio::UpdateLevel(Sample& s, bool spatial) const {
    if (!spatial) {
        s.level = s.volume;
        return;
    }
    const float dx = s.x - m_lx, dy = s.y - m_ly, dz = s.z - m_lz;
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (d > s.cutoff) {
        s.level = 0;
        return;
    }
    // Six decibels for every doubling of the distance.
    float v = static_cast<float>(s.volume);
    const float ref = std::max(s.refDist, 0.0001f);
    if (d >= ref) v *= std::pow(10.0f, -0.3f * std::log2(d / ref));
    s.level = std::max(0, std::min(127, static_cast<int>(std::lround(v))));
    // Behind the listener, which faces (1, -1, 1).
    if (dx - dy + dz < 0) s.level = s.level * 71 / 100;
    if (d <= 0.0001f) {
        s.pan = kPanMiddle;
        return;
    }
    // The pan goes with the angle to the listener's right, (2, 0, -2)/3: the
    // game gives Miles an "up" that isn't square to the way it faces, and the
    // cross product comes out short, so a sound is never all on one side.  Miles
    // looks the angle up in a table with 1024 steps to the unit.
    const float side = (dx - dz) / d * (2.0f / 3.0f);
    const double angle = std::acos(std::lround((side + 1.0f) * 1024.0f) / 1024.0 - 1.0);
    s.pan = std::max(0, std::min(127, 127 - static_cast<int>(std::ceil(127.0 * angle / M_PI))));
}

// --- what plays -------------------------------------------------------------

bool Audio::Playing(const Source& s) {
    return s.sample != nullptr && s.sample->active && s.sample->serial == s.serial;
}

void Audio::StopSample(Source& s) {
    if (Playing(s)) s.sample->active = false;
    s.sample = nullptr;
}

Audio::Source* Audio::FindSource(int id) {
    if (id == kNoSource) return nullptr;
    for (Source& s : m_sources) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

void Audio::StartSample(Sample& slot, Source& s, int volume) {
    slot = Sample();
    slot.clip = s.clip;
    slot.active = true;
    slot.looping = s.looping;
    slot.channel = s.channel;
    slot.serial = ++m_serial;
    slot.volume = volume;
    slot.level = volume;
    s.sample = &slot;
    s.serial = slot.serial;
}

// `PlaySoundSampleWithPriority@0071d550`.
bool Audio::StartPlain(Source& s) {
    // The volume `PlaySound` worked out goes through the channel's once more,
    // so with the effects at 50 a sound with an owner starts at 25.  The next
    // pass puts a sound with a place right; a flat one stays quiet.
    const int volume = (s.id == kNoSource ? 100 : s.volume) * ChannelVolume(s.channel) / 100;
    if (volume == 0) return false;
    int live = 0;
    Sample* quietest = nullptr;
    for (Sample& slot : m_plain) {
        if (slot.active) {
            if (slot.channel == s.channel) {
                ++live;
                if (quietest == nullptr || slot.volume < quietest->volume) quietest = &slot;
            }
            if (live < kMaxPerChannel) continue;
            // "Too many sounds playing and this one has a low priority"
            if (s.channel == kChanAmbient || s.id == kNoSource || volume < quietest->volume) {
                return false;
            }
            StartSample(*quietest, s, volume);
            return true;
        }
        StartSample(slot, s, volume);
        return true;
    }
    return false;
}

// `Play3DSoundSample@0071d7d0`.
bool Audio::StartSpatial(Source& s) {
    const bool owned = s.id != kNoSource;
    if (owned && s.volume == 0) return false;   // out of range: the pass starts it
    // A sound with an owner is handed over at the volume `PlaySound` gave it,
    // which has the distance in it, and the provider then takes the distance
    // off again: such a sound falls off with the square.  A voice is handed
    // over at full volume.  So is a sound with no owner, but its slot never
    // gets the channel's distances and keeps the provider's.
    const int volume = s.channel == kChanVoice ? ChannelVolume(s.channel)
                       : owned                 ? s.volume
                                               : ChannelVolume(s.channel);
    auto start = [&](Sample& slot) {
        StartSample(slot, s, volume);
        slot.refDist = owned ? s.refDist : kDefaultRef;
        slot.cutoff = owned ? s.cutoff : kDefaultCutoff;
        slot.x = s.x;
        slot.y = s.y;
        slot.z = s.z;
        UpdateLevel(slot, true);
        return true;
    };
    int live = 0;
    Sample* farthest = nullptr;
    for (Sample& slot : m_spatial) {
        if (!slot.active) return start(slot);
        if (slot.channel == s.channel) {
            ++live;
            if (farthest == nullptr || DistanceTo(slot.x, slot.y, slot.z) >
                                           DistanceTo(farthest->x, farthest->y, farthest->z)) {
                farthest = &slot;
            }
        }
        if (live >= kMaxPerChannel) {
            // The original means to compare the new sound's distance too, but
            // compares the third one's.
            return owned && start(*farthest);
        }
    }
    return StartPlain(s);   // "No 3d sound samples available"
}

bool Audio::StartSource(Source& s) {
    // `SoundProxy::OpenSoundFile@00756d70` notes whether a file is stereo;
    // Miles only places mono ones.
    const bool spatial = s.positional && s.clip->channels == 1;
    if (!(spatial ? StartSpatial(s) : StartPlain(s))) return false;
    LogStart(s);
    return true;
}

void Audio::LogStart(const Source& s) {
    if (!m_log) return;
    LogEntry e;
    e.tick = m_tick;
    e.file = s.file;
    e.volume = s.sample != nullptr ? s.sample->level : 0;
    e.pan = s.sample != nullptr ? s.sample->pan : kPanMiddle;
    e.dist = s.positional ? DistanceTo(s.x, s.y, s.z) : 0.0f;
    e.channel = s.channel;
    e.why = s.why;
    m_logEntries.push_back(e);
    char at[48] = "flat";
    if (s.positional) std::snprintf(at, sizeof at, "at %.1f,%.1f,%.1f", s.x, s.y, s.z);
    std::printf("audio %6lld  %-44s vol=%3d pan=%3d dist=%5.1f ch=%d  %s  %s%s\n",
                static_cast<long long>(m_tick), s.file.c_str(), e.volume, e.pan, e.dist,
                s.channel, at, s.why,
                s.sample == nullptr ? " (waiting: out of range)" : s.looping ? " (loop)" : "");
}

bool Audio::Play(const SoundRequest& req) {
    if (!m_enabled || req.file.empty() || req.channel < 0 || req.channel >= kChannelCount) {
        return false;
    }
    const std::string abs = Resolve(req.file);
    if (abs.empty()) {
        // `SoundManager::PlaySoundByFilename`'s "File not found: %s"
        // (`SoundManager::PlaySoundByFilename@0071ccc0`).
        if (m_log) {
            std::fprintf(stderr, "audio: file not found: %s (%s)\n",
                         req.file.c_str(), req.why);
        }
        return false;
    }
    Source s;
    s.clip = LoadClip(abs);
    if (!s.clip) {
        if (m_log) {
            std::fprintf(stderr, "audio: could not decode %s\n", abs.c_str());
        }
        return false;
    }
    s.id = req.source;
    s.file = req.file;
    s.why = req.why;
    s.channel = req.channel;
    s.looping = req.looping && req.source != kNoSource;
    s.baseVolume = ChannelVolume(req.channel);
    s.volume = s.baseVolume;
    if (req.positional) {
        const bool own = req.channel == kChanFlat || req.channel == kChanAmbient;
        s.positional = true;
        s.x = req.x;
        s.y = req.y;
        s.z = req.z;
        s.refDist = own ? req.refDist : kChannelDistance[req.channel].ref;
        s.cutoff = own ? req.cutoff : kChannelDistance[req.channel].cutoff;
        const float d = DistanceTo(s.x, s.y, s.z);
        if (d > s.cutoff) {
            if (!s.looping) {
                if (m_log) {
                    std::fprintf(stderr, "audio: DROPPED (%.1f > cutoff %.1f) %s (%s) "
                                         "at %.1f,%.1f,%.1f  listener %.1f,%.1f,%.1f\n",
                                 d, s.cutoff, req.file.c_str(), req.why, req.x, req.y, req.z,
                                 m_lx, m_ly, m_lz);
                }
                return false;
            }
            s.volume = 0;
        } else if (d > s.refDist) {
            s.volume = static_cast<int>(s.refDist / d * static_cast<float>(s.baseVolume));
        }
    }

    if (m_deviceOpen) SDL_LockAudioDevice(m_devId);
    Source* record = &s;
    if (s.id != kNoSource) {
        record = FindSource(s.id);
        if (record != nullptr) {
            StopSample(*record);
            *record = s;
        } else {
            m_sources.push_back(s);
            record = &m_sources.back();
        }
    }
    bool ok = StartSource(*record);
    if (!ok && record->looping && record->volume == 0) {
        LogStart(*record);
        ok = true;
    } else if (!ok && m_log) {
        std::fprintf(stderr, "audio: REFUSED (channel %d is full) %s (%s)\n", req.channel,
                     req.file.c_str(), req.why);
    }
    if (m_deviceOpen) SDL_UnlockAudioDevice(m_devId);
    return ok;
}

bool Audio::PlayUi(const std::string& file, const char* why) {
    SoundRequest r;
    r.file = file;
    r.channel = kChanFlat;
    r.why = why;
    return Play(r);
}

void Audio::SetSourceVolume(int source, int percent) {
    Source* s = FindSource(source);
    if (s == nullptr) return;
    if (m_deviceOpen) SDL_LockAudioDevice(m_devId);
    s->volume = percent * ChannelVolume(s->channel) / 100;
    s->held = true;
    if (Playing(*s)) s->sample->volume = s->volume;
    if (m_deviceOpen) SDL_UnlockAudioDevice(m_devId);
}

void Audio::StopSource(int source) {
    Source* s = FindSource(source);
    if (s == nullptr) return;
    if (m_deviceOpen) SDL_LockAudioDevice(m_devId);
    StopSample(*s);
    m_sources.erase(m_sources.begin() + (s - m_sources.data()));
    if (m_deviceOpen) SDL_UnlockAudioDevice(m_devId);
}

void Audio::MoveSources(const std::function<bool(int source, float pos[3])>& where) {
    if (m_deviceOpen) SDL_LockAudioDevice(m_devId);
    for (Source& s : m_sources) {
        float p[3];
        if (!s.positional || !where(s.id, p)) continue;
        s.x = p[0];
        s.y = p[1];
        s.z = p[2];
        if (Playing(s)) {
            s.sample->x = s.x;
            s.sample->y = s.y;
            s.sample->z = s.z;
        }
    }
    if (m_deviceOpen) SDL_UnlockAudioDevice(m_devId);
}

void Audio::StopAll() {
    if (m_deviceOpen) SDL_LockAudioDevice(m_devId);
    for (Sample& s : m_plain) s.active = false;
    for (Sample& s : m_spatial) s.active = false;
    m_sources.clear();
    if (m_deviceOpen) SDL_UnlockAudioDevice(m_devId);
}

// `UpdateSound3DPositionsAndVolumes@0071c9e0`.
void Audio::UpdateSources() {
    for (size_t i = 0; i < m_sources.size();) {
        Source& s = m_sources[i];
        s.dist = DistanceTo(s.x, s.y, s.z);
        if (s.positional && s.dist > s.cutoff) StopSample(s);
        if (!s.looping && !Playing(s)) {
            m_sources.erase(m_sources.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    // Nearest first, so that when more than three ambient loops are in range
    // it is the far ones that stop.
    std::stable_sort(m_sources.begin(), m_sources.end(),
                     [](const Source& a, const Source& b) { return a.dist < b.dist; });
    int ambient = 0;
    for (Source& s : m_sources) {
        if (Playing(s)) {
            if (s.channel == kChanAmbient && ++ambient > kMaxPerChannel) StopSample(s);
        } else if (s.positional && s.looping && s.dist < s.cutoff && ambient < kMaxPerChannel) {
            s.volume = s.baseVolume;
            StartSource(s);
        }
    }
    // Miles follows the positional samples by itself.  A stereo file with a
    // place is the game's to follow, with a pan of its own that reaches from a
    // quarter to three quarters.
    for (Source& s : m_sources) {
        if (!s.positional || !Playing(s) || s.sample < m_plain.data() ||
            s.sample >= m_plain.data() + m_plain.size()) {
            continue;
        }
        // DEVIATION: the original puts the distance back even on a sound
        // `SetSoundVolumeById` looks after, until that is next called.
        if (!s.held) {
            s.volume = s.refDist <= s.dist
                           ? static_cast<int>(s.refDist / s.dist * static_cast<float>(s.baseVolume))
                           : s.baseVolume;
            s.sample->volume = s.volume;
        }
        const float across = (s.x - m_lx) - (s.y - m_ly) - (s.z - m_lz);
        s.sample->pan = static_cast<int>(
            32.0f * kInvSqrt3 * across / std::max(s.dist, 0.0001f) + 64.0f);
    }
}

bool Audio::PlayMusic(const std::string& name, int loopCount, const char* why) {
    if (!m_enabled) {
        return false;
    }
    const std::string abs = Resolve("music/" + name);
    if (abs.empty()) {
        if (m_log) {
            std::fprintf(stderr, "audio: no music %s\n", name.c_str());
        }
        return false;
    }
    auto clip = LoadClip(abs);
    if (!clip) {
        return false;
    }
    if (m_deviceOpen) {
        SDL_LockAudioDevice(m_devId);
    }
    m_music.clip = clip;
    m_music.pos = 0;
    m_music.loopsLeft = loopCount;
    m_music.active = true;
    m_musicName = name;
    if (m_deviceOpen) {
        SDL_UnlockAudioDevice(m_devId);
    }
    if (m_log) {
        LogEntry e;
        e.tick = m_tick;
        e.file = "music/" + name;
        e.volume = m_vol.music;
        e.pan = kPanMiddle;
        e.why = why;
        m_logEntries.push_back(e);
        std::printf("audio %6lld  %-44s vol=%3d music  %s\n", (long long)m_tick,
                    e.file.c_str(), e.volume, why);
    }
    return true;
}

bool Audio::PlayRandomMusic(const std::string& dir, const char* why) {
    // `OpenRandomAmbientMusicStream`: enumerate the directory, pick with the
    // LCG, and if the pick is the track that just played walk forward until it
    // is not.
    std::vector<std::string> names;
    const std::string prefix = Lower("music/" + dir + "/");
    for (const auto& kv : m_index) {
        if (kv.first.compare(0, prefix.size(), prefix) == 0 &&
            kv.first.find('/', prefix.size()) == std::string::npos &&
            (EndsWith(kv.first, ".mp3") || EndsWith(kv.first, ".wav"))) {
            names.push_back(kv.first.substr(6));  // drop "music/"
        }
    }
    if (names.empty()) {
        return false;
    }
    size_t i = (size_t)(NextRandom() % (uint32_t)names.size());
    for (size_t tries = 0; tries < names.size() && Lower(m_musicName) == names[i];
         ++tries) {
        i = (i + 1) % names.size();
    }
    return PlayMusic(names[i], 1, why);
}

void Audio::StopMusic() {
    if (m_deviceOpen) {
        SDL_LockAudioDevice(m_devId);
    }
    m_music.active = false;
    m_music.clip.reset();
    m_musicName.clear();
    if (m_deviceOpen) {
        SDL_UnlockAudioDevice(m_devId);
    }
}

void Audio::Update(int64_t deltaMs) {
    if (!m_enabled) {
        return;
    }
    if (m_deviceOpen) {
        SDL_LockAudioDevice(m_devId);
    }
    m_clockMs += deltaMs;
    if (m_listenerMoved || m_clockMs >= m_nextPassMs) {
        if (m_clockMs >= m_nextPassMs) m_nextPassMs = m_clockMs + kPassMs;
        m_listenerMoved = false;
        UpdateSources();
    }
    for (Sample& s : m_plain) {
        if (s.active) UpdateLevel(s, false);
    }
    for (Sample& s : m_spatial) {
        if (s.active) UpdateLevel(s, true);
    }
    if (m_deviceOpen) {
        SDL_UnlockAudioDevice(m_devId);
    } else if (m_capture) {
        MixOffline(deltaMs);
    } else {
        // Nobody is listening, but a sound still has to end for the next one
        // to get its slot.
        const size_t frames = static_cast<size_t>(deltaMs * kRate / 1000);
        for (Sample& s : m_plain) SkipSample(s, frames);
        for (Sample& s : m_spatial) SkipSample(s, frames);
    }
}

void Audio::SDLCallback(void* userdata, uint8_t* stream, int len) {
    Audio* self = (Audio*)userdata;
    std::memset(stream, 0, (size_t)len);
    self->MixInto((int16_t*)stream, len / 4);
}

void Audio::SkipSample(Sample& s, size_t frames) {
    if (!s.active) return;
    const size_t size = s.clip->pcm.size();
    s.pos += frames * static_cast<size_t>(s.clip->channels);
    if (s.pos < size) return;
    if (s.looping && size > 0) {
        s.pos %= size;
    } else {
        s.active = false;
    }
}

void Audio::MixSample(Sample& s, float* acc, int frames) const {
    if (!s.active) return;
    float gl = 0, gr = 0;
    SampleGains(s.level, s.pan, m_vol.master, &gl, &gr);
    if (gl <= 0 && gr <= 0) {
        SkipSample(s, static_cast<size_t>(frames));
        return;
    }
    const AudioClip& c = *s.clip;
    const size_t other = c.channels == 2 ? 1 : 0;
    for (int i = 0; i < frames; ++i) {
        if (s.pos + static_cast<size_t>(c.channels) > c.pcm.size()) {
            if (!s.looping || s.pos == 0) {
                s.active = false;
                break;
            }
            s.pos = 0;
        }
        acc[i * 2] += static_cast<float>(c.pcm[s.pos]) * gl;
        acc[i * 2 + 1] += static_cast<float>(c.pcm[s.pos + other]) * gr;
        s.pos += static_cast<size_t>(c.channels);
    }
}

void Audio::MixInto(int16_t* out, int frames) {
    std::vector<float> acc((size_t)frames * 2, 0.0f);
    for (Sample& s : m_plain) MixSample(s, acc.data(), frames);
    for (Sample& s : m_spatial) MixSample(s, acc.data(), frames);

    if (m_music.active && m_music.clip) {
        const AudioClip& c = *m_music.clip;
        // A stream is a sample too (`SoundManager::SetStreamPosition@0071c6b0`).
        float g = 0;
        SampleGains(m_vol.music, kPanMiddle, m_vol.master, &g, &g);
        for (int i = 0; i < frames; ++i) {
            if (m_music.pos + (size_t)c.channels > c.pcm.size()) {
                if (m_music.loopsLeft < 0 || --m_music.loopsLeft > 0) {
                    m_music.pos = 0;
                } else {
                    m_music.active = false;
                    break;
                }
            }
            acc[(size_t)i * 2] += (float)c.pcm[m_music.pos] * g;
            acc[(size_t)i * 2 + 1] +=
                (float)c.pcm[m_music.pos + (c.channels == 2 ? 1 : 0)] * g;
            m_music.pos += (size_t)c.channels;
        }
    }

    for (size_t i = 0; i < acc.size(); ++i) {
        const float s = std::max(-32768.0f, std::min(32767.0f, acc[i]));
        out[i] = (int16_t)std::lrint(s);
    }
}

void Audio::MixOffline(int64_t ms) {
    if (!m_capture || ms <= 0) {
        return;
    }
    const int frames = (int)((ms * kRate) / 1000);
    if (frames <= 0) {
        return;
    }
    const size_t at = m_dump.size();
    m_dump.resize(at + (size_t)frames * 2);
    MixInto(m_dump.data() + at, frames);
}

bool Audio::WriteDumpWav(const std::string& path, std::string* err) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        if (err != nullptr) {
            *err = "cannot write " + path;
        }
        return false;
    }
    const uint32_t dataBytes = (uint32_t)(m_dump.size() * 2);
    auto w32 = [&](uint32_t v) {
        uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16),
                        (uint8_t)(v >> 24)};
        std::fwrite(b, 1, 4, f);
    };
    auto w16 = [&](uint16_t v) {
        uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
        std::fwrite(b, 1, 2, f);
    };
    std::fwrite("RIFF", 1, 4, f);
    w32(36 + dataBytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16);
    w16(1);
    w16(2);
    w32(kRate);
    w32((uint32_t)kRate * 4);
    w16(4);
    w16(16);
    std::fwrite("data", 1, 4, f);
    w32(dataBytes);
    std::fwrite(m_dump.data(), 1, dataBytes, f);
    std::fclose(f);
    return true;
}

int Audio::CountDumpOnsets() const {
    // A 10 ms RMS envelope, and an onset wherever it jumps well above the
    // immediately preceding 80 ms and above a floor taken from the run's own
    // quiet quarter.  Comparing against the RECENT past rather than a peak or
    // a long average is what lets this find footsteps and shots under a
    // continuous ambient bed and a music stream.
    const size_t win = (size_t)(kRate / 100) * 2;   // 10 ms, stereo interleaved
    if (m_dump.size() < win * 16) {
        return 0;
    }
    std::vector<float> env;
    for (size_t i = 0; i + win <= m_dump.size(); i += win) {
        double e = 0;
        for (size_t j = 0; j < win; ++j) {
            const double s = m_dump[i + j];
            e += s * s;
        }
        env.push_back((float)std::sqrt(e / (double)win));
    }
    std::vector<float> sorted = env;
    std::sort(sorted.begin(), sorted.end());
    const float floorLevel = sorted[sorted.size() / 4];
    if (floorLevel < 1.0f && sorted.back() < 1.0f) {
        return 0;   // silence
    }
    const size_t look = 8;   // 80 ms
    int onsets = 0;
    bool armed = true;
    for (size_t i = look; i < env.size(); ++i) {
        double before = 0;
        for (size_t j = i - look; j < i; ++j) {
            before += env[j];
        }
        before /= (double)look;
        const float rise = (float)(before > 1.0 ? env[i] / before : 0.0);
        if (armed && rise > 1.8f && env[i] > floorLevel * 1.5f) {
            ++onsets;
            armed = false;
        } else if (!armed && rise < 1.2f) {
            armed = true;
        }
    }
    return onsets;
}

}  // namespace ft
