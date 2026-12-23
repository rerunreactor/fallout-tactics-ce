#include "script.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "scene.h"
#include "stream.h"

namespace game {
namespace {

using ft::Esh;
using ft::Reader;

int32_t ReadI32(const uint8_t* p) {
    return static_cast<int32_t>(static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                                (static_cast<uint32_t>(p[2]) << 16) |
                                (static_cast<uint32_t>(p[3]) << 24));
}

float ReadF32(Reader& r) {
    const uint32_t bits = r.U32();
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

// World+0x2c9, which `World::World @005046b0` sets and nothing else writes.
constexpr int64_t kRelationStepMs = 30000;

bool EqualsCI(const std::string& a, const char* b) {
    size_t i = 0;
    for (; i < a.size() && b[i] != 0; ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return i == a.size() && b[i] == 0;
}

}  // namespace

// ---------------------------------------------------------------------------
// QualifiedNumber
// ---------------------------------------------------------------------------
QualifiedNumber QualifiedNumber::FromPayload(const std::vector<uint8_t>& p) {
    QualifiedNumber q;
    if (p.size() >= 5) {
        q.mode = static_cast<int8_t>(p[0]);
        q.a = static_cast<int16_t>(static_cast<uint16_t>(p[1]) | (static_cast<uint16_t>(p[2]) << 8));
        q.b = static_cast<int16_t>(static_cast<uint16_t>(p[3]) | (static_cast<uint16_t>(p[4]) << 8));
    }
    return q;
}

bool QualifiedNumber::Evaluate(int32_t measured) const {
    // The original draws a uniform value in [min, max] first; every shipped
    // record has a == b, so the draw is the value itself.
    const int32_t lo = std::min<int32_t>(a, b), hi = std::max<int32_t>(a, b);
    const int32_t roll = lo;   // == hi in all shipped data
    (void)hi;
    switch (mode) {
        case 0: return measured < roll;
        case 1: return measured > roll;
        case 2: return measured == roll;
        default: return false;   // "invalid qualified number mode"
    }
}

std::string QualifiedNumber::Describe() const {
    const char* op = mode == 0 ? "<" : mode == 1 ? ">" : mode == 2 ? "==" : "?";
    char buf[64];
    if (a == b) {
        std::snprintf(buf, sizeof(buf), "%s %d", op, static_cast<int>(a));
    } else {
        std::snprintf(buf, sizeof(buf), "%s rand[%d,%d]", op, static_cast<int>(a),
                      static_cast<int>(b));
    }
    return buf;
}

StringPair StringPair::FromPayload(const std::vector<uint8_t>& p) {
    StringPair sp;
    if (p.size() < 4) return sp;
    const int32_t n1 = ReadI32(p.data());
    if (n1 < 0 || static_cast<size_t>(n1) + 4 > p.size()) return sp;
    sp.first.assign(reinterpret_cast<const char*>(p.data() + 4), static_cast<size_t>(n1));
    const size_t at = 4 + static_cast<size_t>(n1);
    if (at + 4 > p.size()) return sp;
    const int32_t n2 = ReadI32(p.data() + at);
    if (n2 < 0 || at + 4 + static_cast<size_t>(n2) > p.size()) return sp;
    sp.second.assign(reinterpret_cast<const char*>(p.data() + at + 4), static_cast<size_t>(n2));
    return sp;
}

int32_t PlayerRefFromPayload(const std::vector<uint8_t>& p) {
    if (p.size() < 2) return -1;
    return static_cast<int32_t>(p[1]);
}

// ---------------------------------------------------------------------------
// ScriptObj property accessors
// ---------------------------------------------------------------------------
std::string ScriptObj::Str(const char* name) const {
    std::string s;
    esh.GetString(name, &s);
    return s;
}
int32_t ScriptObj::Int(const char* name, int32_t dflt) const {
    int32_t v = dflt;
    esh.GetInt(name, &v);
    return v;
}
bool ScriptObj::Bool(const char* name, bool dflt) const {
    bool v = dflt;
    esh.GetBool(name, &v);
    return v;
}
float ScriptObj::Float(const char* name, float dflt) const {
    float v = dflt;
    esh.GetFloat(name, &v);
    return v;
}
QualifiedNumber ScriptObj::Qual(const char* name) const {
    const ft::EshProp* p = esh.Find(name);
    if (p == nullptr) return QualifiedNumber();   // the {0, 1, 1} default
    return QualifiedNumber::FromPayload(p->payload);
}
StringPair ScriptObj::Pair(const char* name) const {
    const ft::EshProp* p = esh.Find(name);
    if (p == nullptr) return StringPair();
    return StringPair::FromPayload(p->payload);
}
int32_t ScriptObj::PlayerRef(const char* name) const {
    const ft::EshProp* p = esh.Find(name);
    if (p == nullptr) return -1;
    return PlayerRefFromPayload(p->payload);
}

// ---------------------------------------------------------------------------
// Load
// ---------------------------------------------------------------------------
namespace {

// One condition or action: a length-prefixed class name then one <esh>.
// FindTriggerByName @00678a80 reads the name, looks the class up in the
// registry and hands the stream to the new instance's Serialize.
bool ReadScriptObj(Reader& r, ScriptObj* out, std::string* err) {
    out->cls = r.TaggedString(&out->clsWide);
    if (r.Failed()) {
        *err = "truncated script object name";
        return false;
    }
    if (!out->esh.Read(r, err)) return false;
    // What an action had done when its mission was saved.
    out->esh.GetBool("started", &out->started);
    out->esh.GetBool("finished", &out->finished);
    out->esh.GetBool("blocking", &out->blocking);
    out->esh.GetFloat("nextTick", &out->nextTick);
    if (out->cls == "Wait") out->esh.GetFloat("Expire", &out->waitUntil);
    return true;
}

}  // namespace

// The sections after `<entity_file>`, in the order `World::Load @004e8900`
// reads them.  Most carry no size, so each has to be read to reach the next.
bool MissionScript::Load(const std::string& misPath, const std::vector<uint8_t>& sections,
                         int32_t version, std::string* errorOut) {
    m_path = misPath;
    m_sections = sections;
    if (version < 0x32) {
        // `World::LoadWorldSections @004eb870` reads these; no shipped map is one.
        *errorOut = "<world> version " + std::to_string(version) + " isn't read";
        return false;
    }

    Reader r(m_sections);
    std::string tag;
    int32_t v = 0;
    auto expect = [&](const char* want) {
        if (r.FormatToken(&tag, &v) && tag == want) return true;
        *errorOut = std::string("expected ") + want + " before byte " + std::to_string(r.Pos());
        return false;
    };
    auto strings = [&]() {
        std::vector<std::string> out;
        const uint32_t n = r.U32();
        for (uint32_t i = 0; i < n && !r.Failed(); ++i) out.push_back(r.TaggedString());
        return out;
    };
    auto matrix = [&](int8_t (*m)[9], ByteSpan* at) {
        at->begin = r.Pos();
        r.Read(m, 81);
        at->end = r.Pos();
    };

    // --- <world_zone> 2 ---------------------------------------------------
    // WorldZone::SaveWorldZoneProperties @00500130 writes, in this order, the
    // 12 bytes at WorldZone+0x18 (three floats), the name string at +0x24, the
    // 24 bytes at +0 (the box: min xyz then max xyz, in metres) and the byte at
    // +0x28.  The shipped data agrees field for field.
    for (uint32_t n = r.U32(); n > 0; --n) {
        if (!expect("<world_zone>")) return false;
        WorldZone z;
        for (int i = 0; i < 3; ++i) z.colour[i] = ReadF32(r);
        z.name = r.TaggedString();
        for (int i = 0; i < 6; ++i) z.box[i] = ReadF32(r);
        z.flagB = r.U8();
        m_zones.push_back(z);
    }

    // --- <Player> 8 -------------------------------------------------------
    // Player::SavePlayerSectionProperties @004df310.
    m_playerCountAt = r.Pos();
    for (uint32_t n = r.U32(); n > 0; --n) {
        PlayerDef p;
        p.recordAt.begin = r.Pos();
        if (!expect("<Player>")) return false;
        p.name = r.TaggedString();
        p.side = r.I32();
        p.restAt = r.Pos();
        r.Take(12 + 4 + 2 + 2);
        for (int g = 0; g < 5; ++g) {
            if (!expect("<Group Header>")) return false;
            r.Take(r.U32());
        }
        r.Take(4 + 1 + 12);
        p.killsAt.begin = r.Pos();
        for (uint32_t k = r.U32(); k > 0 && !r.Failed(); --k) p.kills.push_back(r.U32());
        p.killsAt.end = r.Pos();
        for (int list = 0; list < 2; ++list) r.Take(size_t{r.U32()} * 12);
        // The team id is Player+0x39, which GetFactionRelationValue indexes
        // the alignment matrix with.
        if (!expect("<PInfoH>")) return false;
        r.Take(5 + 4 + 4);
        p.teamAt = r.Pos();
        p.team = static_cast<uint16_t>(r.I16());
        r.Take(32 + 4 * 2 + 4);
        p.recordAt.end = r.Pos();
        m_players.push_back(std::move(p));
    }

    // --- <Team> 2, always nine --------------------------------------------
    for (int i = 0; i < 9; ++i) {
        if (!expect("<Team>")) return false;
        TeamDef t;
        t.name = r.TaggedString();
        t.enabled = r.U8();
        r.Take(4);
        m_teams.push_back(t);
    }

    // --- the timers, World+0x332 --------------------------------------------
    m_timersAt.begin = r.Pos();
    if (!expect("timerTableHeader")) return false;
    for (uint32_t n = r.U32(); n > 0 && !r.Failed(); --n) {
        const uint64_t lo = r.U32(), hi = r.U32();
        m_timers.emplace_back();
        m_timers.back().valueMs = static_cast<int64_t>(lo | (hi << 32));
    }
    {
        const std::vector<std::string> names = strings();
        for (size_t i = 0; i < m_timers.size() && i < names.size(); ++i) {
            m_timers[i].name = names[i];
        }
    }
    for (bool TimerState::*flag :
         {&TimerState::descending, &TimerState::stopped, &TimerState::shown}) {
        const uint32_t n = r.U32();
        for (uint32_t i = 0; i < n && !r.Failed(); ++i) {
            const bool on = r.U32() != 0;
            if (i < m_timers.size()) m_timers[i].*flag = on;
        }
    }
    m_timersAt.end = r.Pos();

    // --- the mission variables, World+0x382 ---------------------------------
    m_varsAt.begin = r.Pos();
    if (!expect("varTableHeader")) return false;
    {
        const std::vector<std::string> names = strings(), values = strings();
        for (size_t i = 0; i < names.size() && i < values.size(); ++i) m_vars[names[i]] = values[i];
    }
    m_varsAt.end = r.Pos();

    // The matrix World::InitWorldTeamsAndDefaults @00505200 keeps at
    // World+0x520: how the map has each team regard the others.
    matrix(m_align, &m_alignAt);

    // --- <speechList> 1 -----------------------------------------------------
    if (!expect("<speechList>")) return false;
    for (uint32_t n = r.U32(); n > 0; --n) {
        if (!expect("<speech_node>")) return false;
        SpeechNode s;
        s.flag = r.U8() != 0;
        s.name = r.TaggedString();
        for (int i = 0; i < 6; ++i) {
            s.line[i] = r.TaggedString();
            s.event[i] = r.TaggedString();
        }
        s.tail = r.TaggedString();
        m_speech.push_back(s);
    }

    // World+0x571: how they regard each other as things stand.
    matrix(m_relation, &m_relationAt);
    m_relationStepMs = kRelationStepMs;

    // --- <mnob> 2 -----------------------------------------------------------
    if (version > 0x32) {
        for (uint32_t n = r.U32(); n > 0; --n) {
            if (!expect("<mnob>")) return false;
            MinimapObj o;
            o.x = r.I32();
            o.y = r.I32();
            o.name = r.TaggedString();
            o.a = r.I32();
            o.b = r.I32();
            o.c = r.I32();
            m_mnobs.push_back(o);
        }
    }

    // --- <TriggerManager> 1 + <Trigger> 4 -----------------------------------
    m_triggersAt.begin = r.Pos();
    if (!expect("<TriggerManager>")) return false;
    for (uint32_t n = r.U32(); n > 0; --n) {
        if (!expect("<Trigger>")) return false;
        Trigger t;
        t.name = r.TaggedString(&t.nameWide);
        t.delay = ReadF32(r);
        t.nextEval = ReadF32(r);
        t.armed = r.U8() != 0;
        if (v > 1) t.repeat = r.U8() != 0;
        if (v == 3) r.TaggedString();   // a field dropped in v4
        for (std::vector<ScriptObj>* list : {&t.actions, &t.conds}) {
            for (uint32_t k = r.U32(); k > 0; --k) {
                ScriptObj o;
                std::string err;
                if (!ReadScriptObj(r, &o, &err)) {
                    *errorOut = "trigger '" + t.name + "': " + err;
                    return false;
                }
                list->push_back(std::move(o));
            }
        }
        ComputeMask(t);
        m_triggers.push_back(std::move(t));
    }
    m_triggersAt.end = r.Pos();

    // World+0x62f and +0x630: whether the mission starts at an hour, and which.
    const bool haveHour = r.U8() != 0;
    const int32_t hour = r.I32();
    if (haveHour) m_startingHour = std::max(0, std::min(23, hour));

    // --- <ambientSound> 3 -------------------------------------------------
    // MILESTONE 13.  See the AmbientSound comment in script.h.
    for (uint32_t n = r.U32(); n > 0; --n) {
        if (!expect("<ambientSound>")) return false;
        AmbientSound a;
        a.name = r.TaggedString();
        a.id = r.I32();
        a.random = r.U8() != 0;
        a.files = strings();
        a.useRadius = r.U8() != 0;
        for (int i = 0; i < 3; ++i) a.pos[i] = ReadF32(r);
        a.minDist = r.I32();
        a.maxDist = r.I32();
        a.volume = r.I32();
        a.volumeVar = ReadF32(r);
        a.pitchVar = ReadF32(r);
        a.looping = r.U8() != 0;
        a.minTime = r.I32();
        a.maxTime = r.I32();
        a.timeOfDay = r.I32();
        // How it was playing when saved (fade, on, volume, next play, time of
        // day), zero in every shipped record.  Not read: a sound starts afresh
        // after a load.  Then `_notTimeOfDay`.
        r.Take(17);
        a.notTimeOfDay = r.U8() != 0;
        a.zone = r.TaggedString();
        a.overrideZones = strings();
        m_ambients.push_back(a);
    }
    r.Take(4);   // World+0x659, zero in every mission
    m_ambientMusic = r.TaggedString();
    m_ambientOverlays = strings();

    // --- the rest, which `<world>` grew version by version ------------------
    m_restAt = r.Pos();
    if (version > 0x3e) r.Read(m_editorLevels, sizeof(m_editorLevels));
    if (version > 0x3f) {
        const std::vector<std::string> added = strings();
        m_completed = strings();
        for (const std::string& key : added) m_objectives.push_back({key, IsCompleted(key)});
    }
    if (version > 0x40) r.Read(m_lightColours, sizeof(m_lightColours));
    if (version > 0x43) m_objectivePopup = r.U8() != 0;
    // Our own saves from before the script was saved can lack this last byte:
    // they put version 70 on the sections of a version 68 map.
    if (version > 0x44 && r.Pos() < r.Size()) m_minimapJammed = r.U8() != 0;
    if (r.Failed()) {
        *errorOut = "the script sections are cut short";
        return false;
    }

    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "script: %zu triggers, %zu zones, %zu players, %zu teams, %zu speech nodes, "
                  "%zu minimap objectives",
                  m_triggers.size(), m_zones.size(), m_players.size(), m_teams.size(),
                  m_speech.size(), m_mnobs.size());
    m_info = buf;
    m_loaded = true;
    return true;
}

// ---------------------------------------------------------------------------
// Save
// ---------------------------------------------------------------------------
namespace {

// An action with how far it has got, which `TriggerAction::Serialize
// @0068c8f0` writes ahead of the action's own properties, each only when it
// isn't at its default.  `ActionWait::Serialize @0067fc50` adds the deadline.
ft::Esh WithProgress(const ScriptObj& a) {
    bool started = false, finished = false;
    float nextTick = 0.0f, expire = 0.0f;
    a.esh.GetBool("started", &started);
    a.esh.GetBool("finished", &finished);
    a.esh.GetFloat("nextTick", &nextTick);
    a.esh.GetFloat("Expire", &expire);
    const bool waiting = a.cls == "Wait" && a.started;
    if (started == a.started && finished == a.finished && nextTick == a.nextTick &&
        (!waiting || expire == a.waitUntil)) {
        return a.esh;
    }
    ft::Esh own = a.esh, esh;
    for (const char* name : {"started", "finished", "blocking", "nextTick"}) own.Remove(name);
    esh.version = own.version;
    if (a.started) esh.PutBool("started", true);
    if (a.finished) esh.PutBool("finished", true);
    if (a.blocking) esh.PutBool("blocking", true);
    if (a.nextTick != 0.0f) esh.PutFloat("nextTick", a.nextTick);
    esh.props.insert(esh.props.end(), own.props.begin(), own.props.end());
    if (waiting) esh.PutFloat("Expire", a.waitUntil);
    return esh;
}

}  // namespace

std::vector<uint8_t> MissionScript::Save(Scene& scene) {
    // The original evaluates a speech or skill event at once; here one can be
    // waiting for the next tick, and nothing in the file would hold it.
    EvaluateEvents(scene);

    ft::Writer w;
    size_t copied = 0;
    auto copyTo = [&](size_t end) {
        w.Bytes(m_sections.data() + copied, end - copied);
        copied = end;
    };
    auto replace = [&](const ByteSpan& s) {
        copyTo(s.begin);
        copied = s.end;
    };

    const auto kills = [&w](const PlayerDef& p) {
        w.U32(static_cast<uint32_t>(p.kills.size()));
        for (const uint32_t n : p.kills) w.U32(n);
    };
    replace({m_playerCountAt, m_playerCountAt + 4});
    w.U32(static_cast<uint32_t>(m_players.size()));
    for (const PlayerDef& p : m_players) {
        if (p.recordAt.end == 0) {
            // One an encounter brought.  RECONSTRUCTION: what isn't known of the
            // record is as in the map's first player's.
            const PlayerDef& like = m_players.front();
            const uint8_t* bytes = m_sections.data();
            w.Token("<Player>", 8);
            w.Str(p.name);
            w.I32(p.side);
            w.Bytes(bytes + like.restAt, like.killsAt.begin - like.restAt);
            kills(p);
            w.Bytes(bytes + like.killsAt.end, like.teamAt - like.killsAt.end);
            w.U16(static_cast<uint16_t>(p.team));
            w.Bytes(bytes + like.teamAt + 2, like.recordAt.end - like.teamAt - 2);
            continue;
        }
        replace(p.killsAt);
        kills(p);
        replace({p.teamAt, p.teamAt + 2});
        w.U16(static_cast<uint16_t>(p.team));
        copyTo(p.recordAt.end);
    }

    replace(m_timersAt);
    w.Token("timerTableHeader", 2);
    const uint32_t timers = static_cast<uint32_t>(m_timers.size());
    w.U32(timers);
    for (const TimerState& t : m_timers) w.I64(t.valueMs);
    w.U32(timers);
    for (const TimerState& t : m_timers) w.Str(t.name);
    for (bool TimerState::*flag :
         {&TimerState::descending, &TimerState::stopped, &TimerState::shown}) {
        w.U32(timers);
        for (const TimerState& t : m_timers) w.U32(t.*flag ? 1 : 0);
    }

    replace(m_varsAt);
    w.Token("varTableHeader", 1);
    w.U32(static_cast<uint32_t>(m_vars.size()));
    for (const auto& kv : m_vars) w.Str(kv.first);
    w.U32(static_cast<uint32_t>(m_vars.size()));
    for (const auto& kv : m_vars) w.Str(kv.second);

    replace(m_alignAt);
    w.Bytes(m_align, sizeof(m_align));
    replace(m_relationAt);
    w.Bytes(m_relation, sizeof(m_relation));

    // A one-shot trigger that has fired is gone:
    // `Trigger::TriggerConditionUpdateTimer @00679050` has the manager delete it.
    replace(m_triggersAt);
    std::vector<const Trigger*> live;
    for (const Trigger& t : m_triggers) {
        if (!Spent(t)) live.push_back(&t);
    }
    w.Token("<TriggerManager>", 1);
    w.U32(static_cast<uint32_t>(live.size()));
    for (const Trigger* t : live) {
        w.Token("<Trigger>", 4);
        w.Str(t->name, t->nameWide);
        w.F32(t->delay);
        w.F32(t->nextEval);
        w.U8(t->armed ? 1 : 0);
        w.U8(t->repeat ? 1 : 0);
        w.U32(static_cast<uint32_t>(t->actions.size()));
        for (const ScriptObj& a : t->actions) {
            w.Str(a.cls, a.clsWide);
            WithProgress(a).Write(&w.b);
        }
        w.U32(static_cast<uint32_t>(t->conds.size()));
        for (const ScriptObj& c : t->conds) {
            w.Str(c.cls, c.clsWide);
            c.esh.Write(&w.b);
        }
    }

    copyTo(m_restAt);
    w.Bytes(m_editorLevels, sizeof(m_editorLevels));
    w.U32(static_cast<uint32_t>(m_objectives.size()));
    for (const Objective& o : m_objectives) w.Str(o.key);
    w.StrVec(m_completed);
    w.Bytes(m_lightColours, sizeof(m_lightColours));
    w.U8(m_objectivePopup ? 1 : 0);
    w.U8(m_minimapJammed ? 1 : 0);
    return std::move(w.b);
}

MissionExtra MissionScript::Extra() const {
    MissionExtra x;
    x.experience = m_experience;
    x.reputation = m_reputation;
    x.complete = m_missionComplete;
    x.completeKey = m_missionCompleteKey;
    x.deathText = m_deathText;
    x.debrief = m_debrief;
    x.relationStepMs = m_relationStepMs;
    return x;
}

void MissionScript::RestoreExtra(const MissionExtra& x) {
    m_experience = x.experience;
    m_reputation = x.reputation;
    m_missionComplete = x.complete;
    m_missionCompleteKey = x.completeKey;
    m_deathText = x.deathText;
    m_debrief = x.debrief;
    m_relationStepMs = x.relationStepMs;
}

// Trigger::TriggerComputeSpecialConditionMask @00679520.
void MissionScript::ComputeMask(Trigger& t) const {
    t.mask = 0;
    for (const ScriptObj& c : t.conds) {
        if (c.cls == "Skill Use Occured") t.mask |= 2;
        else if (c.cls == "Speech Occured") t.mask |= 4;
        else if (c.cls == "Right Click on Tab") t.mask |= 8;
    }
    if (t.mask == 0) t.mask = 1;
}

const WorldZone* MissionScript::Zone(const std::string& name) const {
    for (const WorldZone& z : m_zones) {
        if (EqualsCI(z.name, name.c_str())) return &z;
    }
    return nullptr;
}

// `GetFactionRelationValue @00505880` and `SetFactionRelationValue @005059e0`
// turn the pair round when `a` is a human's (@004e0110) and `b` a computer's
// (@004e0120), so between those two only the computer's opinion counts.
std::pair<int32_t, int32_t> MissionScript::RelationCell(int32_t a, int32_t b) const {
    const PlayerDef& pa = m_players[static_cast<size_t>(a)];
    const PlayerDef& pb = m_players[static_cast<size_t>(b)];
    if (pa.side == 2 && pb.side == 1) return {pb.team, pa.team};
    return {pa.team, pb.team};
}

// `SpawnPlayersAtMissionStart @00637050` has `SpawnPlayerAtAvailableSpawnPoint
// @004f4fb0` put the squad's player on team 1.  Thirteen shipped maps leave that
// player on "No Team", which everyone is hostile to.
void MissionScript::SetSquadPlayer(int32_t player, bool restored) {
    if (player < 0 || player >= static_cast<int32_t>(m_players.size())) return;
    PlayerDef& p = m_players[static_cast<size_t>(player)];
    if (p.side == 2 && (!restored || p.team == 0)) p.team = 1;
}

// `World::SpawnRandomEncounterEntities @004f7690`: the good are on the squad's
// team, the bad on the next, and each force of critters on one of its own while
// there are any left.
int32_t MissionScript::AddEncounterPlayer(const EncounterForce& force) {
    PlayerDef p;
    p.name = force.name;
    p.side = 1;
    if (force.align == "good") p.team = 1;
    if (force.align == "bad") p.team = 2;
    if (force.align == "critter") p.team = std::min(8, 3 + m_critterTeams++);
    m_players.push_back(p);
    return static_cast<int32_t>(m_players.size()) - 1;
}

void MissionScript::SetEncounterRelations() {
    for (int a = 0; a < 9; ++a) {
        for (int b = 0; b < 9; ++b) m_align[a][b] = a == b && a > 0 ? 1 : -10;
    }
    std::memcpy(m_relation, m_align, sizeof(m_relation));
}

// GetFactionRelationValue @00505880.
int32_t MissionScript::Relation(int32_t a, int32_t b) const {
    const int32_t n = static_cast<int32_t>(m_players.size());
    if (a < 0 || b < 0 || a >= n || b >= n) return 0;
    if (a == 0 || b == 0) return 0;      // player 0 is Scenery
    if (a == b) return 10;
    const std::pair<int32_t, int32_t> c = RelationCell(a, b);
    if (c.first > 0 && c.second > 0 && c.first < 9 && c.second < 9) {
        return m_relation[c.first][c.second];
    }
    return -10;   // either side has no team: hostile
}

void MissionScript::SetRelation(int32_t teamA, int32_t teamB, int32_t v) {
    int8_t& relation = m_relation[teamA][teamB];
    if (relation == v) return;
    const auto name = [this](int32_t team) {
        return static_cast<size_t>(team) < m_teams.size()
                   ? m_teams[static_cast<size_t>(team)].name.c_str()
                   : "?";
    };
    Logf("%s towards %s: %d -> %d", name(teamA), name(teamB), relation, v);
    relation = static_cast<int8_t>(v);
}

void MissionScript::AdjustRelation(int32_t a, int32_t b, int32_t by) {
    const int32_t n = static_cast<int32_t>(m_players.size());
    if (a < 0 || b < 0 || a >= n || b >= n) return;
    const std::pair<int32_t, int32_t> c = RelationCell(b, a);
    if (c.first == c.second) return;
    if (c.first <= 0 || c.second <= 0 || c.first >= 9 || c.second >= 9) return;
    int32_t v = m_relation[c.first][c.second];
    if (v > 3) v /= 2;
    SetRelation(c.first, c.second, std::max(-10, std::min(10, v - by)));
}

void MissionScript::StepRelations(int64_t gameTimeMs) {
    if (gameTimeMs < m_relationStepMs) return;
    m_relationStepMs = gameTimeMs + kRelationStepMs;
    for (int32_t a = 0; a < 9; ++a) {
        for (int32_t b = 0; b < 9; ++b) {
            const int32_t home = m_align[a][b], v = m_relation[a][b];
            // A side that began neutral never forgives.
            if (home != 0 && home != v) SetRelation(a, b, v < home ? v + 1 : v - 1);
        }
    }
}

bool MissionScript::StartedHostile(int32_t player, int32_t towards) const {
    const int32_t a = TeamOf(player), b = TeamOf(towards);
    return a >= 0 && b >= 0 && a < 9 && b < 9 && m_align[a][b] < 0;
}

// `Actor::AddToReputation @0056cea0`, on the squad's first member; see the
// `Reputation` quantity.
void MissionScript::AddReputation(int32_t amount) {
    m_reputation += amount;
    Logf("reputation %+d (total %d)", amount, m_reputation);
}

void MissionScript::SetAlignment(int32_t a, int32_t b, int8_t v) {
    if (a < 0 || b < 0 || a >= 9 || b >= 9 || a == b) return;
    // ActionSetTeamAlignment::Vtable15 @006833b0
    m_align[a][b] = v;
    m_relation[a][b] = v;
}

void MissionScript::Logf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    m_log.push_back(buf);
}

// ---------------------------------------------------------------------------
// Entity sets
// ---------------------------------------------------------------------------
std::vector<int32_t> MissionScript::EntitiesOfPlayer(Scene& scene, int32_t player) const {
    std::vector<int32_t> out;
    const std::vector<LiveEntity>& es = scene.Entities();
    for (size_t i = 0; i < es.size(); ++i) {
        if (es[i].playerIndex == player && es[i].isCombatant) out.push_back(static_cast<int32_t>(i));
    }
    return out;
}

std::vector<int32_t> MissionScript::EntitiesOfTeam(Scene& scene, const std::string& team) const {
    int32_t idx = -1;
    for (size_t i = 0; i < m_teams.size(); ++i) {
        if (EqualsCI(m_teams[i].name, team.c_str())) {
            idx = static_cast<int32_t>(i);
            break;
        }
    }
    std::vector<int32_t> out;
    if (idx < 0) return out;
    const std::vector<LiveEntity>& es = scene.Entities();
    for (size_t i = 0; i < es.size(); ++i) {
        if (!es[i].isCombatant) continue;
        if (TeamOf(es[i].playerIndex) == idx) out.push_back(static_cast<int32_t>(i));
    }
    return out;
}

bool MissionScript::IsCompleted(const std::string& objective) const {
    return std::find(m_completed.begin(), m_completed.end(), objective) != m_completed.end();
}

int32_t MissionScript::EntityByTag(Scene& scene, const std::string& tag) const {
    return scene.FindByTag(tag);
}

// EvaluateEntityQuantityCondition @004e0e20.  The dispatcher's full string set
// is Alive / Deaths / Kills / Attribute / DerivedStat / Skill / Trait /
// OptionalTrait / ItemsTagged / ItemsTaggedEquipped / Reputation / Selected /
// Standing / Crouching / Prone / Moving / Running / Sneaking / IsAlert /
// Unconcious; the ones the shipped campaign actually uses are ported and the
// rest log "Unknown quantity type" as the original does.  From Attribute on,
// it sums each entity's own answer, `Actor::ScriptConditionCheckMaybe
// @00577900` (vtable +0x7cc); every arm there but Reputation first requires
// the actor to be in the condition's zone.  The dispatcher then divides the
// sum by the size of the set whenever the name is "hitPoints", which the
// shipped missions pair only with Attribute.
int32_t MissionScript::Quantity(Scene& scene, const std::vector<int32_t>& set,
                                const StringPair& type, const WorldZone* zone,
                                bool inLocation) const {
    const std::vector<LiveEntity>& es = scene.Entities();
    auto inZone = [&](const LiveEntity& e) {
        if (zone == nullptr) return true;
        const bool in = zone->Contains(e.wpos);
        return inLocation ? in : !in;
    };
    int32_t n = 0, sum = 0;
    for (int32_t i : set) {
        const LiveEntity& e = es[static_cast<size_t>(i)];
        if (type.first == "Alive") {
            if (!e.dead && inZone(e)) ++n;
        } else if (type.first == "Deaths") {
            if (e.dead) ++n;
        } else if (type.first == "Kills") {
            n += e.kills;
        } else if (type.first == "Selected") {
            if (scene.Selected() == i) ++n;
        } else if (type.first == "ItemsTagged" || type.first == "ItemsTaggedEquipped") {
            if (inZone(e)) {
                n += scene.CountItemsTagged(i, type.second, type.first == "ItemsTaggedEquipped");
            }
        } else if (type.first == "Sneaking") {
            // `Actor::IsHidden @00541f40`: sneaking, or a stealth device.
            if (e.sneaking && inZone(e)) ++n;
        } else if (type.first == "IsAlert") {
            if (scene.IsAlert(i) && inZone(e)) ++n;
        } else if (type.first == "Reputation") {
            // The actor's own Actor+0xfed, which only `Actor::AddToReputation
            // @0056cea0` changes.  `ActionAddReputation::Vtable15 @00684380`
            // gives it to player 1's first actor when that player is human --
            // the squad leader -- so that is where the campaign's total lives.
            const std::vector<int32_t>& squad = scene.Squad();
            if (!squad.empty() && squad.front() == i) n += m_carriedReputation + m_reputation;
        } else if (type.first == "Standing" || type.first == "Crouching" ||
                   type.first == "Prone") {
            if (!e.dead && e.posture == type.first.substr(0, type.first.size() - 3)) ++n;
        } else if (type.first == "Attribute" || type.first == "DerivedStat") {
            // The Attribute arm answers "hitPoints" as a percentage of the
            // actor's maximum (Actor+0xca6), truncated, and any other name
            // as the value itself.  A dead actor answers too, with 0 hit
            // points.
            if (!inZone(e)) continue;
            if (type.second == "hitPoints") {
                if (e.maxHp > 0) {
                    sum += static_cast<int32_t>(static_cast<double>(e.hp) / e.maxHp * 100.0);
                }
            } else if (type.second == "actionPoints") {
                sum += static_cast<int32_t>(e.ap);
            }
        } else {
            return 0;
        }
    }
    if (type.first == "Attribute" || type.first == "DerivedStat") {
        if (type.second == "hitPoints") {
            return set.empty() ? 0 : sum / static_cast<int32_t>(set.size());
        }
        return sum;
    }
    return n;
}

// `FindStringMapIndexByKey @005013c0`.
MissionScript::TimerState* MissionScript::FindTimer(const std::string& name) {
    for (TimerState& t : m_timers) {
        if (t.name == name) return &t;
    }
    return nullptr;
}

int64_t MissionScript::TimerReadingMs(const std::string& name, int64_t gameTimeMs) {
    const TimerState* t = FindTimer(name);
    if (t == nullptr) return 0;
    if (t->stopped) return t->valueMs;
    return t->descending ? t->valueMs - gameTimeMs : gameTimeMs - t->valueMs;
}

// ---------------------------------------------------------------------------
// Conditions
// ---------------------------------------------------------------------------
bool MissionScript::EvaluateCondition(Scene& scene, const ScriptObj& c) {
    if (c.cls == "Always") return true;
    if (c.cls == "Never") return false;

    if (c.cls == "Variable") {
        const std::string k = c.Str("Variable"), want = c.Str("is Value");
        const bool campaign = c.Bool("Campaign", false);
        const std::map<std::string, std::string>& t = campaign ? m_cvars : m_vars;
        auto it = t.find(k);
        return it != t.end() && EqualsCI(it->second, want.c_str());
    }

    if (c.cls == "Speech Occured") {
        const std::string want = c.Str("Speech Event was");
        for (const std::string& e : m_pendingSpeechEvents) {
            if (EqualsCI(e, want.c_str())) return true;
        }
        return false;
    }

    if (c.cls == "Quantity - Player" || c.cls == "Quantity - Team" ||
        c.cls == "Quantity - Unit") {
        std::vector<int32_t> set;
        if (c.cls == "Quantity - Player") {
            set = EntitiesOfPlayer(scene, c.PlayerRef("Player"));
        } else if (c.cls == "Quantity - Team") {
            set = EntitiesOfTeam(scene, c.Str("Team"));
        } else {
            const int32_t e = EntityByTag(scene, c.Str("Unit"));
            if (e >= 0) set.push_back(e);
        }
        const StringPair type = c.Pair("type");
        std::string at = c.Str("at");
        const WorldZone* z = (at.empty() || EqualsCI(at, "Anywhere")) ? nullptr : Zone(at);
        const int32_t measured = Quantity(scene, set, type, z, c.Bool("inLocation", true));
        return c.Qual("has").Evaluate(measured);
    }

    if (c.cls == "Object Script State") {
        // `ConditionObjectScriptState::Evaluate @006922a0`: every entity
        // carrying the tag is asked `IsInActiveState`, and any one in the
        // wanted state passes.  A tag nothing carries fails.  `ScriptState`
        // defaults to true (the constructor @00692120 sets it, and Serialize
        // @00692470 writes it only when false).
        const std::string unit = c.Str("Unit");
        const bool want = c.Bool("ScriptState", true);
        for (const LiveEntity& e : scene.Entities()) {
            if (!unit.empty() && e.tag == unit && scene.IsInActiveState(e) == want) return true;
        }
        return scene.AnyLightTaggedInState(unit, want);
    }

    if (c.cls == "Timer") {
        // `ConditionTimer::virt8 @00690390`: the reading in whole seconds.
        const int64_t ms = TimerReadingMs(c.Str("Timer"), scene.GameTimeMs());
        return c.Qual("is").Evaluate(static_cast<int32_t>(ms / 1000));
    }

    if (c.cls == "Can See") {
        const std::vector<int32_t> a = EntitiesOfPlayer(scene, c.PlayerRef("Player1"));
        const std::vector<int32_t> b = EntitiesOfPlayer(scene, c.PlayerRef("Player2"));
        for (int32_t i : a) {
            if (scene.Entities()[static_cast<size_t>(i)].dead) continue;
            for (int32_t j : b) {
                if (scene.Entities()[static_cast<size_t>(j)].dead) continue;
                if (scene.LineOfSight(i, j)) return true;
            }
        }
        return false;
    }

    if (c.cls == "All Alive at Exit Grid") {
        // RECONSTRUCTION.  `ConditionAllAliveAtExitGrids::Evaluate @006949b0`
        // walks the player's members and asks each whether it is standing on an
        // exit grid, through a virtual whose body is in no dump; the shipped
        // maps carry no exit-grid entity class and no exit-grid tile flag, so
        // this uses the mission's own entry zone -- the `<world_zone>` named
        // "Start Point" -- as the exit grid.  Labelled in NOTES.md.
        const WorldZone* z = Zone("Start Point");
        if (z == nullptr) return false;
        const std::vector<int32_t> set = EntitiesOfPlayer(scene, c.PlayerRef("Players at Exit Grid"));
        if (set.empty()) return false;
        int32_t alive = 0;
        for (int32_t i : set) {
            const LiveEntity& e = scene.Entities()[static_cast<size_t>(i)];
            if (e.dead) continue;
            ++alive;
            if (!z->Contains(e.wpos)) return false;
        }
        return alive > 0;
    }

    if (c.cls == "Quantity - Player Kills") {
        // `ConditionQuantityCheckPlayerKills::Evaluate @00691640`: the kills
        // `Player` has made of `of Player`'s entities, against `has killed`.
        const size_t by = static_cast<size_t>(c.PlayerRef("Player"));
        const size_t of = static_cast<size_t>(c.PlayerRef("of Player"));
        uint32_t kills = 0;
        if (by < m_players.size() && of < m_players[by].kills.size()) {
            kills = m_players[by].kills[of];
        }
        return c.Qual("has killed").Evaluate(static_cast<int32_t>(kills));
    }

    if (c.cls == "Main Actor Alive") {
        // `ConditionObjDudeAlive::EvaluateDudeAliveCondition @00695460`:
        // player 1, only when that player is human (`UnknownRelatedToPlayerType
        // @004e0110`), and its first actor (`GetNthActorInList(0) @004df6e0`),
        // asked `IsLegalTarget` (vtable +0x480): alive.  Anything else, or
        // the world flag at +0x7c9 that the port never sets, is false.  Its
        // own properties are unused.  The spawner files the squad into that
        // list by portrait slot (`InsertEntityIntoGUISlotOrderedList
        // @004df940`), so the first is the squad's leader: the first squad
        // member that is player 1's.  A player 1 without one falls to its
        // first actor in the map.
        if (m_players.size() < 2 || m_players[1].side != 2) return false;
        const std::vector<LiveEntity>& es = scene.Entities();
        for (const int32_t i : scene.Squad()) {
            const LiveEntity& e = es[static_cast<size_t>(i)];
            if (e.playerIndex == 1) return !e.dead;
        }
        for (const LiveEntity& e : es) {
            if (e.isActor && e.playerIndex == 1) return !e.dead;
        }
        return false;
    }

    if (c.cls == "Skill Use Occured") {
        // `ConditionSkillUseOccured::Evaluate @0068f8b0`: the event's skill,
        // then the tags of its user and its target, each an exact compare.
        if (m_skillEvent == nullptr) return false;
        const std::vector<LiveEntity>& es = scene.Entities();
        auto tagOf = [&](int32_t i) {
            return (i >= 0 && static_cast<size_t>(i) < es.size()) ? es[static_cast<size_t>(i)].tag
                                                                   : std::string();
        };
        return m_skillEvent->skill == c.Str("used Skill") &&
               tagOf(m_skillEvent->user) == c.Str("Entity") &&
               tagOf(m_skillEvent->target) == c.Str("on Entity");
    }

    if (c.cls == "Gui Open") {
        // `ConditionGUIOpen::Evaluate @006934d0` reads the open window off
        // WGameMain+0x156 (0 is none, 4 the loot window) and, for the loot
        // window, checks its other party against `Other Unit`.  `Gui` defaults
        // to "None": no window up.
        // The loot window is the scene's own state in this port, so it is read
        // there rather than off the screen main.cpp reports.
        std::string want = c.Str("Gui");
        if (want.empty()) want = "None";
        const int32_t loot = scene.LootTarget();
        const std::string open = loot >= 0 ? std::string("Loot") : scene.OpenGui();
        if (open != want) return false;
        const std::string other = c.Str("Other Unit");
        if (want == "Loot" && !other.empty()) {
            return scene.Entities()[static_cast<size_t>(loot)].tag == other;
        }
        return true;
    }

    if (c.cls == "World mode of play is") {
        // World Play Mode Equals, registered under this name
        // (`ConditionWorldPlayModeEquals::virt6 @00692ed0`).
        // `ConditionWorldPlayModeEquals::Evaluate @00692fa0`: "CTB" holds in
        // continuous play (World+0x427 is 0) and "TB" in either turn-based
        // mode (1 or 2).  Its Serialize @00693160 defaults "WorldMode" to
        // "TB".
        std::string mode = c.Str("WorldMode");
        if (mode.empty()) mode = "TB";
        return scene.TurnBased() ? mode == "TB" : mode == "CTB";
    }

    // Not ported: Right Click on Tab, Weapon Mode Equals, Multiplayer Map
    // Restart.  None of the shipped missions uses them.
    return false;
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
void MissionScript::ExecuteAction(Scene& scene, ScriptObj& a) {
    const std::string& k = a.cls;

    if (k == "Set Variable") {
        const std::string name = a.Str("Variable"), value = a.Str("Value");
        if (a.Bool("Campaign", false)) m_cvars[name] = value;
        else m_vars[name] = value;
        return;
    }
    if (k == "Set Death Text") {
        m_deathText = a.Str("Set Death Text to");
        return;
    }
    if (k == "Add Objective") {
        const std::string key = a.Str("Add Objective");
        for (const Objective& o : m_objectives) {
            if (o.key == key) return;
        }
        // The window ticks off whatever the completed list holds
        // (`PopulateMissionCompleteEntityList @004b8d30`), so one completed
        // before it was given shows as done.
        m_objectives.push_back({key, IsCompleted(key)});
        if (a.Bool("with popup box", false)) m_objectivePopup = true;
        Logf("objective added: %s", key.c_str());
        return;
    }
    if (k == "Complete Objective") {
        const std::string key = a.Str("Complete Objective");
        for (Objective& o : m_objectives) {
            if (o.key == key) o.complete = true;
        }
        if (!IsCompleted(key)) m_completed.push_back(key);
        m_objectivePopup = true;
        Logf("objective complete: %s", key.c_str());
        return;
    }
    if (k == "Display World Text") {
        m_worldText = a.Str("Text Label");
        m_worldTextUntil = scene.NowMs() + kWorldTextMs;
        Logf("world text: %s", m_worldText.c_str());
        return;
    }
    if (k == "Add text to Debrief text list") {
        m_debrief.emplace_back(a.Int("Position", 0), a.Str("Keyname"));
        return;
    }
    if (k == "Display Debrief window and text") {
        std::stable_sort(m_debrief.begin(), m_debrief.end(),
                         [](const std::pair<int32_t, std::string>& x,
                            const std::pair<int32_t, std::string>& y) { return x.first < y.first; });
        m_debriefShown = true;
        Logf("debrief shown (%zu lines)", m_debrief.size());
        return;
    }
    if (k == "End Mission") {
        const std::string to = a.Str("Exit to");
        if (to == "World Map") m_end = MissionEnd::WorldMap;
        else if (to == "Fail Screen") m_end = MissionEnd::FailScreen;
        else if (to == "Death Screen") m_end = MissionEnd::DeathScreen;
        Logf("end mission: %s", to.c_str());
        return;
    }
    if (k == "Mission Complete") {
        m_missionComplete = true;
        m_missionCompleteKey = a.Str("Complete Mission");
        m_campaign.push_back({CampaignRequest::CompleteMission, m_missionCompleteKey, 0});
        Logf("mission complete: %s", m_missionCompleteKey.c_str());
        return;
    }
    if (k == "Wait") {
        a.waitUntil = m_realtime + static_cast<float>(a.Int("Duration (secs)", 0));
        return;
    }
    if (k == "Toggle Exit Grids") {
        m_exitGrids = a.Bool("Exit Grids On", !m_exitGrids);
        Logf("exit grids %s", m_exitGrids ? "on" : "off");
        return;
    }
    if (k == "Add Experience To Player" || k == "Add Experience") {
        // `ActionAddExperience::Vtable15 @00684720` gives the WHOLE amount to
        // every entity of the player (vtable +0x5c8, `Actor::GrantXP`); the
        // mission's own total is kept for the debrief.
        const int32_t amount = a.Int("XP amount", 0);
        m_experience += amount;
        Logf("+%d XP (total %d)", amount, m_experience);
        for (int32_t i : EntitiesOfPlayer(scene, a.PlayerRef("Player"))) {
            scene.GrantExperience(i, amount);
        }
        return;
    }
    if (k == "Add Reputation") {
        AddReputation(a.Int("Reputation Amount", 0));
        return;
    }
    if (k == "Set Team Alignment Matrix") {
        const std::string ta = a.Str("Change"), tb = a.Str("Alignment towards");
        int32_t ia = -1, ib = -1;
        for (size_t i = 0; i < m_teams.size(); ++i) {
            if (EqualsCI(m_teams[i].name, ta.c_str())) ia = static_cast<int32_t>(i);
            if (EqualsCI(m_teams[i].name, tb.c_str())) ib = static_cast<int32_t>(i);
        }
        const int32_t v = a.Int("to (-10enemy..0neutral..10friend)", 0);
        SetAlignment(ia, ib, static_cast<int8_t>(v));
        Logf("alignment %s -> %s = %d", ta.c_str(), tb.c_str(), v);
        return;
    }
    if (k == "Set Click Speech") {
        const int32_t e = EntityByTag(scene, a.Str("Set Click Speech for Unit"));
        if (e >= 0) scene.EntitiesMut()[static_cast<size_t>(e)].clickSpeech = a.Str("to");
        return;
    }
    if (k == "Set Random Speech") {
        const int32_t e = EntityByTag(scene, a.Str("Set Random Speech for Unit"));
        if (e >= 0) scene.EntitiesMut()[static_cast<size_t>(e)].randomSpeech = a.Str("to");
        return;
    }
    if (k == "Force Speech") {
        const int32_t e = EntityByTag(scene, a.Str("Unit"));
        PlaySpeechNode(scene, e, a.Str("will use speech node"));
        return;
    }
    if (k == "Give Item from NPC to Human" || k == "Give Item to Human") {
        const std::string unit = a.Str("Unit"), item = a.Str("Item");
        if (scene.ScriptGiveItem(unit, item)) Logf("%s gives %s to the squad", unit.c_str(), item.c_str());
        return;
    }
    if (k == "Kill Entity") {
        const int32_t e = EntityByTag(scene, a.Str("Unit"));
        if (e >= 0) scene.ScriptKill(e);
        return;
    }
    if (k == "Set object script state") {
        const std::string unit = a.Str("Set Unit");
        const bool on = a.Bool("Object State", true);
        if (scene.ScriptSetActivationState(unit, on) == 0) {
            // `ActionObjectScriptState::Vtable15 @00682fc0` reports the same.
            Logf("set object script state: no unit '%s'", unit.c_str());
        }
        return;
    }
    if (k == "Set Timer") {
        // `SetOrUpdateNamedTimerValue @00500e30`: a descending timer keeps the
        // moment it runs out, an ascending one the moment it began.  Setting
        // one starts it again and leaves whether it shows.
        const std::string name = a.Str("to Timer");
        if (name.empty()) return;
        // The delay rides in the record's one unnamed QualifiedNumber.
        // `ActionSetTimer::GetRandomTimerDelay @005ec6c0` draws between its two
        // numbers, which are equal in every shipped record.
        int32_t seconds = 0;
        for (const ft::EshProp& p : a.esh.props) {
            if (p.payload.size() == 5 && p.name.empty()) {
                seconds = QualifiedNumber::FromPayload(p.payload).a;
            }
        }
        TimerState* t = FindTimer(name);
        if (t == nullptr) {
            m_timers.emplace_back();
            t = &m_timers.back();
            t->name = name;
        }
        t->descending = a.Bool("Decending", true);
        t->valueMs = scene.GameTimeMs() + (t->descending ? 1000 : -1000) * int64_t{seconds};
        t->stopped = false;
        Logf("timer '%s' set to %d s", name.c_str(), seconds);
        return;
    }
    if (k == "Stop Timer") {
        // `ActionStopTimer::Vtable15 @0067f5a0`.  Stopping a timer keeps its
        // reading (`StopOrRegisterNamedTimer @005010a0`), and one that was
        // never set stops at 0.  With "Stop" off it only clears the stopped
        // flag (`@005012b0`).
        const std::string name = a.Str("Timer");
        if (name.empty()) return;
        TimerState* t = FindTimer(name);
        if (!a.Bool("Stop", true)) {
            if (t != nullptr) t->stopped = false;
            return;
        }
        const int64_t reading = TimerReadingMs(name, scene.GameTimeMs());
        if (t == nullptr) {
            m_timers.emplace_back();
            t = &m_timers.back();
            t->name = name;
        }
        t->valueMs = reading;
        t->stopped = true;
        Logf("timer '%s' stopped at %d s", name.c_str(), static_cast<int>(reading / 1000));
        return;
    }
    if (k == "Show Timer") {
        // `SetShowTimerVisibleFlag @005012d0`.  No window draws it yet.
        TimerState* t = FindTimer(a.Str("Timer"));
        if (t != nullptr) t->shown = a.Bool("Show", false);
        return;
    }
    if (k == "Change Player") {
        const int32_t e = EntityByTag(scene, a.Str("Change Unit"));
        const int32_t pl = a.PlayerRef("to Player");
        if (e >= 0 && pl >= 0) {
            scene.ScriptSetPlayer(e, pl);
            Logf("%s joins player %d", a.Str("Change Unit").c_str(), pl);
        }
        return;
    }
    if (k == "Change Team") {
        const int32_t pl = a.PlayerRef("Player");
        const std::string team = a.Str("Team");
        for (size_t i = 0; i < m_teams.size(); ++i) {
            if (EqualsCI(m_teams[i].name, team.c_str()) && pl >= 0 &&
                pl < static_cast<int32_t>(m_players.size())) {
                m_players[static_cast<size_t>(pl)].team = static_cast<int32_t>(i);
                Logf("player %d joins team %s", pl, team.c_str());
            }
        }
        return;
    }
    if (k == "Lock/Unlock Door") {
        // `ActionLockDoor::Vtable15 @00687160`; "LockState" defaults to true
        // (`ActionLockDoor::ActionLockDoor @00686fd0`).
        const bool locked = a.Bool("LockState", true);
        const int32_t n = scene.ScriptLockDoors(a.Str("Door"), locked);
        Logf("door '%s' %s (%d)", a.Str("Door").c_str(), locked ? "locked" : "unlocked", n);
        return;
    }
    if (k == "Center View") {
        const int32_t e = EntityByTag(scene, a.Str("on Unit"));
        if (e >= 0) scene.RequestCentre(e);
        Logf("centre view on %s", a.Str("on Unit").c_str());
        return;
    }
    if (k == "Set Mission State") {
        // `ActionSetMissionState::GetDescription @006899c0` names the three
        // states the enum at `+0xf` takes: 0 Covered, 1 UnCovered, 2 Visited.
        const std::string st = a.Str("State");
        const int32_t v = st == "UnCovered" ? 1 : (st == "Visited" ? 2 : 0);
        m_campaign.push_back({CampaignRequest::SetMissionState, a.Str("Set Mission"), v});
        Logf("mission '%s' state -> %s", a.Str("Set Mission").c_str(), st.c_str());
        return;
    }
    if (k == "Open Mission") {
        // `ActionOpenMission::Vtable15 @0068a210`.
        m_campaign.push_back({CampaignRequest::OpenMission, a.Str("Open Mission"), 0});
        Logf("open mission: %s", a.Str("Open Mission").c_str());
        return;
    }
    if (k == "Modify RecruitPool list") {
        // `ActionRecruitPool::Vtable15 @00689390`.
        m_campaign.push_back({CampaignRequest::RecruitTag, a.Str("Tagname"), 0});
        Logf("recruit pool: tag %s", a.Str("Tagname").c_str());
        return;
    }
    if (k == "Add items to QuarterMaster list") {
        // `ActionQuarterMaster::Vtable15 @00689730`.
        m_campaign.push_back({CampaignRequest::StockTag, a.Str("Tagname"), 0});
        Logf("quartermaster: tag %s", a.Str("Tagname").c_str());
        return;
    }
    if (k == "Play Bink Movie") {
        Logf("play bink: %s", a.Str("Bink File").c_str());
        return;
    }
    if (k == "Play Wav" || k == "Play Sound") {
        // `ActionPlayWav` (`RegisterActionPlayWav@00682160`), the only sound
        // action the original registers.  Every shipped record carries
        // `Filename`, a path under core ("sound/Game/Alarm.wav"), and `Set
        // Unit`, the tag of the object that sounds it -- an alarm box, a gate.
        // Two shipped records name files no archive holds; Play fails quietly
        // on those.
        const std::string file = a.Str("Filename");
        const std::string unit = a.Str("Set Unit");
        Logf("play wav: %s on '%s'", file.c_str(), unit.c_str());
        PlayWav(scene, unit, file);
        return;
    }

    // MILESTONE 11.  The two families milestone 10 recorded as inert now
    // reach the AI: each sets the named player's `Controller` fields, which
    // is what `Controller::SetControllerWaypointModeAndMoveTargetTag
    // @0052e0d0`, `SetControllerStationary @0052e1c0`,
    // `SetControllerToPerimeterZone @0052e220`, `SetControllerToFollow
    // @0052e280`, `SetControllerToFlee @0052e2e0`, `DeactivateController
    // @0052dfd0` and `SetControllerCommunicate @0052dd70` each do in the
    // binary -- they are seven one-line setters on the same object.
    if (k.rfind("Player Move State - ", 0) == 0) {
        const std::string what = k.substr(20);
        const int32_t pl = a.PlayerRef("Player");
        std::string type = what, tag, zone;
        if (what == "WayPoint") {
            type = "Waypoints";
            tag = a.Str("First Point");
        } else if (what == "Random WayPoint" || what == "RandomWayPoint") {
            type = "RandomWaypoints";
            tag = a.Str("First Point");
        } else if (what == "Follow") {
            type = "Follow";
            tag = a.Str("Follow Target");
            if (tag.empty()) tag = a.Str("Unit");
        } else if (what == "Perimeter" || what == "PerimeterZone") {
            type = "PerimeterZone";
            zone = a.Str("Zone");
        } else if (what == "Wander") {
            // The editor's "Wander" is a Stationary controller with Rand Move
            // set: `Controller_IssueMoveOrderAndMaybeRandomizeAnywhereDestination
            // @0052f7c0` is the same entry point for both.
            type = "Stationary";
        }
        scene.ScriptSetMoveState(pl, type, tag, zone);
        return;
    }
    if (k.rfind("Player Priority - ", 0) == 0) {
        const std::string what = k.substr(18);
        const int32_t pl = a.PlayerRef("Player");
        int32_t level = a.Int("Level (0-10)", -1);
        if (level < 0) level = a.Int("level (0-10)", -1);
        if (level < 0) level = a.Int("With Urgency (0-10)", 0);
        if (what == "Kill Unit") {
            // The urgency lands as the controller's move-target tag, which is
            // the +10 term of `ComputeTargetScoreForEntity @005206f0`.
            scene.ScriptSetMoveState(pl, "", a.Str("Kill Unit"), "");
            scene.ScriptSetPriority(pl, "Aggression", level);
        } else if (what == "Kill Player") {
            scene.ScriptSetPriority(pl, "Aggression", level);
        } else if (what == "Move State") {
            scene.ScriptSetPriority(pl, "Mobility", level);
        } else {
            scene.ScriptSetPriority(pl, what, level);
        }
        return;
    }

    // Everything else is recognised but has no effect here: the minimap and
    // mission-flow actions need systems this build does not have.
    Logf("action not implemented: %s", k.c_str());
}

bool MissionScript::ActionComplete(Scene& scene, const ScriptObj& a) const {
    (void)scene;
    if (a.cls == "Wait") return m_realtime >= a.waitUntil;
    // Every other shipped action is instantaneous; the original's slot-17
    // default returns true.
    return true;
}

// TriggerAction::PollTriggerCondition @0068c9a0.
bool MissionScript::PollAction(Scene& scene, ScriptObj& a) {
    if (!a.started) {
        ExecuteAction(scene, a);
        a.started = true;
        a.nextTick = m_realtime;
    }
    if (!a.finished) {
        if (a.nextTick <= m_realtime) {
            a.finished = ActionComplete(scene, a);
            // The poll interval is vtable slot 16, whose bodies are in no dump;
            // one engine tick is used here.
            a.nextTick = m_realtime + 0.07f;
        }
    }
    return a.finished;
}

void MissionScript::RunActions(Scene& scene, Trigger& t) {
    bool allDone = true;
    for (ScriptObj& a : t.actions) {
        const bool done = PollAction(scene, a);
        if (!done) allDone = false;
        // Slot 11 returns false when the action is `blocking` and unfinished,
        // which stops the rest of the list for this tick.
        if (a.blocking && !done) return;
    }
    if (!allDone) return;
    t.pending = false;
    ++t.fireCount;
    Logf("trigger fired: %s", t.name.c_str());
    if (t.repeat) {
        t.armed = false;
        t.fireCount = 0;
        for (ScriptObj& a : t.actions) {
            a.started = a.finished = false;
            a.nextTick = 0.0f;
        }
    }
}

// ---------------------------------------------------------------------------
// The tick.  Trigger::TriggerConditionUpdateTimer @00679050.
// ---------------------------------------------------------------------------
void MissionScript::Tick(Scene& scene) {
    if (!m_loaded) return;
    m_realtime = static_cast<float>(scene.Ticks()) * 0.07f;

    // Speech bubbles expire.
    const int64_t now = scene.NowMs();
    m_bubbles.erase(std::remove_if(m_bubbles.begin(), m_bubbles.end(),
                                   [&](const FloatingText& f) { return f.untilMs <= now; }),
                    m_bubbles.end());
    if (m_worldTextUntil <= now) m_worldText.clear();

    for (Trigger& t : m_triggers) {
        if (Spent(t)) continue;
        if ((t.mask & 1) != 0 && t.nextEval < m_realtime) {
            if (!t.armed) {
                t.nextEval = t.delay + m_realtime;
                bool all = true;
                for (const ScriptObj& c : t.conds) {
                    if (!EvaluateCondition(scene, c)) {
                        all = false;
                        break;
                    }
                }
                if (t.conds.empty()) all = false;   // a trigger with no conditions never fires
                if (t.pending || all) t.armed = true;
            }
        }
        if (!t.armed) continue;
        RunActions(scene, t);
        if (m_end != MissionEnd::None) break;
    }
    EvaluateEvents(scene);
}

void MissionScript::EvaluateEvents(Scene& scene) {
    // Event-driven triggers (mask bit 2 "Speech Occured") are evaluated once
    // against the events raised this tick, then the queue is cleared.
    if (!m_pendingSpeechEvents.empty()) {
        for (Trigger& t : m_triggers) {
            if ((t.mask & 4) == 0) continue;
            if (Spent(t)) continue;
            bool all = true;
            for (const ScriptObj& c : t.conds) {
                if (!EvaluateCondition(scene, c)) {
                    all = false;
                    break;
                }
            }
            if (all) t.armed = true;
        }
        m_pendingSpeechEvents.clear();
    }
    // The skill events, the same way: each one is the event the "Skill Use
    // Occured" triggers (mask 2) are evaluated against, once.
    for (const SkillEvent& ev : m_pendingSkillEvents) {
        m_skillEvent = &ev;
        for (Trigger& t : m_triggers) {
            if ((t.mask & 2) == 0) continue;
            if (Spent(t)) continue;
            bool all = true;
            for (const ScriptObj& c : t.conds) {
                if (!EvaluateCondition(scene, c)) {
                    all = false;
                    break;
                }
            }
            if (all) t.armed = true;
        }
    }
    m_skillEvent = nullptr;
    m_pendingSkillEvents.clear();
}

void MissionScript::RaiseSkillEvent(const std::string& skill, int32_t user, int32_t target) {
    SkillEvent e;
    e.skill = skill;
    e.user = user;
    e.target = target;
    m_pendingSkillEvents.push_back(e);
}

void MissionScript::CountPlayerKill(int32_t killerPlayer, int32_t victimPlayer) {
    if (killerPlayer < 0 || victimPlayer < 0) return;
    if (static_cast<size_t>(killerPlayer) >= m_players.size()) return;
    std::vector<uint32_t>& kills = m_players[static_cast<size_t>(killerPlayer)].kills;
    const size_t of = static_cast<size_t>(victimPlayer);
    if (of >= kills.size()) kills.resize(of + 1);
    ++kills[of];
}

void MissionScript::RaiseSpeechEvent(const std::string& event) {
    if (event.empty() || EqualsCI(event, "None")) return;
    m_pendingSpeechEvents.push_back(event);
    Logf("speech event: %s", event.c_str());
}

// The mission's own locale directory, which is the `.mis` basename --
// `Ui::LoadMissionStrings` (ui_screens.cpp) derives the string tables the same
// way.
void MissionScript::PlaySpeechLine(Scene& scene, const std::string& key) {
    Audio* audio = scene.GetAudio();
    if (audio == nullptr || !audio->Enabled() || key.empty()) return;
    std::string base = m_path;
    const size_t slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    const size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    SoundRequest r;
    r.file = "locale/missions/" + base + "/" + key + ".mp3";
    // Speech has no place in the world, and one line cuts off the last,
    // whoever speaks (`ResolveAndPlayForcedSpeechForEntity@004fb2b0`).
    r.source = kSpeechSource;
    r.channel = kChanVoice;
    r.why = "speech";
    audio->Play(r);
}

void MissionScript::PlayWav(Scene& scene, const std::string& unit, const std::string& file) {
    Audio* audio = scene.GetAudio();
    if (audio == nullptr || !audio->Enabled() || file.empty()) return;
    SoundRequest r;
    r.file = file;
    r.why = "script";
    // `ActionPlayWav::Vtable15@006823a0`: every unit with the tag sounds it, as
    // a voice does.  When there is none it plays flat.
    bool placed = false;
    const std::vector<LiveEntity>& es = scene.Entities();
    for (size_t i = 0; i < es.size() && !unit.empty(); ++i) {
        if (es[i].tag != unit) continue;
        placed = true;
        r.channel = kChanVoice;
        r.source = EntitySource(static_cast<int>(i));
        r.positional = true;
        r.x = es[i].wpos[0];
        r.y = es[i].wpos[1];
        r.z = es[i].wpos[2];
        audio->Play(r);
    }
    if (!placed) audio->Play(r);
}

void MissionScript::PlaySpeechNode(Scene& scene, int32_t entity, const std::string& node) {
    for (const SpeechNode& s : m_speech) {
        if (!EqualsCI(s.name, node.c_str())) continue;
        for (int i = 0; i < 6; ++i) {
            if (s.line[i].empty() || EqualsCI(s.line[i], "None")) continue;
            FloatingText f;
            f.entity = entity;
            f.text = s.line[i];   // the LOCALE KEY; the interface resolves it
            f.untilMs = scene.NowMs() + kSpeechMs;
            m_bubbles.push_back(f);
            // MILESTONE 13: the line the bubble shows is also the name of its
            // recording.  Nothing in the dumps builds a speech path -- the
            // speech window is not in the 50 exported functions -- but the
            // correspondence in the shipped data is exact and total:
            // `<speech_node>` "Hawk_A00_W" has line[0] "M01_Hawkeye_A00_W" and
            // `loc-mis_A.bos` carries
            // `locale/missions/mission01/M01_HAWKEYE_A00_W.MP3`.  Case differs
            // freely on both the stem and the extension, hence the
            // case-insensitive resolve.  Missing audio is normal: only some
            // lines were recorded, and the locale string is the fallback.
            PlaySpeechLine(scene, s.line[i]);
            if (!s.event[i].empty()) RaiseSpeechEvent(s.event[i]);
            break;   // one line per node play; the rest are the random pool
        }
        Logf("speech '%s' by entity %d", node.c_str(), entity);
        return;
    }
    Logf("speech node not found: %s", node.c_str());
}

// ---------------------------------------------------------------------------
// --triggers
// ---------------------------------------------------------------------------
namespace {

std::string DescribeObj(const ScriptObj& o) {
    std::string s = o.cls;
    // The editor's own one-line form is each class's GetDescription (vtable
    // slot 4), e.g. ActionCompleteObjective::GetDescription @00680270 formats
    // "Complete Objective %s"; rather than transcribe forty format strings this
    // prints the class name and every property the record actually carries.
    for (const ft::EshProp& p : o.esh.props) {
        if (p.name == "esbin") continue;
        s += "\n         " + p.name + " = ";
        std::string str;
        if (ft::EshTypeIsString(p.type) && o.esh.GetString(p.name, &str)) {
            s += "\"" + str + "\"";
        } else if (p.type == 3 && p.payload.size() == 4) {
            s += std::to_string(ReadI32(p.payload.data()));
        } else if (p.type == 1 && p.payload.size() == 1) {
            s += p.payload[0] ? "true" : "false";
        } else if (p.type == 2 && p.payload.size() == 4) {
            float f;
            std::memcpy(&f, p.payload.data(), 4);
            s += std::to_string(f);
        } else if (p.type == 17) {
            s += "player " + std::to_string(PlayerRefFromPayload(p.payload));
        } else if (p.type == 18) {
            s += QualifiedNumber::FromPayload(p.payload).Describe();
        } else if (p.type == 20) {
            const StringPair sp = StringPair::FromPayload(p.payload);
            s += "(" + sp.first + ", " + sp.second + ")";
        } else {
            s += "<type " + std::to_string(p.type) + ", " + std::to_string(p.payload.size()) +
                 " bytes>";
        }
    }
    return s;
}

}  // namespace

std::string MissionScript::DescribeState() const {
    std::string s;
    auto add = [&](const std::string& line) { s += "SCRIPT " + line + "\n"; };
    for (const auto& kv : m_vars) add("var " + kv.first + " = " + kv.second);
    for (const auto& kv : m_cvars) add("campaign var " + kv.first + " = " + kv.second);
    for (const TimerState& t : m_timers) {
        add("timer " + t.name + " " + std::to_string(t.valueMs) + (t.descending ? " down" : " up") +
            (t.stopped ? " stopped" : "") + (t.shown ? " shown" : ""));
    }
    for (const Objective& o : m_objectives) {
        add("objective " + o.key + (IsCompleted(o.key) ? " completed" : ""));
    }
    for (size_t i = 0; i < m_players.size(); ++i) {
        std::string kills;
        for (size_t k = 0; k < m_players[i].kills.size(); ++k) {
            const uint32_t n = m_players[i].kills[k];
            if (n != 0) kills += " " + std::to_string(k) + ":" + std::to_string(n);
        }
        add("player " + std::to_string(i) + " team " + std::to_string(m_players[i].team) +
            (kills.empty() ? "" : " kills" + kills));
    }
    for (int32_t a = 0; a < 9; ++a) {
        for (int32_t b = 0; b < 9; ++b) {
            if (m_relation[a][b] == m_align[a][b]) continue;
            add("relation " + std::to_string(a) + "," + std::to_string(b) + " " +
                std::to_string(m_align[a][b]) + " now " + std::to_string(m_relation[a][b]));
        }
    }
    size_t live = 0, armed = 0, begun = 0;
    for (const Trigger& t : m_triggers) {
        if (Spent(t)) continue;
        ++live;
        if (t.armed) ++armed;
        for (const ScriptObj& a : t.actions) begun += a.started && !a.finished ? 1 : 0;
    }
    add("triggers " + std::to_string(live) + " armed " + std::to_string(armed) +
        " actions under way " + std::to_string(begun));
    add("experience " + std::to_string(m_experience) + " reputation " +
        std::to_string(m_reputation) + " debrief " + std::to_string(m_debrief.size()) +
        (m_missionComplete ? " complete " + m_missionCompleteKey : ""));
    return s;
}

std::string MissionScript::Describe() const {
    std::string s = m_info + "\n";
    s += "\nteams:\n";
    for (size_t i = 0; i < m_teams.size(); ++i) {
        s += "  " + std::to_string(i) + " " + m_teams[i].name + "\n";
    }
    s += "alignment matrix (row = actor's team, column = the other; <0 hostile):\n     ";
    for (size_t b = 0; b < m_teams.size(); ++b) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%4zu", b);
        s += buf;
    }
    s += "\n";
    for (size_t a = 0; a < m_teams.size(); ++a) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%3zu: ", a);
        s += buf;
        for (size_t b = 0; b < m_teams.size(); ++b) {
            std::snprintf(buf, sizeof(buf), "%4d", static_cast<int>(m_align[a][b]));
            s += buf;
        }
        s += "   " + m_teams[a].name + "\n";
    }
    s += "\nplayers:\n";
    for (size_t i = 0; i < m_players.size(); ++i) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "  %2zu %-28s side=%d team=%d (%s)\n", i,
                      m_players[i].name.c_str(), m_players[i].side, m_players[i].team,
                      m_players[i].team < static_cast<int32_t>(m_teams.size())
                          ? m_teams[static_cast<size_t>(m_players[i].team)].name.c_str()
                          : "?");
        s += buf;
    }
    s += "\nzones:\n";
    for (const WorldZone& z : m_zones) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "  %-16s [%.1f %.1f %.1f] .. [%.1f %.1f %.1f]\n",
                      z.name.c_str(), z.box[0], z.box[1], z.box[2], z.box[3], z.box[4], z.box[5]);
        s += buf;
    }
    s += "\ntriggers:\n";
    for (size_t i = 0; i < m_triggers.size(); ++i) {
        const Trigger& t = m_triggers[i];
        char buf[512];
        std::snprintf(buf, sizeof(buf), "\n[%02zu] \"%s\"  delay=%gs %s%s\n", i, t.name.c_str(),
                      t.delay, t.repeat ? "repeating" : "one-shot",
                      t.mask != 1 ? "  (event-driven)" : "");
        s += buf;
        for (const ScriptObj& c : t.conds) s += "    IF   " + DescribeObj(c) + "\n";
        for (const ScriptObj& a : t.actions) s += "    DO   " + DescribeObj(a) + "\n";
    }
    return s;
}

}  // namespace game
