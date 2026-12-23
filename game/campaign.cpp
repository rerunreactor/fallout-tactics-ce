// campaign.cpp -- see campaign.h for the provenance of every field.

#include "campaign.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "file.h"
#include "stream.h"
#include "zar.h"

namespace game {
namespace {

using ft::Reader;

std::string Lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

// ---------------------------------------------------------------------------
// The 8-bit Windows BMP the campaign carries as its world map picture.  This
// is `WriteBitmapToDeviceTimed`'s payload; the original hands it to the OS,
// so nothing about the decode is in the dumps -- it is a plain BI_RGB DIB and
// is read as one here.
// ---------------------------------------------------------------------------
bool DecodeBmpGrey(const uint8_t* p, size_t n, WorldTerrain* out) {
    if (n < 54 || p[0] != 'B' || p[1] != 'M') return false;
    auto u32 = [&](size_t o) {
        return static_cast<uint32_t>(p[o]) | (static_cast<uint32_t>(p[o + 1]) << 8) |
               (static_cast<uint32_t>(p[o + 2]) << 16) | (static_cast<uint32_t>(p[o + 3]) << 24);
    };
    auto u16 = [&](size_t o) {
        return static_cast<uint32_t>(p[o]) | (static_cast<uint32_t>(p[o + 1]) << 8);
    };
    const uint32_t dataOff = u32(10);
    const uint32_t hdrSize = u32(14);
    const int32_t w = static_cast<int32_t>(u32(18));
    const int32_t h = static_cast<int32_t>(u32(22));
    const uint32_t bpp = u16(28);
    const uint32_t comp = u32(30);
    if (w <= 0 || h == 0 || comp != 0 || (bpp != 8 && bpp != 24 && bpp != 32)) return false;
    const bool bottomUp = h > 0;
    const int32_t hh = bottomUp ? h : -h;
    const size_t stride = ((static_cast<size_t>(w) * bpp / 8) + 3) & ~size_t(3);
    if (dataOff + stride * static_cast<size_t>(hh) > n) return false;

    uint32_t pal[256];
    std::memset(pal, 0, sizeof(pal));
    if (bpp == 8) {
        const size_t po = 14 + hdrSize;
        uint32_t entries = u32(46);
        if (entries == 0 || entries > 256) entries = 256;
        for (uint32_t i = 0; i < entries && po + i * 4 + 3 < n; ++i) {
            pal[i] = 0xFF000000u | (static_cast<uint32_t>(p[po + i * 4 + 2]) << 16) |
                     (static_cast<uint32_t>(p[po + i * 4 + 1]) << 8) |
                     static_cast<uint32_t>(p[po + i * 4 + 0]);
        }
    }

    out->w = w;
    out->h = hh;
    out->grey.assign(static_cast<size_t>(w) * hh, 0);
    for (int32_t y = 0; y < hh; ++y) {
        const size_t src = dataOff + stride * static_cast<size_t>(bottomUp ? (hh - 1 - y) : y);
        uint8_t* dst = out->grey.data() + static_cast<size_t>(y) * w;
        for (int32_t x = 0; x < w; ++x) {
            uint32_t c;
            if (bpp == 8) {
                c = pal[p[src + x]];
            } else {
                const size_t o = src + static_cast<size_t>(x) * (bpp / 8);
                c = 0xFF000000u | (static_cast<uint32_t>(p[o + 2]) << 16) |
                    (static_cast<uint32_t>(p[o + 1]) << 8) | static_cast<uint32_t>(p[o]);
            }
            // The shipped bitmap is greyscale; the green channel is the value
            // `WWorldWindow::Update` divides by 255.
            dst[x] = static_cast<uint8_t>((c >> 8) & 0xFF);
        }
    }
    out->ok = true;
    return true;
}

// `<zar>` skip: the same fields common/zar.cpp reads, without decoding.
bool SkipZar(Reader& r, int32_t* wOut, int32_t* hOut) {
    std::string tag;
    int32_t v = 0;
    r.FormatToken(&tag, &v);
    if (tag != "<zar>" || v < 2 || v > 4) return false;
    const int32_t w = r.I32(), h = r.I32();
    if (wOut) *wOut = w;
    if (hOut) *hOut = h;
    if (r.U8() != 0) {
        const uint32_t n = r.U32();
        if (n > 256) return false;
        r.Take(static_cast<size_t>(n) * 4);
        if (v > 3) r.U8();
    }
    const uint32_t ds = r.U32();
    return r.Take(ds) != nullptr && !r.Failed();
}

}  // namespace

// ===========================================================================
// CampaignFile
// ===========================================================================
bool CampaignFile::Load(const std::string& path, std::string* errorOut) {
    std::vector<uint8_t> rawKeep;
    if (!ft::ReadWholeFile(path, &rawKeep, errorOut)) return false;
    const std::vector<uint8_t>& raw = rawKeep;
    Reader r(raw);

    std::string tag;
    int32_t v = 0;
    r.FormatToken(&tag, &v);
    if (tag != "<campaign>") {
        *errorOut = "not a campaign file: tag='" + tag + "'";
        return false;
    }
    fileVersion = v;

    // Campaign::SaveCampaignProperties, field for field.
    const uint8_t headerOnly = r.U8();
    if (headerOnly == 0) {
        gridW = r.I32();
        gridH = r.I32();
        tilePx = r.I32();
        if (gridW <= 0 || gridH <= 0 || gridW > 4096 || gridH > 4096) {
            *errorOut = "implausible campaign grid";
            return false;
        }
        tiles.resize(static_cast<size_t>(gridW) * gridH);
        for (int32_t x = 0; x < gridW; ++x) {
            for (int32_t y = 0; y < gridH; ++y) {
                CampaignTile& t = tiles[static_cast<size_t>(x) * gridH + y];
                std::string tt;
                int32_t tv = 0;
                r.FormatToken(&tt, &tv);
                if (tt != "<campaign_tile>") {
                    *errorOut = "expected <campaign_tile> at " + std::to_string(x) + "," +
                                std::to_string(y) + " got '" + tt + "'";
                    return false;
                }
                auto ints = [&](std::vector<int32_t>* out) {
                    const int32_t n = r.I32();
                    if (n < 0 || n > 100000) {
                        r.Fail("bad tile array");
                        return;
                    }
                    out->resize(static_cast<size_t>(n));
                    for (int32_t i = 0; i < n; ++i) (*out)[i] = r.I32();
                };
                ints(&t.forceChance);
                ints(&t.specialChance);
                ints(&t.landscapeChance);
                if (r.U8() != 0) {
                    t.hasArt = true;
                    t.artOffset = r.Pos();
                    if (!SkipZar(r, &t.artW, &t.artH)) {
                        *errorOut = "bad <zar> in campaign tile";
                        return false;
                    }
                    t.artSize = r.Pos() - t.artOffset;
                }
                if (r.Failed()) {
                    *errorOut = "truncated campaign tiles";
                    return false;
                }
            }
        }
        if (r.U8() != 0) {
            // WriteBitmapToDeviceTimed: a bare Windows BMP, its own header
            // giving its length.
            const size_t at = r.Pos();
            if (at + 6 > raw.size()) {
                *errorOut = "truncated world map bitmap";
                return false;
            }
            const uint32_t bmpSize = static_cast<uint32_t>(raw[at + 2]) |
                                     (static_cast<uint32_t>(raw[at + 3]) << 8) |
                                     (static_cast<uint32_t>(raw[at + 4]) << 16) |
                                     (static_cast<uint32_t>(raw[at + 5]) << 24);
            if (raw[at] != 'B' || raw[at + 1] != 'M' || at + bmpSize > raw.size()) {
                *errorOut = "world map bitmap is not a BMP";
                return false;
            }
            DecodeBmpGrey(raw.data() + at, bmpSize, &terrain);
            r.Seek(at + bmpSize);
        }
    } else {
        r.LengthPrefixedString();
    }

    // The second grid header and the per-tile fog word (Campaign+0x1ad, the
    // element at tile+0x00).
    const int32_t w2 = r.I32(), h2 = r.I32();
    for (int32_t x = 0; x < w2; ++x) {
        for (int32_t y = 0; y < h2; ++y) {
            const int32_t v = r.I32();
            if (x < gridW && y < gridH) tiles[static_cast<size_t>(x) * gridH + y].fog = v;
        }
    }

    startMission = r.LengthPrefixedString();
    r.I32();                  // Campaign+0x1c
    r.I32();                  // Campaign+0x48 (int64, low)
    r.I32();                  // Campaign+0x4c (high)
    const int32_t nStringFiles = r.I32();
    (void)nStringFiles;       // always 0 in the shipped file; the list follows only if non-zero

    // varTableHeader 1
    {
        std::string vt;
        int32_t vv = 0;
        r.FormatToken(&vt, &vv);
        if (vt != "varTableHeader") {
            *errorOut = "expected varTableHeader, got '" + vt + "'";
            return false;
        }
        // Names first, then values: the same two vectors
        // `VarTable::SaveVarTableProperties @00500b50` writes into a save, where
        // a shipped save settles the order (see `WriteCampaignSection` in
        // campaign_save.cpp).  bos.cam's table is empty, so only a custom
        // campaign with variables tells the two orders apart.
        const int32_t nn = r.I32();
        for (int32_t i = 0; i < nn; ++i) varNames.push_back(r.LengthPrefixedString());
        const int32_t nv = r.I32();
        for (int32_t i = 0; i < nv; ++i) varValues.push_back(r.LengthPrefixedString());
    }

    auto f32 = [&]() {
        const uint32_t u = r.U32();
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    };
    viewX = f32();
    viewY = f32();
    squadX = f32();
    squadY = f32();

    ft::Esh esh;
    std::string eerr;

    const int32_t nCores = r.I32();
    for (int32_t i = 0; i < nCores; ++i) {
        if (!esh.Read(r, &eerr)) {
            *errorOut = "core mission " + std::to_string(i) + ": " + eerr;
            return false;
        }
        CoreMission c;
        esh.GetString("Name", &c.nameKey);
        esh.GetString("MissionFile", &c.misPath);
        esh.GetInt("Loc x", &c.locX);
        esh.GetInt("Loc y", &c.locY);
        if (!esh.GetInt("Radius", &c.radius)) c.radius = 37;
        std::string st;
        if (esh.GetString("State", &st)) {
            const std::string l = Lower(st);
            c.state = l == "uncovered" ? MissionState::UnCovered
                                       : (l == "visited" ? MissionState::Visited
                                                         : MissionState::Covered);
        }
        esh.GetBool("Is Bunker", &c.isBunker);
        esh.GetBool("vehicleMission", &c.vehicleMission);
        esh.GetBool("specialMission", &c.specialMission);
        cores.push_back(c);
    }

    const int32_t nSpecials = r.I32();
    for (int32_t i = 0; i < nSpecials; ++i) {
        if (!esh.Read(r, &eerr)) {
            *errorOut = "special mission " + std::to_string(i) + ": " + eerr;
            return false;
        }
        SpecialMission s;
        esh.GetString("Name", &s.nameKey);
        esh.GetString("MissionFile", &s.misPath);
        if (!esh.GetInt("Radius", &s.radius)) s.radius = 20;
        esh.GetBool("Should Morph", &s.morph);
        if (!esh.GetBool("Once Only", &s.onceOnly)) s.onceOnly = true;
        specials.push_back(s);
    }

    const int32_t nForces = r.I32();
    for (int32_t i = 0; i < nForces; ++i) {
        std::string ft_, fv;
        int32_t fver = 0;
        r.FormatToken(&ft_, &fver);
        if (ft_ != "<random_force>") {
            *errorOut = "expected <random_force>, got '" + ft_ + "'";
            return false;
        }
        ForceDef f;
        f.name = r.LengthPrefixedString();
        f.align = r.LengthPrefixedString();
        f.least = r.I32();
        f.most = r.I32();
        f.enabled = r.U8() != 0;
        const int32_t np = r.I32();
        std::vector<std::string> paths;
        for (int32_t k = 0; k < np; ++k) paths.push_back(r.LengthPrefixedString());
        const int32_t nl = r.I32();
        std::vector<int32_t> lv(static_cast<size_t>(std::max(0, nl)));
        for (int32_t k = 0; k < nl; ++k) lv[k] = r.I32();
        const int32_t nc = r.I32();
        std::vector<int32_t> ch(static_cast<size_t>(std::max(0, nc)));
        for (int32_t k = 0; k < nc; ++k) ch[k] = r.I32();
        f.cdCode = r.LengthPrefixedString();
        for (size_t k = 0; k < paths.size(); ++k) {
            ForceMember m;
            m.entPath = paths[k];
            m.level = k < lv.size() ? lv[k] : 0;
            m.chance = k < ch.size() ? ch[k] : 0;
            f.members.push_back(m);
        }
        forces.push_back(f);
    }

    auto strvec = [&](std::vector<std::string>* out) {
        const int32_t n = r.I32();
        for (int32_t i = 0; i < n; ++i) out->push_back(r.LengthPrefixedString());
    };
    strvec(&landscapes);   // Campaign+0x1fd
    strvec(&prefabs);      // Campaign+0x1bd

    const int32_t nQm = r.I32();
    for (int32_t i = 0; i < nQm; ++i) {
        StockEntry e;
        e.tag = r.LengthPrefixedString();
        e.entPath = r.LengthPrefixedString();
        e.count = r.I32();
        quarterMaster.push_back(e);
    }

    std::vector<std::string> unused151;
    strvec(&unused151);                        // Campaign+0x151, empty in the shipped file
    const int32_t n161 = r.I32();              // Campaign+0x161
    r.Take(static_cast<size_t>(std::max(0, n161)) * 4);

    const int32_t nRp = r.I32();
    for (int32_t i = 0; i < nRp; ++i) {
        RecruitEntry e;
        e.tag = r.LengthPrefixedString();
        e.entPath = r.LengthPrefixedString();
        e.op = r.LengthPrefixedString();
        recruitPool.push_back(e);
    }

    if (r.Failed()) {
        *errorOut = "truncated campaign file";
        return false;
    }
    info = "campaign v" + std::to_string(fileVersion) + ": " + std::to_string(gridW) + "x" +
           std::to_string(gridH) + " tiles of " + std::to_string(tilePx) + "px, " +
           std::to_string(cores.size()) + " cores, " + std::to_string(specials.size()) +
           " specials, " + std::to_string(forces.size()) + " forces, " +
           std::to_string(landscapes.size()) + " landscapes, " + std::to_string(prefabs.size()) +
           " prefabs, " + std::to_string(quarterMaster.size()) + " stock, " +
           std::to_string(recruitPool.size()) + " recruit rules" +
           (terrain.ok ? (", terrain " + std::to_string(terrain.w) + "x" +
                          std::to_string(terrain.h))
                       : "");
    this->raw = std::move(rawKeep);
    return true;
}

float WorldTerrain::Speed(double px, double py) const {
    if (!ok) return 1.0f;
    // `WWorldWindow::Update @006ba780`: sample at pos * 0.5, byte / 255.
    const int32_t x = static_cast<int32_t>(px * 0.5), y = static_cast<int32_t>(py * 0.5);
    if (x < 0 || y < 0 || x >= w || y >= h) return 1.0f;
    return static_cast<float>(grey[static_cast<size_t>(y) * w + x]) * (1.0f / 255.0f);
}

bool CampaignFile::TileArt(int32_t tx, int32_t ty, std::vector<uint8_t>* rgba) const {
    if (tx < 0 || ty < 0 || tx >= gridW || ty >= gridH) return false;
    const CampaignTile& t = tiles[static_cast<size_t>(tx) * gridH + ty];
    if (!t.hasArt || t.artSize == 0 || t.artOffset + t.artSize > raw.size()) return false;
    ft::Reader r(raw.data() + t.artOffset, t.artSize);
    ft::ZarImage z;
    std::string e;
    if (!z.Read(r, &e)) return false;
    return z.DecodeToRGBA(std::vector<ft::Color32>(), rgba, &e);
}

const CampaignTile* CampaignFile::TileAtPixel(int32_t px, int32_t py) const {
    if (tilePx <= 0) return nullptr;
    const int32_t tx = px / tilePx, ty = py / tilePx;
    if (tx < 0 || ty < 0 || tx >= gridW || ty >= gridH) return nullptr;
    return &tiles[static_cast<size_t>(tx) * gridH + ty];
}

int32_t CampaignState::CoreAtPixel(int32_t px, int32_t py) const {
    for (size_t i = 0; i < cores.size(); ++i) {
        const CoreMission& c = cores[i];
        const int64_t dx = px - c.locX, dy = py - c.locY;
        if (dx * dx + dy * dy <= static_cast<int64_t>(c.radius) * c.radius) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

// ===========================================================================
// CampaignTables -- tables/campaign.txt
// ===========================================================================
namespace {

// The file is `key = { ... }` blocks of quoted strings and `{ ... }` groups,
// with `//` comments.  `Campaign::LoadCampaign*Section` all take the block's
// text through `GetLocalizedString(file, out, "<key>")` and then
// `ParseTokenListIntoVector`, so the tokenising below matches: quoted strings
// are the tokens, and a `{ ... }` group is a token list of its own.
struct TxtBlock {
    std::vector<std::vector<std::string>> groups;   // each group is its quoted strings
};

std::string StripComments(const std::string& s) {
    std::string out;
    bool inStr = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (!inStr && s[i] == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            while (i < s.size() && s[i] != '\n') ++i;
            out.push_back('\n');
            continue;
        }
        if (s[i] == '"') inStr = !inStr;
        out.push_back(s[i]);
    }
    return out;
}

}  // namespace

bool CampaignTables::Load(const std::string& path, std::string* errorOut) {
    forces.clear();
    cores.clear();
    specials.clear();
    landscapes.clear();
    prefabs.clear();
    quarterMaster.clear();
    recruitPool.clear();
    std::vector<uint8_t> raw;
    if (!ft::ReadWholeFile(path, &raw, errorOut)) return false;
    const std::string text =
        StripComments(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()));

    // Find `key = {` ... matching `}` at depth 0.
    auto block = [&](const std::string& key, std::string* out) {
        const size_t k = text.find("\n" + key);
        if (k == std::string::npos) return false;
        size_t i = text.find('{', k);
        if (i == std::string::npos) return false;
        int depth = 0;
        size_t start = i;
        for (; i < text.size(); ++i) {
            if (text[i] == '{') ++depth;
            else if (text[i] == '}') {
                if (--depth == 0) {
                    *out = text.substr(start + 1, i - start - 1);
                    return true;
                }
            }
        }
        return false;
    };

    // Every quoted string in `body`, in order, with the group boundaries the
    // braces make.
    auto groups = [](const std::string& body) {
        std::vector<std::vector<std::string>> out;
        std::vector<std::string> flat;
        std::vector<std::string> cur;
        int depth = 0;
        for (size_t i = 0; i < body.size(); ++i) {
            const char c = body[i];
            if (c == '{') {
                ++depth;
                cur.clear();
            } else if (c == '}') {
                if (depth > 0 && !cur.empty()) out.push_back(cur);
                cur.clear();
                --depth;
            } else if (c == '"') {
                const size_t e = body.find('"', i + 1);
                if (e == std::string::npos) break;
                const std::string tokv = body.substr(i + 1, e - i - 1);
                if (depth > 0) cur.push_back(tokv);
                else flat.push_back(tokv);
                i = e;
            }
        }
        for (const std::string& s : flat) out.push_back({s});
        return out;
    };

    std::string body;
    if (block("forces", &body)) {
        for (const auto& g : groups(body)) {
            if (g.empty()) continue;
            const std::vector<std::string> h = Split(g[0], ';');
            if (h.size() < 6) continue;
            ForceDef f;
            f.name = Trim(h[0]);
            f.align = Trim(h[1]);
            f.least = std::atoi(h[2].c_str());
            f.most = std::atoi(h[3].c_str());
            f.enabled = Lower(Trim(h[4])) != "false";
            f.cdCode = Trim(h[5]);
            for (size_t i = 1; i < g.size(); ++i) {
                const std::vector<std::string> m = Split(g[i], ';');
                if (m.size() < 3) continue;
                ForceMember mm;
                mm.entPath = Trim(m[0]);
                mm.level = std::atoi(m[1].c_str());
                mm.chance = std::atoi(m[2].c_str());
                f.members.push_back(mm);
            }
            forces.push_back(f);
        }
    }
    // `Campaign::LoadCampaignCoresSection @006a3f80` l.19880-19960: split on
    // ";", require >= 4 tokens (it uses five), token 2 clamped to [5, 250],
    // token 3 the state word, token 4 "isBunker" as != "false".
    if (block("cores", &body)) {
        for (const auto& g : groups(body)) {
            const std::vector<std::string> t = Split(g[0], ';');
            if (t.size() < 5) continue;
            CoreMission c;
            c.misPath = Trim(t[0]);
            c.nameKey = Trim(t[1]);
            c.radius = std::min(250, std::max(5, std::atoi(t[2].c_str())));
            const std::string st = Lower(Trim(t[3]));
            c.state = st == "uncovered" ? MissionState::UnCovered
                                        : (st == "visited" ? MissionState::Visited
                                                           : MissionState::Covered);
            c.isBunker = Lower(Trim(t[4])) != "false";
            cores.push_back(c);
        }
    }
    if (block("specials", &body)) {
        for (const auto& g : groups(body)) {
            const std::vector<std::string> t = Split(g[0], ';');
            if (t.size() < 5) continue;
            SpecialMission s;
            s.misPath = Trim(t[0]);
            s.nameKey = Trim(t[1]);
            s.radius = std::min(250, std::max(5, std::atoi(t[2].c_str())));
            s.morph = Lower(Trim(t[3])) != "false";
            s.onceOnly = Lower(Trim(t[4])) != "false";
            specials.push_back(s);
        }
    }
    if (block("landscapes", &body)) {
        for (const auto& g : groups(body)) landscapes.push_back(Trim(g[0]));
    }
    if (block("prefabs", &body)) {
        for (const auto& g : groups(body)) prefabs.push_back(Trim(g[0]));
    }
    if (block("quarterMaster", &body)) {
        for (const auto& g : groups(body)) {
            const std::vector<std::string> t = Split(g[0], ';');
            if (t.size() < 3) continue;
            StockEntry e;
            e.tag = Trim(t[0]);
            e.count = std::atoi(Trim(t[1]).c_str());
            e.entPath = Trim(t[2]);
            quarterMaster.push_back(e);
        }
    }
    if (block("recruitsPool", &body)) {
        for (const auto& g : groups(body)) {
            const std::vector<std::string> t = Split(g[0], ';');
            if (t.size() < 3) continue;
            RecruitEntry e;
            e.tag = Trim(t[0]);
            e.op = Trim(t[1]);
            e.entPath = Trim(t[2]);
            recruitPool.push_back(e);
        }
    }
    // The `quarterMaster` and `recruitsPool` blocks are brace groups, not
    // quoted strings, so `groups` above sees them as one-element groups only
    // when the braces contain quotes.  They do not, so re-scan them raw.
    auto braceRows = [&](const std::string& key, std::vector<std::string>* rows) {
        std::string b;
        if (!block(key, &b)) return;
        size_t i = 0;
        while (i < b.size()) {
            const size_t o = b.find('{', i);
            if (o == std::string::npos) break;
            const size_t c = b.find('}', o);
            if (c == std::string::npos) break;
            rows->push_back(b.substr(o + 1, c - o - 1));
            i = c + 1;
        }
    };
    if (quarterMaster.empty()) {
        std::vector<std::string> rows;
        braceRows("quarterMaster", &rows);
        for (const std::string& row : rows) {
            const std::vector<std::string> t = Split(row, ';');
            if (t.size() < 3) continue;
            StockEntry e;
            e.tag = Trim(t[0]);
            e.count = std::atoi(Trim(t[1]).c_str());
            e.entPath = Trim(t[2]);
            quarterMaster.push_back(e);
        }
    }
    if (recruitPool.empty()) {
        std::vector<std::string> rows;
        braceRows("recruitsPool", &rows);
        for (const std::string& row : rows) {
            const std::vector<std::string> t = Split(row, ';');
            if (t.size() < 3) continue;
            RecruitEntry e;
            e.tag = Trim(t[0]);
            e.op = Trim(t[1]);
            e.entPath = Trim(t[2]);
            recruitPool.push_back(e);
        }
    }
    return true;
}

// ===========================================================================
// CampaignState
// ===========================================================================
namespace {

std::string JoinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    return a.back() == '/' ? a + b : a + "/" + b;
}

}  // namespace

void CampaignState::Logf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    log.push_back(buf);
}

bool CampaignState::New(const std::string& assetsDir, std::string* errorOut) {
    const std::string want = JoinPath(assetsDir, "campaigns/bos.cam");
    // A restart re-reads the tables but not the 20 MB `.cam`; the campaign
    // file is immutable apart from the fog words, which New resets below.
    if (campaignPath != want || file.gridW == 0) {
        campaignPath = want;
        if (!file.Load(campaignPath, errorOut)) return false;
    }
    for (CampaignTile& t : file.tiles) t.fog = 0;
    std::string terr;
    tables.Load(JoinPath(assetsDir, "tables/campaign.txt"), &terr);

    // `Campaign::LoadCampaignCoresSection @006a3f80` REPLACES the vector the
    // `.cam` loaded (l.19855-19862, `VectorEraseCoreMissionRange`) with what
    // `tables/campaign.txt` says, having first copied the old records' `+4`
    // and `+8` -- Loc x and Loc y -- into a temporary and written them back by
    // INDEX afterwards (l.19845-19850 and l.20040-20065).  So the text file is
    // the runtime authority for names, radii, states and the bunker flag, and
    // the `.cam` is the authority for the positions.  The four sibling loaders
    // do the same for specials, forces, landscapes and prefabs.
    if (!tables.cores.empty()) {
        cores = tables.cores;
        for (size_t i = 0; i < cores.size(); ++i) {
            const size_t j = std::min(i, file.cores.empty() ? 0 : file.cores.size() - 1);
            if (!file.cores.empty()) {
                cores[i].locX = file.cores[j].locX;
                cores[i].locY = file.cores[j].locY;
            }
        }
    } else {
        cores = file.cores;
    }
    if (!tables.forces.empty()) file.forces = tables.forces;
    if (!tables.specials.empty()) {
        for (size_t i = 0; i < tables.specials.size() && i < file.specials.size(); ++i) {
            tables.specials[i].locX = file.specials[i].locX;
            tables.specials[i].locY = file.specials[i].locY;
        }
        file.specials = tables.specials;
    }
    if (!tables.landscapes.empty()) file.landscapes = tables.landscapes;
    if (!tables.prefabs.empty()) file.prefabs = tables.prefabs;
    if (!tables.quarterMaster.empty()) file.quarterMaster = tables.quarterMaster;
    if (!tables.recruitPool.empty()) file.recruitPool = tables.recruitPool;

    posX = file.squadX;
    posY = file.squadY;
    destX = posX;
    destY = posY;
    viewX = file.viewX;
    viewY = file.viewY;
    currentMission.clear();
    timeMs = 0;
    vars.clear();
    for (size_t i = 0; i < file.varNames.size() && i < file.varValues.size(); ++i) {
        vars[file.varNames[i]] = file.varValues[i];
    }
    roster.clear();
    pool.clear();
    stock.clear();
    completed.clear();
    // `mission00` is the tag campaign.txt uses for the starting squad. The
    // bunkers' scripts apply the other tags as missions are completed.
    AddTaggedRecruits("mission00");
    for (const std::string& p : pool) {
        RosterMember m;
        m.entPath = p;
        m.inSquad = true;
        roster.push_back(m);
    }
    pool.clear();
    Logf("new campaign: %s", file.info.c_str());
    return true;
}

int32_t CampaignState::FindCore(const std::string& key) const {
    for (size_t i = 0; i < cores.size(); ++i) {
        if (cores[i].nameKey == key || cores[i].misPath == key) return static_cast<int32_t>(i);
        const size_t s = cores[i].misPath.find_last_of('/');
        if (s != std::string::npos && Lower(cores[i].misPath.substr(s + 1)) == Lower(key)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

// `ActionSetMissionState`'s effect: `CoreMission+0x24`, the enum
// `CoreMission::Serialize @0069b220` writes as "Covered"/"UnCovered"/"Visited".
void CampaignState::SetMissionState(const std::string& nameKey, MissionState st) {
    const int32_t i = FindCore(nameKey);
    if (i < 0) {
        Logf("set mission state: no such mission '%s'", nameKey.c_str());
        return;
    }
    cores[i].state = st;
    Logf("mission '%s' -> %s", cores[i].nameKey.c_str(),
         st == MissionState::Visited ? "Visited"
                                     : (st == MissionState::UnCovered ? "UnCovered" : "Covered"));
}

void CampaignState::SetVar(const std::string& k, const std::string& v) {
    vars[k] = v;
}

std::string CampaignState::Var(const std::string& k) const {
    const auto it = vars.find(k);
    return it == vars.end() ? std::string() : it->second;
}

// `ActionOpenMission::Vtable15 @0068a210` queues the name, and
// `BuildMissionBriefingText @006a7dd0` then sets the mission's state to Visited,
// which is the state whose name the world map shows.
bool CampaignState::OpenMission(const std::string& nameKey) {
    const int32_t i = FindCore(nameKey);
    if (i < 0) {
        Logf("open mission: no such mission '%s'", nameKey.c_str());
        return false;
    }
    const bool news = cores[i].state != MissionState::Visited && !MissionCompleted(nameKey);
    SetMissionState(nameKey, MissionState::Visited);
    return news;
}

// `MarkMissionCompleteByName @006a84e0`.
void CampaignState::CompleteMission(const std::string& nameKey) {
    if (nameKey.empty() || MissionCompleted(nameKey)) return;
    completed.push_back(nameKey);
    Logf("mission '%s' completed", nameKey.c_str());
}

bool CampaignState::MissionCompleted(const std::string& nameKey) const {
    return std::find(completed.begin(), completed.end(), nameKey) != completed.end();
}

// campaign.txt's `recruitsPool` and `quarterMaster` are both keyed by a tag,
// and a script action applies every row that carries the one it names.
void CampaignState::AddTaggedRecruits(const std::string& tag) {
    const std::string t = Lower(tag);
    for (const RecruitEntry& e : file.recruitPool) {
        if (Lower(e.tag) != t) continue;
        if (Lower(e.op) == "add") {
            if (std::find(pool.begin(), pool.end(), e.entPath) == pool.end()) {
                bool already = false;
                for (const RosterMember& m : roster) already |= (m.entPath == e.entPath);
                if (!already) pool.push_back(e.entPath);
            }
        } else {
            pool.erase(std::remove(pool.begin(), pool.end(), e.entPath), pool.end());
        }
    }
}

std::map<std::string, int32_t> CampaignState::TaggedStock(const std::string& tag) const {
    const std::string t = Lower(tag);
    std::map<std::string, int32_t> out;
    for (const StockEntry& e : file.quarterMaster) {
        if (Lower(e.tag) == t) out[e.entPath] += e.count;
    }
    return out;
}

// PORT ADDITION: the port loads a bunker afresh on every visit, so its one-shot
// triggers fire each time. The original keeps the bunker's own state instead.
// These variables make a tag count once. Saves from before the two lists were
// applied apart have one variable for both, `TAG_<tag>`.
static bool FirstTime(std::map<std::string, std::string>* vars, const char* kind,
                      const std::string& tag) {
    if (vars->count("TAG_" + tag) != 0) return false;
    return vars->emplace(kind + tag, "TRUE").second;
}

void CampaignState::ApplyRecruitTag(const std::string& tag) {
    if (!FirstTime(&vars, "RECRUITS_", tag)) return;
    AddTaggedRecruits(tag);
    Logf("recruit pool: %s applied, %zu in the pool", tag.c_str(), pool.size());
}

void CampaignState::ApplyStockTag(const std::string& tag) {
    if (!FirstTime(&vars, "STOCK_", tag)) return;
    for (const auto& kv : TaggedStock(tag)) stock[kv.first] += kv.second;
    Logf("quartermaster: %s applied, %zu kinds in stock", tag.c_str(), stock.size());
}

std::vector<std::string> CampaignState::DeployedPaths() const {
    std::vector<std::string> out;
    for (const RosterMember& m : roster) {
        if (m.inSquad && !m.dead) out.push_back(m.entPath);
    }
    return out;
}

void CampaignState::SetDestination(double px, double py) {
    destX = std::max(0.0, std::min<double>(px, file.PixelW() - 1));
    destY = std::max(0.0, std::min<double>(py, file.PixelH() - 1));
    travelling = true;
    destCore = CoreAtPixel(static_cast<int32_t>(destX), static_cast<int32_t>(destY));
    Logf("travel: (%.0f,%.0f) -> (%.0f,%.0f)%s", posX, posY, destX, destY,
         destCore >= 0 ? (" [" + cores[destCore].nameKey + "]").c_str() : "");
}

// What one step of `Rand()` is worth when it stands for a fraction of 1, as
// the original has it (0x00808bb0): 1 / 32768, near enough.
constexpr double kRandUnit = 3.0518e-05;

// The MSVC LCG `WWorldWindow` uses for every campaign roll
// (`TrySpawnRandomEncounter@006bad60`, `WWorldWindow::WWorldWindow__ProcessWorldMapTick@006bcaa0`).
int32_t CampaignState::Rand() {
    rng = rng * 0x343fdu + 0x269ec3u;
    return static_cast<int32_t>((rng >> 16) & 0x7fff);
}

// `RevealFogOfWarAroundTile@006a3e60`: the squad's own tile becomes known, 2,
// and the ones around it at least seen, 1.  With the Scout perk both reach a
// tile further.
void CampaignState::RevealFog(double px, double py) {
    if (file.tilePx <= 0) return;
    const int32_t tx = static_cast<int32_t>(px) / file.tilePx;
    const int32_t ty = static_cast<int32_t>(py) / file.tilePx;
    const int32_t known = scout ? 1 : 0, seen = known + 1;
    for (int32_t dy = -seen; dy <= seen; ++dy) {
        for (int32_t dx = -seen; dx <= seen; ++dx) {
            const int32_t x = tx + dx, y = ty + dy;
            if (x < 0 || y < 0 || x >= file.gridW || y >= file.gridH) continue;
            CampaignTile& t = file.tiles[static_cast<size_t>(x) * file.gridH + y];
            const int32_t to = std::max(std::abs(dx), std::abs(dy)) <= known ? 2 : 1;
            t.fog = std::max(t.fog, to);
        }
    }
}

// One frame of `WWorldWindow::Update @006ba780`; campaign.h has the constants.
EncounterRoll CampaignState::Step(double deltaMs) {
    EncounterRoll out;
    if (!travelling) return out;

    const double dt = std::min(deltaMs * 0.001, kMaxFrameSeconds);
    const double dx = destX - posX, dy = destY - posY;
    const double len = std::sqrt(dx * dx + dy * dy);
    // The terrain under the squad.  On impassable ground, where a location can
    // put it, the squad sets off as if on open ground: the original resets the
    // factor to 1 whenever such ground stops it.
    float terrain = file.terrain.Speed(posX, posY);
    if (terrain < kImpassable) terrain = 1.0f;
    const double factor = speed * terrain * kTravelFactor * (pathfinder ? kPathfinder : 1.0);
    const double stepLen = dt * kBaseSpeed * factor;
    const double nx = len > 0 ? posX + dx / len * stepLen : posX;
    const double ny = len > 0 ? posY + dy / len * stepLen : posY;

    out = RollEncounter(factor, dt * 1000.0);
    if (file.terrain.Speed(nx, ny) < kImpassable) {
        travelling = false;
        Logf("travel stopped: impassable terrain at (%.0f,%.0f)", nx, ny);
        return out;
    }
    posX = nx;
    posY = ny;
    travelled += stepLen;
    // Campaign time.  `Campaign+0x48` is the int64 the save carries; nothing in
    // the dumps reads it, so the mapping from travel to the clock is this
    // port's: one in-game minute per world-map pixel, which puts a bunker-to-
    // mission leg at a few hours and the whole map at a few days.
    const int64_t stepMs = static_cast<int64_t>(stepLen * 60000.0);
    timeMs += stepMs;
    // RECONSTRUCTION: chems go on working on the road. How the original carries
    // an attached `Consumable` from one map to the next isn't traced.
    for (RosterMember& m : roster) {
        for (ChemEffect& c : m.chems) c.nextMs -= stepMs;
        m.overdosePoints = std::max(0, m.overdosePoints - static_cast<int32_t>(stepMs / 5000));
    }
    RevealFog(posX, posY);
    if (std::fabs(destX - posX) < stepLen && std::fabs(destY - posY) < stepLen) {
        travelling = false;
    }
    return out;
}

// `GenerateRandomEncounterSpawnList @006adcb0`.  The size is a whole number from
// the smallest up to, but not including, the largest.  Each unit is drawn by its
// weight, and its level goes up by its distance from the player character's, at
// most 6, whichever of the two is higher.
EncounterForce CampaignState::RollForce(const ForceDef& f) {
    EncounterForce out;
    out.name = f.name;
    out.align = f.align;
    int32_t weights = 0;
    for (const ForceMember& m : f.members) weights += m.chance;
    if (weights <= 0) return out;
    const int32_t count = static_cast<int32_t>(
        f.least + (f.most - f.least) * (Rand() * kRandUnit));
    for (int32_t i = 0; i < count; ++i) {
        const int32_t roll = Rand() % weights;
        int32_t sum = 0;
        for (const ForceMember& m : f.members) {
            sum += m.chance;
            if (roll >= sum) continue;
            const int32_t apart = std::min(6, std::abs(m.level - campaignLevel));
            out.units.push_back({m.entPath, std::max(1, m.level + apart)});
            break;
        }
    }
    return out;
}

// `TrySpawnRandomEncounter @006bad60`, once per travel frame.  The chance grows
// with `factor`, the speed, so it comes to the same for each pixel travelled,
// on fast ground and slow.
EncounterRoll CampaignState::RollEncounter(double factor, double travelMs) {
    EncounterRoll out;
    if (!encountersEnabled) return out;
    encounterClock += travelMs;
    if (encounterClock < kEncounterTickMs) return out;
    encounterClock -= kEncounterTickMs;

    // Whether the squad is at least `margin` pixels outside every location's
    // circle, known to the player or not.
    auto clearOfCores = [&](int32_t margin) {
        for (const CoreMission& c : cores) {
            const double cx = posX - c.locX, cy = posY - c.locY;
            if (static_cast<int32_t>(std::sqrt(cx * cx + cy * cy)) < c.radius + margin) {
                return false;
            }
        }
        return true;
    };
    // `IsPositionAwayFromEntities @006bad00`.
    if (!clearOfCores(5)) return out;

    const CampaignTile* tile =
        file.TileAtPixel(static_cast<int32_t>(posX), static_cast<int32_t>(posY));
    if (tile == nullptr) return out;

    // (a) The special encounters.  The roll is a whole number out of at least
    // 100 and has to be below the running sum, so a square with any chance at
    // all has at least one in 100.
    {
        int32_t total = 0;
        const size_t n = std::min(tile->specialChance.size(), file.specials.size());
        for (size_t i = 0; i < n; ++i) {
            if (!file.specials[i].used) total += tile->specialChance[i];
        }
        const int32_t roll = Rand() % std::max(total, 100);
        const double unit = explorer ? kExplorer : factor * kEncounterScale * 100.0;
        double acc = 0;
        for (size_t i = 0; i < n; ++i) {
            const SpecialMission& sp = file.specials[i];
            if (sp.used) continue;
            acc += tile->specialChance[i] / kWeightUnit * unit;
            if (roll >= acc) continue;
            // `IsSpawnPointClear @006bac80`: one that becomes a location needs
            // room for it, and without the room nothing happens at all.
            if (sp.morph && !clearOfCores(sp.radius + 10)) return out;
            out.fired = true;
            out.special = static_cast<int32_t>(i);
            out.forceName = sp.nameKey;
            out.mapPath = sp.misPath;
            out.roll = roll;
            out.threshold = static_cast<int32_t>(std::ceil(acc));
            travelling = false;
            Logf("special encounter: %s", out.mapPath.c_str());
            return out;
        }
    }

    // (b) The forces.  Five draws: the first is against the square's largest
    // weight and decides whether anything comes up at all; the others, each
    // against the sum of its weights, add a force apiece.  Both weights are
    // held to 5..50, and only enabled forces count.
    int32_t total = 0, maxw = 0;
    for (size_t i = 0; i < tile->forceChance.size() && i < file.forces.size(); ++i) {
        if (!file.forces[i].enabled || tile->forceChance[i] <= 0) continue;
        total += tile->forceChance[i];
        maxw = std::max(maxw, tile->forceChance[i]);
    }
    if (total <= 0) return out;
    const double first =
        std::min(50, std::max(5, maxw)) / kWeightUnit * factor * kEncounterScale;
    const double more = std::min(50, std::max(5, total)) * kEncounterScale;
    for (int n = 0; n < 5; ++n) {
        const double chance = out.fired ? more : first;
        const int32_t roll = Rand();
        if (!out.fired) {
            out.roll = roll;
            out.threshold = static_cast<int32_t>(chance / kRandUnit);
        }
        if (roll * kRandUnit >= chance) {
            if (!out.fired) return out;
            continue;
        }
        // Pick one enabled force by weight.
        int32_t pool2 = 0;
        for (size_t i = 0; i < tile->forceChance.size() && i < file.forces.size(); ++i) {
            if (!file.forces[i].enabled || tile->forceChance[i] <= 0) continue;
            pool2 += tile->forceChance[i];
        }
        int32_t pick = Rand() % pool2;
        for (size_t i = 0; i < tile->forceChance.size() && i < file.forces.size(); ++i) {
            const ForceDef& f = file.forces[i];
            if (!f.enabled || tile->forceChance[i] <= 0) continue;
            pick -= tile->forceChance[i];
            if (pick >= 0) continue;
            out.fired = true;
            out.forceName = out.forceName.empty() ? f.name : out.forceName + "+" + f.name;
            out.forces.push_back(RollForce(f));
            break;
        }
    }

    // `PickWeightedRandomEntryAtPosition @006bab20`: the map, by the square's
    // third list of weights.  The original takes the first map whose running
    // sum is at least the roll, so a roll of 0 is always the first map.
    const size_t maps = std::min(tile->landscapeChance.size(), file.landscapes.size());
    int32_t lpool = 0;
    for (size_t i = 0; i < maps; ++i) lpool += tile->landscapeChance[i];
    const int32_t at = lpool > 0 ? Rand() % lpool : 0;
    int32_t sum = 0;
    for (size_t i = 0; i < maps; ++i) {
        sum += tile->landscapeChance[i];
        if (sum < at) continue;
        out.mapPath = file.landscapes[i];
        break;
    }
    travelling = false;
    size_t units = 0;
    for (const EncounterForce& f : out.forces) units += f.units.size();
    Logf("encounter: %s on %s (%zu units)", out.forceName.c_str(), out.mapPath.c_str(), units);
    return out;
}

// The end of `WWorldWindow__ProcessWorldMapTick @006bcaa0` for a special
// encounter.  One that "Should Morph", as every shipped one does, becomes a
// location where the squad stands, already visited, so the squad can return.
int32_t CampaignState::MeetSpecial(int32_t special) {
    if (special < 0 || static_cast<size_t>(special) >= file.specials.size()) return -1;
    SpecialMission& sp = file.specials[static_cast<size_t>(special)];
    sp.used = sp.morph || sp.onceOnly;
    if (!sp.morph) return -1;
    CoreMission c;
    c.nameKey = sp.nameKey;
    c.misPath = sp.misPath;
    c.locX = static_cast<int32_t>(posX);
    c.locY = static_cast<int32_t>(posY);
    c.radius = sp.radius;
    c.state = MissionState::Visited;
    c.specialMission = true;
    cores.push_back(c);
    return static_cast<int32_t>(cores.size()) - 1;
}

int32_t CampaignState::SquadLevel() const {
    int32_t n = 0, sum = 0;
    for (const RosterMember& m : roster) {
        if (!m.inSquad || m.dead) continue;
        sum += m.level;
        ++n;
    }
    return n ? std::max(1, sum / n) : 1;
}

}  // namespace game
