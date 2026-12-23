// audio.h -- milestone 13: sound and music.
//
// The original used the Miles Sound System (`Mss32.dll`, the `_AIL_*` imports
// all over `SoundManager::*` in the Ghidra export).  Miles is gone, so this is
// SDL2's raw audio device plus the mixer below.  The rules for what plays --
// the distances, one sound per source, three per channel, the volumes -- are
// ported from `phoenix/sound/sound_manager.cpp`.  How loud that ends up on each
// side is Miles' arithmetic, from `Mss32.dll` and the positional provider the
// game ships as its default.  Both are cited at the point of use in audio.cpp.
//
// Nothing here talks to Scene; the caller passes world coordinates and a file
// name, exactly as `SoundManager::PlaySound @0071cfd0` does.

#ifndef FOTGAME_AUDIO_H
#define FOTGAME_AUDIO_H

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ft {

// `SoundManager::PlaySound@0071cfd0`'s last argument.  The original is an int
// with no names; these come from what each call site passes.  A channel picks
// the volume, the pair of distances, and which sounds compete for the same
// three slots.
enum SoundChannel {
    // Interface clicks and other sounds with no place in the world.
    kChanFlat = 0,
    // A unit's voice, speech and the Play Wav action.  The only channel on the
    // speech volume.
    kChanVoice = 1,
    // CombatFX::SoundRelated1@00596f00, Trap::DetonateTrap@005d1190 and a
    // ricochet.
    kChanBlast = 2,
    // Actor::PlayActorAttackSound@00562910 and the vehicles' guns.
    kChanAttack = 3,
    // Actor::PlayWeaponSound@00566000 (what a hit sounds like),
    // PlayBodyFallSound@00566990, vehicles, and scenery breaking.
    kChanBlow = 4,
    // Ambient sounds and humming scenery.  Carries its own distances.
    kChanAmbient = 5,
    // Doors, containers, switches, power nodes, and an actor's own
    // Actor::SoundRelated1@00561000 sounds, such as reloading.
    kChanObject = 6,
    // A vehicle's engine and tyres: Vehicle::SoundRelated1@005899d0.
    kChanEngine = 7,
    // Footsteps: Actor::SomethingElseSoundRelated@00563c70.
    kChanFootstep = 8,
    kChannelCount = 9,
};

// `PlaySound`'s `entity_id`: who makes the sound.  A new sound cuts off the
// same source's last one, whatever the channel.  0 is nobody: such sounds may
// overlap, can't loop, and never push another sound out.
constexpr int kNoSource = 0;
constexpr int kSpeechSource = 0x12fd1;  // ResolveAndPlayForcedSpeechForEntity@004fb2b0
// PORT ADDITION: an effect that is a CombatFX entity in the original and has no
// entity here still needs a source of its own.
constexpr int kEffectSource = 1 << 20;
// The original passes the entity's own index, which starts at 1.
constexpr int EntitySource(int index) { return index + 1; }

// The four volumes of `bos.cfg` -- `{sound.masterVolume}`, `{sound.musicVolume}`,
// `{sound.sfxVolume}`, `{sound.speechVolume}`, all 0..100.  They are
// SoundManager+0x45, +0x39, +0x41 and +0x3d, all set to 100 by the
// constructor.
struct Volumes {
    int master = 100;
    int music = 60;    // bos.cfg ships 60
    int sfx = 100;
    int speech = 100;
};

// One decoded clip, always 16-bit signed at the device rate.  `channels` is 1
// or 2; a mono clip is panned, a stereo one is played as-is.
struct AudioClip {
    int channels = 1;
    std::vector<int16_t> pcm;  // interleaved
    size_t Frames() const { return channels ? pcm.size() / (size_t)channels : 0; }
};

// A request, mirroring `SoundManager::PlaySound`'s argument list.
struct SoundRequest {
    std::string file;          // "sound/game/riflesingle1.wav", asset-relative
    int source = kNoSource;    // PlaySound's `entity_id`
    bool positional = false;   // false is `PlaySoundByFilename@0071ccc0`
    float x = 0, y = 0, z = 0; // metres
    float refDist = 0;         // these two count on channels 0 and 5 only; the
    float cutoff = 0;          // others have their own pair (see audio.cpp)
    bool looping = false;
    int channel = kChanFlat;
    const char* why = "";      // for --audio-log only
};

// The mixer.  One instance, owned by main.cpp.
class Audio {
  public:
    Audio();
    ~Audio();

    // `soundRoot` is the directory that holds `sound/` and `music/` -- the
    // same value as --assets.  Opening the device is optional: a headless run
    // with --audio-dump mixes into a buffer instead and never touches SDL.
    // `capture` makes a device-less run accumulate its mix for --audio-dump;
    // without it a headless run mixes nothing and costs nothing.
    bool Init(const std::string& assetRoot, bool openDevice, bool capture,
              std::string* err);
    void Shutdown();

    bool Enabled() const { return m_enabled; }
    void SetLog(bool on) { m_log = on; }
    void SetVolumes(const Volumes& v) { m_vol = v; }
    const Volumes& GetVolumes() const { return m_vol; }
    // bos.cfg's `{key} = {value}` lines.
    void LoadConfig(const std::string& path);

    // The point the view is centred on, in metres.
    // `SoundManager::Set3DListenerOrientation@0071e580`; the listener itself
    // hangs back from it (see audio.cpp).
    void SetListener(float x, float y, float z);

    // `SoundManager::PlaySound` / `PlaySoundByFilename`.  Returns false if the
    // file could not be resolved, a one-shot is out of range, or there was no
    // slot for it.  A loop that is out of range waits, and counts as played.
    bool Play(const SoundRequest& req);
    // Convenience for the non-positional case.
    bool PlayUi(const std::string& file, const char* why);

    // `SetSoundVolumeById@0071dce0`: `percent` of the channel's volume, whatever
    // the distance.
    void SetSourceVolume(int source, int percent);
    // `StopActiveSoundForHandle`: this source's sound ends here.
    void StopSource(int source);
    // Whether the source still has a sound: one that is playing, or a loop
    // waiting to be in range.
    bool HasSound(int source) { return FindSource(source) != nullptr; }
    // `SetSound3DParametersById@0071ddd0`: a source that moves takes its sound
    // along.  `where` fills in the source's position, or returns false to leave
    // it alone.
    void MoveSources(const std::function<bool(int source, float pos[3])>& where);
    // `StopAndDestroyAllSounds@0071d400`: a mission is over.  Leaves the music.
    void StopAll();

    // `SoundManager::OpenAndStartMusicStream @0071be10` -- `name` is relative
    // to the music directory, e.g. "battle/MX_BA_GEN.MP3".  loop < 0 loops for
    // ever.
    bool PlayMusic(const std::string& name, int loopCount, const char* why);
    // `SoundManager::OpenRandomAmbientMusicStream @0071b820`: pick a random
    // track out of `dir`, never the one that just played.
    bool PlayRandomMusic(const std::string& dir, const char* why);
    void StopMusic();
    const std::string& CurrentMusic() const { return m_musicName; }

    // `SoundManager::UpdateSound3DPositionsAndVolumes @0071c9e0`, plus the
    // stream pump.  `deltaMs` is the frame's own step, so a headless fixed-step
    // run and a live one behave the same.
    void Update(int64_t deltaMs);

    // Resolution, case-insensitively, against the asset tree.  Returns "" when
    // there is no such file.  Public because the sound-name reconstructions in
    // audio_names.cpp probe for variants.
    std::string Resolve(const std::string& relPath) const;
    // How many `<stem><n>.wav` variants exist, n from 1.  0 means only the
    // bare stem (or nothing).
    int CountVariants(const std::string& stem) const;
    // Deterministic pick of one variant, using the mixer's own LCG -- the
    // original's `seed = seed * 0x343fd + 0x269ec3; (seed >> 16) & 0x7fff`
    // (`SoundManager::OpenRandomAmbientMusicStream@0071b820`, `MaybePlayRandomAmbientSound@004dcac0`).
    std::string PickVariant(const std::string& stem);
    void SeedRandom(uint32_t s) { m_rand = s; }
    uint32_t NextRandom();

    // --audio-dump: mix `ms` more milliseconds into the capture buffer.  Only
    // meaningful when Init() was called with openDevice == false.
    void MixOffline(int64_t ms);
    bool WriteDumpWav(const std::string& path, std::string* err);
    int64_t DumpFrames() const { return (int64_t)m_dump.size() / 2; }
    // Onsets in the captured mix: a short-window RMS that crosses up through
    // the threshold.  The audio checks report this.
    int CountDumpOnsets() const;

    // The log, for the verifier.  Each entry is one PlaySound.
    struct LogEntry {
        int64_t tick = 0;
        std::string file;
        int volume = 0;     // after the distance, on Miles' 0..127 scale
        int pan = 0;        // 0 left .. 64 middle .. 127 right
        float dist = 0;     // from the listener, metres; 0 for a flat sound
        int channel = 0;
        std::string why;
    };
    const std::vector<LogEntry>& Log() const { return m_logEntries; }
    void SetTick(int64_t t) { m_tick = t; }

    // Device rate.  Everything is resampled to it at load.
    static constexpr int kRate = 44100;

  private:
    // One of Miles' samples: a slot that plays one clip.
    struct Sample {
        std::shared_ptr<AudioClip> clip;
        size_t pos = 0;
        bool active = false;
        bool looping = false;
        int channel = 0;
        uint32_t serial = 0;    // tells this sound from the slot's next one
        int volume = 0;         // what the game set, 0..100
        int level = 0;          // what is heard, after the distance, 0..127
        int pan = 64;           // 0 left .. 64 middle .. 127 right
        // The positional slots' own.
        float x = 0, y = 0, z = 0;
        float refDist = 1, cutoff = 200;
    };
    // A sound with an owner: one record of the list at 0x008be2f4.  A loop's
    // record outlives its sample, so it can come back into range.
    struct Source {
        int id = kNoSource;
        std::string file;
        const char* why = "";
        std::shared_ptr<AudioClip> clip;
        bool positional = false;
        bool looping = false;
        float x = 0, y = 0, z = 0;
        float refDist = 0, cutoff = 0;
        float dist = 0;
        int channel = 0;
        int baseVolume = 0;     // the channel's volume when it was played
        int volume = 0;
        bool held = false;      // SetSourceVolume has the last word
        Sample* sample = nullptr;
        uint32_t serial = 0;
    };
    struct MusicStream {
        std::shared_ptr<AudioClip> clip;
        size_t pos = 0;
        int loopsLeft = 0;   // < 0 == forever
        bool active = false;
    };

    std::shared_ptr<AudioClip> LoadClip(const std::string& absPath);
    void IndexTree(const std::string& dir, const std::string& prefix);
    void MixInto(int16_t* out, int frames);
    static void SDLCallback(void* userdata, uint8_t* stream, int len);
    void MixSample(Sample& s, float* acc, int frames) const;
    static void SkipSample(Sample& s, size_t frames);
    int ChannelVolume(int channel) const;
    float DistanceTo(float x, float y, float z) const;
    void UpdateLevel(Sample& s, bool spatial) const;
    static bool Playing(const Source& s);
    static void StopSample(Source& s);
    Source* FindSource(int id);
    bool StartSource(Source& s);
    bool StartPlain(Source& s);
    bool StartSpatial(Source& s);
    void StartSample(Sample& slot, Source& s, int volume);
    void UpdateSources();
    void LogStart(const Source& s);

    bool m_enabled = false;
    bool m_deviceOpen = false;
    bool m_log = false;
    std::string m_root;
    Volumes m_vol;
    uint32_t m_devId = 0;

    // lowercase asset-relative path -> real absolute path
    std::map<std::string, std::string> m_index;

    std::map<std::string, std::shared_ptr<AudioClip>> m_cache;
    size_t m_cacheBytes = 0;
    std::vector<Sample> m_plain;     // flat sounds and stereo files
    std::vector<Sample> m_spatial;   // mono files with a place in the world
    std::vector<Source> m_sources;
    uint32_t m_serial = 0;
    MusicStream m_music;
    std::string m_musicName;

    float m_lx = 0, m_ly = 0, m_lz = 0;   // the listener, metres
    bool m_listenerMoved = true;
    int64_t m_clockMs = 0;
    int64_t m_nextPassMs = 0;

    uint32_t m_rand = 1;
    int64_t m_tick = 0;
    std::vector<LogEntry> m_logEntries;
    std::vector<int16_t> m_dump;   // stereo, device rate
    bool m_capture = false;
};

}  // namespace ft

#endif  // FOTGAME_AUDIO_H
