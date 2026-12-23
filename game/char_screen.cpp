// char_screen.cpp -- the character screen.  See char_screen.h.
//
// Positions are inside the window, 800 x 472, and are the literals of
// `WCharacter::WCharacter@00458b40` and of the methods named beside each group.

#include "char_screen.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

#include "audio.h"
#include "scene.h"
#include "ui.h"

namespace game {
namespace {

// A number that equipment raises or lowers, against the plain sheet's.
constexpr uint32_t kRaised = 0x6EA0FF, kLowered = 0xFF3C1E;
constexpr uint32_t kWhite = 0xFFFFFF, kGrey = 0xA0A0A0;

// `UpdateCharacterStatusEffectsDisplay@004612d0`: the twelve derived numbers of
// the sheet, from the table at 0x00898f34, and which of them are percentages.
const char* const kDerivedKeys[12] = {
    "armorClass",   "meleeDamage",     "bonusDamage",     "normalResist",
    "poisonResist", "radiationResist", "maxActionPoints", "maxCarryWeight",
    "healRate",     "criticalChance",  "skillPerLevel",   "levelsPerPerk"};
const bool kDerivedPercent[12] = {false, false, true,  true,  true,  true,
                                  false, false, false, false, false, false};
const char* const kSpecialKeys[7] = {"strength",     "perception", "endurance", "charisma",
                                     "intelligence", "agility",    "luck"};

// The list under the tabs, `WStdListBox`: eight rows and a bit.
constexpr int32_t kListX0 = 14, kListY0 = 360, kListX1 = 288, kListY1 = 461, kListPitch = 12;
constexpr int32_t kListRows = (kListY1 - kListY0) / kListPitch;
// The description panel, `WPipDesc@004ba380`, and its text.
constexpr int32_t kPipX = 305, kPipY = 261, kPipW = 288;
// `WPickList@004b5fd0`: a list, a description and two buttons on
// `gui/back/Perks.zar`, 613 x 227.  RECONSTRUCTION: centred over this screen.
constexpr int32_t kPickX = (CharScreen::kWidth - 613) / 2, kPickY = (CharScreen::kHeight - 227) / 2;
constexpr int32_t kPickListX0 = 36, kPickListY0 = 47, kPickListX1 = 288, kPickRows = 11;
constexpr int32_t kPickPipX = 310, kPickPipY = 20;
constexpr int32_t kPipTextY0 = 47, kPipTextY1 = 172;
// `WScrollBar@007109a0`: as wide as its arrows.
constexpr int32_t kScrollW = 11, kScrollArrow = 9;

// Skill rows (`CreateSkillSelectionButtons@004624c0`).
constexpr int32_t kSkillX = 340, kSkillY = 68, kSkillPitch = 10;

std::string Fmt(const char* f, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return std::string(buf);
}

void Specials(const Attributes& a, int32_t out[7]) {
    const int32_t v[7] = {a.strength,     a.perception, a.endurance, a.charisma,
                          a.intelligence, a.agility,    a.luck};
    std::copy(v, v + 7, out);
}

void Derived(const Attributes& a, int32_t out[12]) {
    const int32_t v[12] = {a.armorClass,   a.meleeDamage, a.bonusDamage,     a.resist[kDmgNormal],
                           a.poisonResist, a.radResist,   a.maxActionPoints, a.maxCarryWeight,
                           a.healRate,     a.criticalChance, a.skillPerLevel, a.levelsPerPerk};
    std::copy(v, v + 12, out);
}

uint32_t Compared(int32_t shown, int32_t bare, uint32_t same) {
    return shown > bare ? kRaised : shown < bare ? kLowered : same;
}

// `part` 0..1 of the way from `rgb` to `to`.
uint32_t Towards(uint32_t rgb, uint32_t to, double part) {
    uint32_t out = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        const double a = (rgb >> shift) & 0xFF, b = (to >> shift) & 0xFF;
        out |= static_cast<uint32_t>(a + (b - a) * part) << shift;
    }
    return out;
}

// A scroll bar between two arrows (`WScroller::ResizeAndRecolorTrack
// @007101a0`): the frame at a quarter of the window's colour, the thumb at 0.6
// with an edge at 0.3.  The thumb's least length is a RECONSTRUCTION.
void DrawScroller(Canvas* c, int32_t x, int32_t y0, int32_t y1, int32_t top, int32_t page,
                  int32_t total, uint32_t rgb) {
    auto frame = [&](int32_t fx0, int32_t fy0, int32_t fx1, int32_t fy1, uint32_t col) {
        c->Fill(fx0, fy0, fx1, fy0 + 1, col);
        c->Fill(fx0, fy1 - 1, fx1, fy1, col);
        c->Fill(fx0, fy0, fx0 + 1, fy1, col);
        c->Fill(fx1 - 1, fy0, fx1, fy1, col);
    };
    frame(x, y0, x + kScrollW, y1, Towards(0, rgb, 0.25));
    const int32_t track = y1 - y0;
    const int32_t len = std::max(kScrollW, track * page / total);
    const int32_t at = y0 + (track - len) * top / std::max(1, total - page);
    c->Fill(x + 2, at + 2, x + kScrollW - 2, at + len - 2, Towards(0, rgb, 0.6));
    frame(x + 2, at + 2, x + kScrollW - 2, at + len - 2, Towards(0, rgb, 0.3));
}

}  // namespace

// ---------------------------------------------------------------------------
// Opening and closing.
// ---------------------------------------------------------------------------
void CharScreen::Follow(Scene* scene) {
    const int32_t sel = scene->Selected();
    if (sel == m_member) return;
    if (m_member >= 0) Accept(scene);
    Close();
    if (sel < 0 || static_cast<size_t>(sel) >= scene->Entities().size()) return;
    const LiveEntity& e = scene->Entities()[static_cast<size_t>(sel)];
    if (!e.isCombatant) return;
    m_member = sel;
    m_readOnly = e.dead || !scene->IsPlayerOwned(sel);
    m_edit = SheetEdit(e.base, e.attr);
    m_skill = 0;
    m_tab = 0;
    m_rowTop = 0;
    m_down = kNone;
    Show(SkillName(0));
    scene->StatsAtMost(e, m_most);
    OfferPerk();
}

// ---------------------------------------------------------------------------
// Picking a perk: `WCharacter::ApplyMutateTraitAtLevelUp@0045aa90`, which asks as
// the screen opens, and again until none is due, none can be had or the player
// cancels.  Like the points, a perk only counts once Done closes the screen.
// ---------------------------------------------------------------------------
const char* CharScreen::ChoiceName(Pick what, int32_t choice) {
    return what == Pick::Perk ? PerkName(choice)
         : what == Pick::Tag  ? SkillName(choice)
                              : OTraitName(choice);
}

void CharScreen::OfferPerk() {
    m_pick = Pick::None;
    if (!m_readOnly && m_edit.Base().perksToTake > 0) StartPick(Pick::Perk);
}

void CharScreen::StartPick(Pick what) {
    // What they are by themselves: gear, chems and injuries make no difference.
    const Attributes& a = m_edit.Bare();
    m_choices.clear();
    int32_t count = kOtHuman;    // the traits before the races
    if (what == Pick::Perk) count = kPerkCount;
    if (what == Pick::Tag) count = kSkillCount;
    for (int32_t i = 0; i < count; ++i) {
        const bool can = what == Pick::Perk    ? CanTakePerk(a, i, m_most)
                         : what == Pick::Tag   ? !a.tagged[i]
                         : what == Pick::Trait ? CanTakeTrait(a, i)
                                               : a.otrait[i];
        if (can) m_choices.push_back(i);
    }
    const Locale& loc = m_ui->Strings();
    auto name = [&](int32_t i) { return loc.Get(std::string("name_") + ChoiceName(what, i)); };
    std::sort(m_choices.begin(), m_choices.end(),
              [&](int32_t p, int32_t q) { return name(p) < name(q); });
    m_pick = m_choices.empty() ? Pick::None : what;
    m_choice = -1;
    m_choiceTop = 0;
    m_textTop = 0;
}

void CharScreen::PickDone() {
    if (m_choice < 0) return;    // RECONSTRUCTION: Done waits for a choice
    const int32_t picked = m_choices[static_cast<size_t>(m_choice)];
    int32_t choice = -1, lost = -1;
    if (m_pick == Pick::Perk) {
        m_perk = picked;
        if (picked == kPerkTag || picked == kPerkMutate) {
            StartPick(picked == kPerkTag ? Pick::Tag : Pick::Trait);
            if (m_pick != Pick::None) return;
        }
    } else if (m_pick == Pick::Trait) {
        choice = m_gained = picked;
        StartPick(Pick::Lose);
        if (m_pick != Pick::None) return;    // nobody without traits has one to lose
    } else if (m_pick == Pick::Lose) {
        choice = m_gained;
        lost = picked;
    } else {
        choice = picked;
    }
    m_edit.TakePerk(m_perk, choice, lost);
    OfferPerk();
}

void CharScreen::DrawPick(Canvas* c, const LiveEntity& e) {
    const Style& st = m_ui->Styles();
    const Locale& loc = m_ui->Strings();
    const int32_t x = m_x + kPickX, y = m_y + kPickY;
    m_spots.clear();    // nothing under it can be clicked
    c->Blit(*m_ui->Resources()->Image("gui/back/Perks.zar"), x, y);
    const char* title = m_pick == Pick::Perk    ? "char_pickPerk"
                        : m_pick == Pick::Tag   ? "char_pickTag"
                        : m_pick == Pick::Trait ? "char_pickTrait"
                                                : "char_loseTrait";
    st.large.DrawAligned(c, x + 40, y + 16, x + kPickListX1, y + 39, loc.Get(title), st.bosText, 0);

    const int32_t total = static_cast<int32_t>(m_choices.size());
    const bool bar = total > kPickRows;
    m_choiceTop = std::max(0, std::min(m_choiceTop, total - kPickRows));
    const int32_t x1 = x + kPickListX1 - (bar ? kScrollW : 0);
    for (int32_t i = 0; i < kPickRows && m_choiceTop + i < total; ++i) {
        const int32_t row = m_choiceTop + i, ry = y + kPickListY0 + kListPitch * i;
        const std::string key = ChoiceName(m_pick, m_choices[static_cast<size_t>(row)]);
        st.normal.Draw(c, x + kPickListX0 + 2, ry, loc.Get("name_" + key),
                       row == m_choice ? st.consoleSelect : st.consoleGreen);
        AddSpot(x + kPickListX0, ry, x1, ry + kListPitch, kChoice0 + row);
    }
    if (bar) {
        const int32_t y0 = y + kPickListY0, y1 = y0 + kListPitch * kPickRows;
        Button(c, x1, y0, "gui/btn/scrollu", kPickUp);
        Button(c, x1, y1 - kScrollArrow, "gui/btn/scrolld", kPickDown);
        DrawScroller(c, x1, y0 + kScrollArrow, y1 - kScrollArrow, m_choiceTop, kPickRows, total,
                     st.consoleGreen);
    }
    if (m_choice >= 0) {
        DrawDescription(c, e, x + kPickPipX, y + kPickPipY,
                        ChoiceName(m_pick, m_choices[static_cast<size_t>(m_choice)]));
    }
    SmallButton(c, x + 30, y + 190, kPickDone, "genericGui_done");
    SmallButton(c, x + 160, y + 190, kPickCancel, "genericGui_cancel");
}

// `WCharacter::FinalizeCharacterCreation@00467900`: the edited sheet becomes the
// member's, and the hit points stay as they are.
void CharScreen::Accept(Scene* scene) {
    if (m_member < 0 || !m_edit.Changed()) return;
    // PORT ADDITION.  The mission runs on behind the window, so experience can
    // have come in since it opened; the edited sheet gets it too.
    const LiveEntity& e = scene->Entities()[static_cast<size_t>(m_member)];
    const int32_t earned = e.base.experience - m_edit.Opened().experience;
    scene->SetBaseSheet(m_member, m_edit.Base());
    scene->GrantExperience(m_member, earned, false);
    m_edit = SheetEdit(e.base, e.attr);
}

// ---------------------------------------------------------------------------
// Drawing.
// ---------------------------------------------------------------------------
void CharScreen::Draw(Scene* scene, Canvas* c, int32_t x, int32_t y) {
    m_x = x;
    m_y = y;
    m_spots.clear();
    c->Blit(*m_ui->Resources()->Image("gui/back/CharReview.zar"), x, y);
    if (m_member < 0) return;
    const LiveEntity& e = scene->Entities()[static_cast<size_t>(m_member)];
    DrawSquad(scene, c);
    DrawTopBar(c, e);
    DrawAttributes(c);
    DrawStatus(scene, c, e);
    DrawSkills(c);
    DrawTabs(c, e);
    DrawDescription(c, e, x + kPipX, y + kPipY, m_key);
    DrawButtons(c);
    if (m_pick != Pick::None) DrawPick(c, e);
}

// `WPortraitWindow@004d3d80`: the squad, two by three, at (600, 0).
// `WPortrait::RenderPortraitAndPointsLabel@004bc7d0` tints a portrait with the
// console green, or red for the dead: three quarters of it, and a quarter of
// white, for the member shown, and a dim quarter of it for the others.
void CharScreen::DrawSquad(Scene* scene, Canvas* c) {
    const Style& st = m_ui->Styles();
    const std::vector<int32_t> squad = Ui::SquadList(scene);
    for (size_t i = 0; i < squad.size() && i < 6; ++i) {
        const LiveEntity& e = scene->Entities()[static_cast<size_t>(squad[i])];
        const int32_t px = m_x + (i % 2 == 0 ? 626 : 706);
        const int32_t py = m_y + 36 + static_cast<int32_t>(i / 2) * 131;
        const Art* face = m_ui->Resources()->Image("gui/char/" + e.displayName + ".zar");
        if (!face->ok) face = m_ui->Resources()->Image("gui/char/no_char.zar");
        const bool shown = squad[i] == m_member;
        float tint[3];
        for (int k = 0; k < 3; ++k) {
            const uint32_t green = (st.consoleGreen >> (16 - 8 * k)) & 0xFF;
            const float dead = k == 0 ? 0.5f : 0.0f;
            const float lit = e.dead ? dead : static_cast<float>(green) / 255.0f;
            tint[k] = shown ? lit * 0.75f + 0.25f : lit * 0.25f;
        }
        c->BlitTinted(*face, px, py, tint[0], tint[1], tint[2]);
        const int32_t x1 = px + face->w, y1 = py + face->h;
        if (shown) {
            c->Fill(px, py, x1, py + 1, st.consoleGreen);
            c->Fill(px, y1 - 1, x1, y1, st.consoleGreen);
            c->Fill(px, py, px + 1, y1, st.consoleGreen);
            c->Fill(x1 - 1, py, x1, y1, st.consoleGreen);
        }
        const Art* rank = m_ui->Resources()->Image("gui/rank/" + e.rank + ".zar");
        if (rank->ok) c->Blit(*rank, x1 - rank->w, y1 - rank->h);
        AddSpot(px, py, x1, y1, kSquad0 + static_cast<int32_t>(i));
    }
}

// `CreateNameAgeSexRaceButtons@0045ba70`.  Outside creation the four buttons
// only show the member's own description.
void CharScreen::DrawTopBar(Canvas* c, const LiveEntity& e) {
    const Locale& loc = m_ui->Strings();
    const Attributes& a = m_edit.Base();
    const std::string race = e.raceType.empty() ? std::string("BOS") : e.raceType;
    const struct {
        const char* art;
        int32_t x;
        std::string text;
    } kButtons[4] = {
        {"cname", 0, e.ShownName()},
        // `Actor::GetActorAge@0057db40`: the sheet's age is that of 2197.
        {"cage", 135, Fmt("%s %d", loc.Get("name_age").c_str(), a.age + m_year - 2197)},
        {"csex", 215, loc.Get(a.sex == 0 ? "trait_male" : "trait_female")},
        {"crace", 296, loc.Get("name_" + race)},
    };
    for (int32_t i = 0; i < 4; ++i) {
        const auto& b = kButtons[i];
        const Art* art = m_ui->Resources()->Image(std::string("gui/btn/") + b.art + "_up.zar");
        const int32_t x0 = m_x + b.x, x1 = x0 + art->w, y1 = m_y + art->h;
        const bool down = Pressed(kMember0 + i);
        if (down) art = m_ui->Resources()->Image(std::string("gui/btn/") + b.art + "_dn.zar");
        c->Blit(*art, x0, m_y);
        const int32_t moved = down ? 2 : 0;
        m_ui->Styles().large.DrawAligned(c, x0 + moved, m_y + moved, x1 + moved, y1 + moved, b.text,
                                         m_ui->Styles().bosText, 2);
        AddSpot(x0, m_y, x1, y1, kMember0 + i);
    }
}

// `BuildAttributeSpinnerControls@0045f1e0`.
void CharScreen::DrawAttributes(Canvas* c) {
    const Style& st = m_ui->Styles();
    const Locale& loc = m_ui->Strings();
    int32_t shown[7], bare[7];
    Specials(m_edit.Shown(), shown);
    Specials(m_edit.Bare(), bare);
    for (int32_t i = 0; i < 7; ++i) {
        const int32_t y = m_y + 59 + 32 * i;
        const std::string key = kSpecialKeys[i];
        Label(c, st.large, m_x + 7, y - 22, m_x + 36, y, loc.Get("short_" + key), st.bosText, 2,
              key);
        Digits(c, m_x + 39, y - 19, shown[i], Compared(shown[i], bare[i], kWhite));
        // `FormatStatRateLabel@00460300`
        const int32_t rate = std::min(10, std::max(1, shown[i]));
        Label(c, st.console, m_x + 78, y - 18, m_x + 132, y + 4,
              loc.Get("stat_rate" + std::to_string(rate)), st.consoleGreen, 0, key);
    }

    // `UpdateLevelExperienceLabel@00460360`
    const Attributes& a = m_edit.Shown();
    const int level = LevelForExperience(a.experience);
    int32_t xp = a.experience, next = ExperienceForLevel(level + 1);
    const char* unit = "";
    if (next > 999999) {
        xp /= 1000;
        next /= 1000;
        unit = "K";
        if (next > 99999) {
            xp /= 1000;
            next /= 1000;
            unit = "M";
        }
    }
    auto line = [&](int32_t y, const char* key, const std::string& value) {
        Label(c, st.console, m_x + 22, m_y + y, m_x + 142, m_y + y + 10,
              loc.Get(std::string("name_") + key) + ": " + value, st.consoleGreen, 0, key);
    };
    line(275, "level", std::to_string(level));
    line(286, "experience", std::to_string(xp) + unit);
    line(297, "nextLevel", std::to_string(next) + unit);
}

// `BuildCharacterStatComparisonRows@00460e90`: the member's condition, then the
// derived numbers.  Poison and radiation have a row each, and the others,
// `UpdateCharacterStatusEffectsDisplay@004612d0`, share the six after them.  The
// port has no unconsciousness, stunning or bandages to list.
void CharScreen::DrawStatus(Scene* scene, Canvas* c, const LiveEntity& e) {
    const Style& st = m_ui->Styles();
    const Locale& loc = m_ui->Strings();
    const int32_t x0 = m_x + 170, x1 = m_x + 288;
    Line(c, x0, m_y + 47, x1, loc.Get("name_maxHitPoints"), 73, Fmt("%d/%d", e.hp, e.maxHp),
         st.consoleGreen, "maxHitPoints");
    // Red, and the worse it is the nearer to yellow.
    auto illness = [&](int32_t y, const char* key, float green) {
        const uint32_t g = static_cast<uint32_t>(std::min(1.0f, green) * 255.0f);
        const uint32_t rgb = (kLowered & 0xFF00FF) | g << 8;
        Label(c, st.console, x0, m_y + y, x1, m_y + y + 11,
              loc.Get(std::string("name_") + key), rgb, 0, key);
    };
    if (e.poisonPoints > 0) {
        illness(58, "poisoned", static_cast<float>(e.poisonPoints) * 0.01f + 0.2f);
    }
    if (e.radLevel > 0) illness(69, "radiated", static_cast<float>(e.radLevel) * 0.2f + 0.4f);
    bool addicted = false, withdrawal = false;
    for (const ChemEffect& chem : e.chems) {
        addicted |= chem.addicted;
        withdrawal |= chem.stage == 3 && !chem.lasting;
    }
    const struct { bool on; const char* key; } conditions[] = {
        {Scene::Hurt(e, kLocEyes), "blind"},
        {scene->IsImmobilized(e), "immobile"},
        {Scene::Hurt(e, kLocHead), "concussed"},
        {scene->IsEncumbered(e), "encumbered"},
        {Scene::IsWinded(e), "winded"},
        {Scene::Hurt(e, kLocRightArm), "cripRArm"},
        {Scene::Hurt(e, kLocLeftArm), "cripLArm"},
        {Scene::Hurt(e, kLocRightLeg), "cripRLeg"},
        {Scene::Hurt(e, kLocLeftLeg), "cripLLeg"},
        {addicted, "addicted"},
        {scene->Overdosed(e), "overdosed"},
        {withdrawal, "withdrawl"}};
    int32_t row = 0;
    for (const auto& condition : conditions) {
        if (!condition.on || row == 6) continue;
        Line(c, x0, m_y + 80 + 11 * row++, x1, loc.Get(std::string("name_") + condition.key), 0,
             "", st.consoleGreen, condition.key);
    }
    int32_t shown[12], bare[12];
    Derived(m_edit.Shown(), shown);
    Derived(m_edit.Bare(), bare);
    for (int32_t i = 0; i < 12; ++i) {
        const std::string key = kDerivedKeys[i];
        Line(c, x0, m_y + 174 + 11 * i, x1, loc.Get("short_" + key), 87,
             Fmt(kDerivedPercent[i] ? "%d%%" : "%d", shown[i]),
             Compared(shown[i], bare[i], st.consoleGreen), key);
    }
}

// `CreateSkillSelectionButtons@004624c0`, coloured by
// `UpdateTaggedSkillCheckboxLayout@00463640`.
void CharScreen::DrawSkills(Canvas* c) {
    const Style& st = m_ui->Styles();
    const Locale& loc = m_ui->Strings();
    Label(c, st.large, m_x + 325, m_y + 36, m_x + 453, m_y + 63, loc.Get("name_skills"), st.bosText,
          0, "skills");
    Label(c, st.large, m_x + 530, m_y + 36, m_x + 581, m_y + 63, loc.Get("short_skillPoints"),
          st.bosText, 0, "skillPoints");
    const int32_t points = m_edit.Base().skillPoints;
    Digits(c, m_x + 491, m_y + 40, points, points < 0 ? kLowered : kWhite);

    const Attributes& shown = m_edit.Shown();
    for (int32_t i = 0; i < kSkillCount; ++i) {
        const int32_t y = m_y + kSkillY + kSkillPitch * i;
        const std::string key = SkillName(i);
        const bool on = key == m_key;
        uint32_t name = shown.tagged[i] ? (on ? kWhite : kGrey)
                                        : (on ? st.consoleSelect : st.consoleGreen);
        uint32_t number = on ? name : Compared(shown.skills[i], m_edit.Bare().skills[i], name);
        // A skill the player has changed is paler.
        if (m_edit.Base().skills[i] != m_edit.Opened().skills[i]) {
            name = Towards(name, kWhite, 0.4);
            number = Towards(number, kWhite, 0.4);
        }
        st.console.DrawAligned(c, m_x + kSkillX, y, m_x + 575, y + kSkillPitch,
                               loc.Get("name_" + key), name, 0);
        st.console.DrawAligned(c, m_x + kSkillX + 200, y, m_x + 575, y + kSkillPitch,
                               Fmt("%d%%", shown.skills[i]), number, 0);
        AddSpot(m_x + kSkillX, y, m_x + 575, y + kSkillPitch, kKey, key);
    }
    if (m_readOnly) return;
    const int32_t sx = m_x + 554, sy = m_y + 58 + kSkillPitch * m_skill;
    c->Blit(*m_ui->Resources()->Image("gui/btn/sk_slider.zar"), sx, sy);
    Button(c, sx + 24, sy + 4, "gui/btn/splus", kPlus);
    Button(c, sx + 24, sy + 15, "gui/btn/sminus", kMinus);
}

// The tab bar and the list of the tab that's open:
// `PopulateTraitPerkStatusList@00465880` for the first tab and
// `PopulateRankAndReputationStatusList@00466400` for the second.  The third
// lists kills by race, which the port doesn't count.
std::vector<CharScreen::Row> CharScreen::TabRows(const LiveEntity& e) const {
    const Locale& loc = m_ui->Strings();
    const Attributes& a = m_edit.Shown();
    std::vector<Row> rows;
    if (m_tab == 0) {
        rows.push_back({loc.Get("name_sttraits"), "sttraits", true});
        for (int i = 0; i < kOtHuman; ++i) {
            if (!a.otrait[i]) continue;
            rows.push_back({loc.Get(std::string("name_") + OTraitName(i)), OTraitName(i)});
        }
        rows.push_back({});
        rows.push_back({loc.Get("name_stperks"), "stperks", true});
        for (int i = 0; i < kPerkCount; ++i) {
            if (a.perks[i] < 1) continue;
            std::string text = loc.Get(std::string("name_") + PerkName(i));
            if (a.perks[i] > 1) text += Fmt(" (%d)", a.perks[i]);
            rows.push_back({text, PerkName(i)});
        }
    } else if (m_tab == 1 && !e.rank.empty()) {
        rows.push_back({loc.Get("name_rank") + ": " + loc.Get("name_" + e.rank), "rank"});
    }
    return rows;
}

void CharScreen::DrawTabs(Canvas* c, const LiveEntity& e) {
    const Style& st = m_ui->Styles();
    const Locale& loc = m_ui->Strings();
    const int32_t bx = m_x + 2, by = m_y + 318;
    c->Blit(*m_ui->Resources()->Image("gui/btn/statustab" + std::to_string(m_tab + 1) + ".zar"), bx,
            by);
    const struct { int32_t x0, x1; const char* key; } kTabs[3] = {
        {6, 102, "name_perks"}, {100, 194, "name_status"}, {194, 287, "name_kills"}};
    for (int32_t i = 0; i < 3; ++i) {
        st.large.DrawAligned(c, bx + kTabs[i].x0, by, bx + kTabs[i].x1, by + 36,
                             loc.Get(kTabs[i].key), st.bosText, 2);
        AddSpot(bx + kTabs[i].x0, by, bx + kTabs[i].x1, by + 36, kTab0 + i);
    }

    const std::vector<Row> rows = TabRows(e);
    const int32_t total = static_cast<int32_t>(rows.size());
    m_rowTop = std::max(0, std::min(m_rowTop, total - kListRows));
    const bool bar = total > kListRows;
    const int32_t x0 = m_x + kListX0, x1 = m_x + kListX1 - (bar ? kScrollW : 0);
    for (int32_t i = 0; i < kListRows && m_rowTop + i < total; ++i) {
        const Row& row = rows[static_cast<size_t>(m_rowTop + i)];
        const int32_t y = m_y + kListY0 + kListPitch * i;
        const uint32_t rgb = m_rowTop + i == m_row ? st.consoleSelect : st.consoleGreen;
        // `WStdItem::DrawStdItemLabel@006cd4a0`; a heading is underlined.
        const int32_t end = st.normal.Draw(c, x0 + 2, y, row.text, rgb);
        if (row.heading) {
            c->Fill(x0 + 2, y + st.normal.Height(), end, y + st.normal.Height() + 1, rgb);
        }
        if (!row.key.empty()) AddSpot(x0, y, x1, y + kListPitch, kRow0 + m_rowTop + i, row.key);
    }
    if (bar) {
        const int32_t y0 = m_y + kListY0, y1 = m_y + kListY1;
        Button(c, x1, y0, "gui/btn/scrollu", kListUp);
        Button(c, x1, y1 - kScrollArrow, "gui/btn/scrolld", kListDown);
        DrawScroller(c, x1, y0 + kScrollArrow, y1 - kScrollArrow, m_rowTop, kListRows, total,
                     st.consoleGreen);
    }
}

// `WPipDesc::WPipDesc@004ba380`, filled by `UpdateItemStatComparisonStrings
// @004ba750` for a key and `UpdateEntityStatComparison@004ba9d0` for the member,
// and laid out by `UpdateStatComparisonDisplay@004bab00`: the text runs down the
// left and the picture sits in a column at the right, as wide as it needs.
void CharScreen::DrawDescription(Canvas* c, const LiveEntity& e, int32_t x, int32_t y,
                                 const std::string& key) {
    const Style& st = m_ui->Styles();
    const Locale& loc = m_ui->Strings();
    constexpr uint32_t kBlack = 0x000000, kInk = 0x141400;
    std::string title = e.ShownName(), text = "desc_" + e.displayName, note;
    const Art* picture = nullptr;
    if (!key.empty()) {
        title = loc.Get("name_" + key);
        text = "desc_" + key;
        if (loc.Has("mod_" + key)) note = loc.Get("mod_" + key);
        picture = m_ui->Resources()->Image("gui/pip/" + key + ".zar");
    }
    st.tallThin.DrawAligned(c, x + 12, y + 9, x + 287, y + 39, title, kBlack, 0);
    st.console.DrawAligned(c, x + 8, y + 25, x + 283, y + 35, note, kBlack, 1);
    c->Fill(x + 10, y + 36, x + 285, y + 38, kBlack, 0xB4);

    const bool pictured = picture != nullptr && picture->ok;
    const int32_t column =
        std::min(170, std::max(pictured ? 120 : 50, pictured ? picture->w + 10 : 0));
    const int32_t px = kPipW - column;
    if (pictured) {
        c->Blit(*picture, x + px + (column - picture->w) / 2,
                y + kPipTextY0 + (kPipTextY1 - kPipTextY0 - picture->h) / 2);
    }

    // `WTextList@006c8020`.  A text that doesn't fit gets a scroll bar.
    if (!loc.Has(text)) return;
    const int32_t pitch = st.console.Height() + 1;
    const int32_t fit = (kPipTextY1 - kPipTextY0) / pitch;
    const int32_t right = px + 5;
    std::vector<std::string> lines = Ui::Wrap(st.console, loc.Get(text), right - 10);
    const bool bar = static_cast<int32_t>(lines.size()) > fit;
    if (bar) lines = Ui::Wrap(st.console, loc.Get(text), right - 10 - kScrollW);
    const int32_t total = static_cast<int32_t>(lines.size());
    m_textTop = std::max(0, std::min(m_textTop, total - fit));
    for (int32_t i = 0; i < fit && m_textTop + i < total; ++i) {
        st.console.Draw(c, x + 10, y + kPipTextY0 + pitch * i,
                        lines[static_cast<size_t>(m_textTop + i)], kInk);
    }
    if (bar) {
        const int32_t sx = x + right - kScrollW, y0 = y + kPipTextY0, y1 = y + kPipTextY1;
        Button(c, sx, y0, "gui/btn/scrollu", kTextUp);
        Button(c, sx, y1 - kScrollArrow, "gui/btn/scrolld", kTextDown);
        DrawScroller(c, sx, y0 + kScrollArrow, y1 - kScrollArrow, m_textTop, fit, total, kInk);
    }
}

// Small `WBOSButton`s (`@0065bcb0`): one of eleven plates, the lamp at its left
// end, which lights while the button is held, and the label.
void CharScreen::SmallButton(Canvas* c, int32_t x, int32_t y, int32_t id, const char* key) {
    const Art* plate =
        m_ui->Resources()->Image("gui/btn/small/" + std::to_string(id * 7 % 11) + ".zar");
    c->Blit(*plate, x, y);
    c->Blit(*m_ui->Resources()->Image(Pressed(id) ? "gui/btn/small/dn.zar"
                                                  : "gui/btn/small/up.zar"),
            x, y);
    m_ui->Styles().medium.DrawAligned(c, x + kBosLabelSmall.x0, y + kBosLabelSmall.y0,
                                      x + kBosLabelSmall.x1, y + kBosLabelSmall.y1,
                                      m_ui->Strings().Get(key), m_ui->Styles().bosText, 0);
    AddSpot(x, y, x + plate->w, y + plate->h, id);
}

void CharScreen::DrawButtons(Canvas* c) {
    SmallButton(c, m_x + 320, m_y + 442, kDone, "genericGui_done");
    SmallButton(c, m_x + 450, m_y + 442, kCancel, "genericGui_cancel");
}

// ---------------------------------------------------------------------------
// The pieces.
// ---------------------------------------------------------------------------
void CharScreen::Label(Canvas* c, const Font& f, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                       const std::string& text, uint32_t rgb, int align, const std::string& key) {
    f.DrawAligned(c, x0, y0, x1, y1, text, key == m_key ? m_ui->Styles().consoleSelect : rgb,
                  align);
    AddSpot(x0, y0, x1, y1, kKey, key);
}

void CharScreen::Line(Canvas* c, int32_t x0, int32_t y0, int32_t x1, const std::string& text,
                      int32_t tab, const std::string& number, uint32_t rgb,
                      const std::string& key) {
    const Style& st = m_ui->Styles();
    Label(c, st.console, x0, y0, x1, y0 + 11, text, st.consoleGreen, 0, key);
    st.console.DrawAligned(c, x0 + tab, y0, x1, y0 + 11, number,
                           key == m_key ? st.consoleSelect : rgb, 0);
}

void CharScreen::Digits(Canvas* c, int32_t x, int32_t y, int32_t value, uint32_t rgb) {
    const Art* strip = m_ui->Resources()->Image("gui/font/spin_large.png");
    if (!strip->ok) return;
    const int32_t w = strip->w / 14;
    std::string text = Fmt("%02d", value);
    int32_t gx = x + 2 * (w + 2) - w;    // the last digit ends where the two cells do
    for (size_t i = text.size(); i-- > 0; gx -= w + 2) {
        const int32_t glyph = text[i] == '-' ? 13 : text[i] - '0';
        for (int32_t py = 0; py < strip->h; ++py) {
            for (int32_t px = 0; px < w; ++px) {
                const uint8_t* s =
                    &strip->rgba[(static_cast<size_t>(py) * strip->w + glyph * w + px) * 4];
                const uint32_t tinted = (s[0] * ((rgb >> 16) & 0xFF) / 255) << 16 |
                                        (s[1] * ((rgb >> 8) & 0xFF) / 255) << 8 |
                                        (s[2] * (rgb & 0xFF) / 255);
                c->Pixel(gx + px, y + py, tinted, s[3]);
            }
        }
    }
}

void CharScreen::Button(Canvas* c, int32_t x, int32_t y, const std::string& art, int32_t id) {
    const Art* a = m_ui->Resources()->Image(art + (Pressed(id) ? "_dn.zar" : "_up.zar"));
    c->Blit(*a, x, y);
    AddSpot(x, y, x + a->w, y + a->h, id);
}

bool CharScreen::Pressed(int32_t id) const {
    if (m_down != id) return false;
    // The spots are the last frame's, or this one's as far as it's drawn.
    return m_over == id;
}

void CharScreen::AddSpot(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t id,
                         const std::string& key) {
    m_spots.push_back({x0, y0, x1, y1, id, key});
}

const CharScreen::Spot* CharScreen::SpotAt(int32_t x, int32_t y) const {
    // The last one drawn is on top: the slider's buttons over the skill rows.
    for (size_t i = m_spots.size(); i-- > 0;) {
        const Spot& s = m_spots[i];
        if (x >= s.x0 && x < s.x1 && y >= s.y0 && y < s.y1) return &s;
    }
    return nullptr;
}

void CharScreen::Show(const std::string& key) {
    m_key = key;
    m_row = -1;
    m_textTop = 0;
}

void CharScreen::Sound(Scene* scene, const char* wav) const {
    if (scene->GetAudio() != nullptr) scene->GetAudio()->PlayUi(wav, "character screen");
}

// ---------------------------------------------------------------------------
// The mouse.
// ---------------------------------------------------------------------------
void CharScreen::MouseMove(int32_t x, int32_t y) {
    const Spot* s = SpotAt(x, y);
    m_over = s != nullptr ? s->id : static_cast<int32_t>(kNone);
}

void CharScreen::MouseDown(int32_t x, int32_t y) {
    MouseMove(x, y);
    m_down = m_over;
}

// The plus and minus buttons (0x00463b00 and 0x00463ba0): one step, ten with
// Shift held, as many as the points allow with Ctrl.
void CharScreen::StepSkill(bool up, bool shift, bool ctrl) {
    for (int left = shift ? 10 : 1; ctrl || left > 0; --left) {
        if (!(up ? m_edit.RaiseSkill(m_skill) : m_edit.LowerSkill(m_skill))) break;
    }
}

bool CharScreen::MouseUp(Scene* scene, int32_t x, int32_t y, bool shift, bool ctrl) {
    MouseMove(x, y);
    const int32_t down = m_down;
    m_down = kNone;
    const Spot* s = SpotAt(x, y);
    if (s == nullptr || s->id != down) return false;
    const int32_t id = s->id;
    const std::string key = s->key;
    if (id == kDone || id == kCancel) {
        Sound(scene, "sound/game/BUTN_SmallRed.wav");
        if (id == kDone) Accept(scene);
        return true;
    }
    if (id >= kChoice0) {
        m_choice = id - kChoice0;
        m_textTop = 0;
    } else if (id == kPickUp || id == kPickDown) {
        m_choiceTop += id == kPickUp ? -1 : 1;
    } else if (id == kPickDone || id == kPickCancel) {
        Sound(scene, "sound/game/BUTN_SmallRed.wav");
        if (id == kPickDone) PickDone();
        else m_pick = Pick::None;
    } else if (id == kPlus || id == kMinus) {
        Sound(scene, "sound/game/BUTN_Number.wav");
        StepSkill(id == kPlus, shift, ctrl);
    } else if (id == kListUp || id == kListDown) {
        m_rowTop += id == kListUp ? -1 : 1;    // the draw keeps it in range
    } else if (id == kTextUp || id == kTextDown) {
        m_textTop += id == kTextUp ? -1 : 1;
    } else if (id == kKey) {
        Show(key);
        const int skill = SkillIndexFromName(key);
        if (skill >= 0) m_skill = skill;    // 0x00463d90 moves the slider too
    } else if (id >= kRow0) {
        Show(key);
        m_row = id - kRow0;
    } else if (id >= kMember0) {
        Sound(scene, "sound/game/BUTN_Skill.wav");
        Show(std::string());
    } else if (id >= kSquad0) {
        const std::vector<int32_t> squad = Ui::SquadList(scene);
        const size_t i = static_cast<size_t>(id - kSquad0);
        if (i < squad.size()) scene->Select(squad[i]);
        Follow(scene);
    } else if (id >= kTab0) {
        Sound(scene, "sound/game/BUTN_Tab.wav");
        m_tab = id - kTab0;
        m_row = -1;
        m_rowTop = 0;
    }
    return false;
}

}  // namespace game
