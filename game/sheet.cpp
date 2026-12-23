// sheet.cpp -- changing a character's sheet.  See sheet.h.

#include "sheet.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>

namespace game {
namespace {

// A stat that has to be below the most the race can reach.
constexpr int32_t kBelowMost = -1000;

// How two skill requirements join.
enum : int32_t { kFirst = 0, kEither = 1, kBoth = 2 };

// `PerkArray@008a4500`, in `PerkId`'s order.
struct PerkRule {
    int32_t ranks;    // the most of them; 0 is no limit, -1 a perk nobody can take
    int32_t level;
    int32_t special[kStatCount];    // at least this much, or below it when negative
    const char* raises = "";        // the number it changes, and by how much
    int32_t by = 0;
    const char* skill = "";
    int32_t least = 0;
    int32_t join = kFirst;
    const char* otherSkill = "";
    int32_t otherLeast = 0;
    const char* notFor = "";     // races that can't have it
    const char* onlyFor = "";    // the only one that can
};
const PerkRule kPerkRules[] = {
    {1, 3, {0, 5, 0, 0, 0, 0, 0}},  // awareness
    {1, 15, {0, 0, 0, 0, 0, 6, 0}},  // bonusHtHAttacks
    {3, 3, {6, 0, 0, 0, 0, 6, 0}, "meleeDamage", 2},  // bonusHtHDamage
    {2, 6, {0, 0, 0, 0, 0, 5, 0}},  // bonusMove
    {2, 6, {0, 0, 0, 0, 0, 6, 6}},  // bonusRangedDamage
    {1, 15, {0, 6, 0, 0, 6, 7, 0}},  // bonusRateofFire
    {3, 3, {0, 0, 6, 0, 0, 0, 0}, "healRate", 2},  // fasterHealing
    {3, 6, {0, 0, 0, 0, 0, 0, 6}, "criticalChance", 5, "", 0, 0, "", 0, "Mutant"},  // moreCriticals
    {1, 3, {0, 6, 0, 0, 0, 0, 0}},  // nightVision
    {2, 6, {0, 0, 6, 0, 4, 0, 0},  // radResistance
      "radiationResist", 15, "", 0, 0, "", 0, "Ghoul"},
    {3, 3, {0, 0, 6, 0, 0, 0, 6}, "normalResist", 10},  // toughness
    {3, 3, {6, 0, 6, 0, 0, 0, 0}, "maxCarryWeight", 50},  // strongBack
    {1, 9, {0, 7, 0, 0, 6, 0, 0}},  // sharpshooter
    {1, 6, {0, 0, 0, 0, 0, 6, 0}, "", 0, "sneak", 50},  // silentRunning
    {1, 3, {0, 0, 6, 0, 6, 0, 0}, "outdoorsman", 25, "outdoorsman", 40},  // survivalist
    {1, 12, {0, 0, 0, 7, 0, 0, 0}, "", 0, "barter", 75, 0, "", 0, "Deathclaw Dog"},  // masterTrader
    {3, 6, {0, 0, 0, 0, 6, 0, 0}, "skillPerLevel", 2},  // educated
    {1, 3, {0, 7, 0, 0, 5, 6, 0}, "", 0, "firstAid", 40},  // healer
    {-1, 6, {0, 0, 0, 0, 0, 0, 8}},  // fortuneFinder
    {1, 9, {0, 6, 0, 0, 0, 4, 6}, "", 0, "", 0, 0, "", 0, "Mutant"},  // betterCriticals
    {1, 24, {8, 0, 0, 0, 0, 8, 0}, "", 0, "unarmed", 80},  // slayer
    {1, 24, {0, 8, 0, 0, 0, 8, 0}, "", 0, "smallGuns", 80, 0, "", 0, "Deathclaw Dog"},  // sniper
    {1, 18, {0, 0, 0, 0, 0, 10, 0}, "", 0, "sneak", 80, 2, "unarmed", 80},  // silentDeath
    {2, 12, {0, 0, 0, 0, 0, 5, 0}, "maxActionPoints", 1},  // actionBoy
    {2, 12, {0, 0, 4, 0, 0, 0, 0}},  // lifegiver
    {1, 9, {0, 0, 0, 0, 0, 6, 0}, "armorClass", 5},  // dodger
    {2, 6, {0, 0, 3, 0, 0, 0, 0}, "poisonResist", 25},  // snakeater
    {1, 12, {0, 0, 0, 0, 0, 0, 0},  // mrFixit
      "", 0, "repair", 40, 1, "science", 40, "Deathclaw Dog"},
    {1, 12, {0, 0, 0, 0, 0, 0, 0}, "", 0, "firstAid", 40, 1, "doctor", 40},  // medic
    {1, 12, {0, 0, 0, 0, 0, 0, 0}, "", 0, "steal", 50, 2, "lockpick", 50},  // masterThief
    {3, 6, {-9, 0, 0, 0, 0, 0, 0}},  // heaveHo
    {1, 15, {0, 0, 0, 0, 0, 8, 0}, "", 0, "steal", 80},  // pickpocket
    {1, 6, {0, 0, 0, 0, 0, 0, 0}, "", 0, "sneak", 60},  // ghost
    {1, 9, {0, 0, 0, 0, 0, 0, 0}},  // explorer
    {1, 3, {0, 0, 5, 0, 0, 0, 0}},  // flowerChild
    {2, 6, {0, 0, 6, 0, 0, 0, 0}, "", 0, "outdoorsman", 40},  // pathfinder
    {1, 3, {0, 7, 0, 0, 0, 0, 0}},  // scout
    {-1, 9, {0, 0, 0, 0, 0, 0, 4}},  // mysteriousStranger
    {1, 6, {0, 6, 0, 0, 0, 0, 0}, "outdoorsman", 15},  // ranger
    {1, 3, {0, 0, 0, 0, 0, 5, 0}},  // quickPockets
    {3, 3, {0, 0, 0, 0, 4, 0, 0}},  // swiftLearner
    {1, 12, {0, 0, 0, 0, 0, 0, 0}},  // tag
    {1, 9, {0, 0, 0, 0, 0, 0, 0}},  // mutate
    {1, 6, {-9, 0, 0, 0, 0, 0, 0}},  // adrenalineRush
    {-1, 3, {0, 6, 0, 0, 0, 0, 0}},  // cautiousNature
    {1, 3, {0, 0, 0, 0, 6, 0, 0}},  // comprehension
    {1, 9, {0, 0, 0, 0, 0, 4, 0}, "", 0, "traps", 75},  // demolitionExpert
    {1, 6, {0, 0, 0, 0, 0, 0, 0}, "gambling", 20, "gambling", 50},  // gambler
    {1, 12, {kBelowMost, 0, 0, 0, 0, 0, 0}, "strength", 1},  // gainStrength
    {1, 12, {0, kBelowMost, 0, 0, 0, 0, 0}, "perception", 1},  // gainPerception
    {1, 12, {0, 0, kBelowMost, 0, 0, 0, 0}, "endurance", 1},  // gainEndurance
    {1, 12, {0, 0, 0, kBelowMost, 0, 0, 0}, "charisma", 1},  // gainCharisma
    {1, 12, {0, 0, 0, 0, kBelowMost, 0, 0}, "intelligence", 1},  // gainIntelligence
    {1, 12, {0, 0, 0, 0, 0, kBelowMost, 0}, "agility", 1},  // gainAgility
    {1, 12, {0, 0, 0, 0, 0, 0, kBelowMost}, "luck", 1},  // gainLuck
    {1, 6, {0, 0, 0, 0, 0, 0, 0}, "steal", 20, "steal", 50, 0, "", 0, "Deathclaw"},  // harmless
    {1, 3, {0, 0, 0, 0, 0, 0, 0}},  // hereandNow
    {1, 12, {0, 0, 0, 0, 0, 0, 0}, "", 0, "unarmed", 75},  // hthEvade
    {1, 9, {0, 0, 0, 0, 0, 5, 5}},  // lightStep
    {1, 12, {0, 0, 0, 0, 0, 0, 0}, "doctor", 10, "doctor", 60},  // livingAnatomy
    {1, 6, {0, 0, 0, 0, 0, 0, 0}, "", 0, "barter", 50},  // negotiator
    {1, 6, {0, 0, 0, 0, 0, 0, 0}, "maxCarryWeight", 50},  // packRat
    {1, 9, {0, 0, 0, 0, 0, 0, 0}, "", 0, "bigGuns", 75},  // pyromaniac
    {1, 6, {0, 0, 0, 0, 0, 5, 0}},  // quickRecovery
    {1, 6, {0, 0, 0, 0, 0, 0, 0},  // salesman
      "barter", 20, "barter", 50, 0, "", 0, "Deathclaw Dog"},
    {1, 3, {6, 0, 0, 0, 0, 0, 0}},  // stonewall
    {1, 3, {0, 0, 0, 0, 0, 0, 0}},  // thief
    {1, 12, {-7, 0, 0, 0, 0, 5, 0}, "", 0, "", 0, 0, "", 0, "Deathclaw Dog"},  // weaponHandling
    {1, 6, {6, 0, 6, 0, 0, 6, 0}, "pilot", 10, "", 60, 0, "", 0, "Deathclaw Dog"},  // stuntMan
    {1, 9, {0, 0, 0, 0, 6, 0, 0}, "", 0, "traps", 60, 0, "", 0, "Deathclaw Dog"},  // crazyBomber
    {1, 12, {0, 0, 0, 0, 6, 0, 0}, "", 0, "pilot", 60, 0, "", 0, "Deathclaw Dog"},  // roadWarrior
    {1, 3, {0, 0, 0, 0, 0, 6, 0}, "", 0, "smallGuns", 40},  // gunner
    {1, 3, {0, 6, 0, 0, 0, 6, 0}, "", 0, "pilot", 60, 0, "", 0, "Deathclaw Dog"},  // leadFoot
    {1, 8, {0, 0, 0, 0, 0, 6, 0}},  // tunnelRat
    {1, 4, {0, 0, 5, 0, 0, 0, 0}, "", 0, "bigGuns", 60},  // bracing
    {1, 4, {0, 0, 0, 0, 0, 6, 0}},  // flexible
    {-1, 16, {0, 0, 0, 0, 0, 0, 6}},  // bendTheRules
    {-1, 20, {0, 0, 0, 0, 0, 0, 6}},  // breakTheRules
    {1, 4, {0, 0, 0, -5, 0, 0, 0}, "", 0, "outdoorsman", 40},  // loner
    {1, 3, {0, 0, 0, 4, 0, 0, 0}},  // teamPlayer
    {1, 4, {0, 0, 0, 6, 0, 0, 0}, "", 0, "", 0, 0, "", 0, "Deathclaw Dog"},  // leader
    {1, 4, {0, 0, 0, 0, 0, 6, 0}},  // hitTheDeck
    {1, 7, {7, 0, 0, 0, 0, 0, 0}},  // boneHead
    {1, 2, {0, 0, 0, 5, 6, 0, 0}, "", 0, "", 40},  // brownNoser
    {1, 2, {0, 0, 6, 0, 0, 0, 0}, "", 0, "firstAid", 40},  // dieHard
    {1, 3, {0, 0, 0, 0, 0, 0, 0},  // drunkenMaster
      "", 0, "unarmed", 60, 0, "", 0, "RobotHumanoid"},
    {2, 3, {0, 0, 0, 0, 0, 6, 0}, "", 0, "firstAid", 75, 2, "doctor", 50},  // stat
    {1, 3, {0, 0, 6, 0, 0, 0, 0}, "", 0, "", 0, 0, "", 0, "", "Ghoul"},  // radChild
    {1, 6, {-7, 0, 0, 0, 0, 0, 0}, "healRate", 2, "", 0, 0, "", 0, "", "Ghoul"},  // cancerousGrowth
    {1, 12, {0, 0, 0, 0, 0, 0, 0},  // bonsai
      "", 0, "outdoorsman", 50, 2, "science", 40, "", "Ghoul"},
    {1, 4, {6, 0, 0, 0, 0, 0, 0}, "", 0, "", 0, 0, "", 0, "", "Mutant"},  // steadyArm
    {1, 8, {0, 0, 5, 0, 0, 0, 0}, "", 0, "", 0, 0, "", 0, "", "Mutant"},  // psychotic
    {1, 12, {0, 0, -8, 0, 0, 0, 0}, "", 0, "", 0, 0, "", 0, "", "Mutant"},  // toughHide
    {1, 4, {0, 0, 0, 0, 0, 0, 0}, "perception", 2, "", 0, 0, "", 0, "", "Deathclaw"},  // deathSense
    {1, 8, {7, 0, 5, 0, 0, 0, 0}, "", 0, "", 0, 0, "", 0, "", "Deathclaw"},  // brutishHulk
    {1, 12, {6, 0, 0, 0, 0, 0, 0}, "", 0, "unarmed", 60, 0, "", 0, "", "Deathclaw"},  // talonOfFear
    {1, 10, {0, 0, 6, 0, 0, 0, 0}, "", 0, "", 0, 0, "", 0, "", "Deathclaw"},  // hideOfScars
    {1, 6, {0, 0, 0, 6, 0, 0, 0}, "", 0, "", 60, 0, "", 0, "Deathclaw Dog"},  // wayOfTheFruit
    {-1, 1, {0, 0, 0, 0, 0, 0, 0}},  // twitchGamer
    {1, 8, {0, 0, 0, 3, 0, 0, 0}},  // bluffMaster
    {1, 14, {0, 0, 0, 8, 0, 0, 0}},  // divineFavour
};
constexpr int kPerkRuleCount = static_cast<int>(sizeof(kPerkRules) / sizeof(kPerkRules[0]));

// The optional traits that aren't a race's own.
constexpr int kCommonTraits = 16;

const struct { int trait; const char* name; } kRaceTraits[] = {
    {kOtHuman, "Human"},         {kOtGhoul, "Ghoul"}, {kOtMutant, "Mutant"},
    {kOtDeathclaw, "Deathclaw"}, {kOtDog, "Dog"},     {kOtRobotHumanoid, "RobotHumanoid"}};

const char* RaceOf(const Attributes& a) {
    for (const auto& r : kRaceTraits) {
        if (a.otrait[r.trait]) return r.name;
    }
    return "Human";
}

// `Attributes::ApplyAttributeChangeByName`: the number a perk's row names.
int32_t* NumberNamed(Attributes* a, const char* name) {
    const struct { const char* name; int32_t* number; } kNumbers[] = {
        {"strength", &a->strength},
        {"perception", &a->perception},
        {"endurance", &a->endurance},
        {"charisma", &a->charisma},
        {"intelligence", &a->intelligence},
        {"agility", &a->agility},
        {"luck", &a->luck},
        {"meleeDamage", &a->meleeDamage},
        {"healRate", &a->healRate},
        {"criticalChance", &a->criticalChance},
        {"radiationResist", &a->radResist},
        {"poisonResist", &a->poisonResist},
        {"normalResist", &a->resist[kDmgNormal]},
        {"armorClass", &a->armorClass},
        {"maxCarryWeight", &a->maxCarryWeight},
        {"maxActionPoints", &a->maxActionPointsBonus},
        {"skillPerLevel", &a->skillPerLevel},
    };
    for (const auto& n : kNumbers) {
        if (std::strcmp(n.name, name) == 0) return n.number;
    }
    const int skill = SkillIndexFromName(name);
    return skill >= 0 ? &a->skills[skill] : nullptr;
}

}  // namespace

bool CanTakePerk(const Attributes& a, int perk, const int32_t most[kStatCount]) {
    if (perk < 0 || perk >= kPerkRuleCount) return false;
    const PerkRule& r = kPerkRules[perk];
    if (r.ranks < 0 || (r.ranks > 0 && a.perks[perk] >= r.ranks)) return false;
    if (LevelForExperience(a.experience) < r.level) return false;
    for (int i = 0; i < kStatCount; ++i) {
        const int32_t has = *a.Stat(i), need = r.special[i];
        if (need >= 0 ? has < need : has >= (need == kBelowMost ? most[i] : -need)) return false;
    }
    const char* race = RaceOf(a);
    if (std::strstr(r.notFor, race) != nullptr) return false;
    if (r.onlyFor[0] != '\0' && std::strstr(r.onlyFor, race) == nullptr) return false;
    auto reaches = [&a](const char* skill, int32_t least) {
        const int i = SkillIndexFromName(skill);
        return i < 0 || a.skills[i] >= least;
    };
    const bool first = reaches(r.skill, r.least), other = reaches(r.otherSkill, r.otherLeast);
    return r.join == kEither ? first || other : r.join == kBoth ? first && other : first;
}

// `InitTraitPerkChemFlagTables@00607cf0`: anyone can have the first sixteen,
// except that each race but the human trades a few for traits of its own.
bool CanTakeTrait(const Attributes& a, int trait) {
    if (trait < 0 || trait >= kOtHuman || a.otrait[trait]) return false;
    auto in = [trait](std::initializer_list<int> list) {
        return std::find(list.begin(), list.end(), trait) != list.end();
    };
    if (a.otrait[kOtGhoul]) {
        if (in({kOtGlowingOne, kOtTechWizard, kOtFearTheReaper})) return true;
        if (in({kOtFastMetabolism, kOtBruiser, kOtHeavyHanded})) return false;
    } else if (a.otrait[kOtMutant]) {
        if (in({kOtVatSkin, kOtHamFisted})) return true;
        if (in({kOtSmallFrame, kOtFinesse})) return false;
    } else if (a.otrait[kOtDeathclaw]) {
        if (in({kOtDomesticated, kOtRabid})) return true;
        if (in({kOtFastShot, kOtGoodNatured})) return false;
    } else if (a.otrait[kOtRobotHumanoid]) {
        if (in({kOtTightNuts, kOtTargetingComputer, kOtBetaSoftware, kOtEmpShielding})) {
            return true;
        }
        if (in({kOtFastMetabolism, kOtGoodNatured, kOtChemReliant, kOtChemResistant,
                kOtNightPerson, kOtSkilled, kOtGifted})) {
            return false;
        }
    } else if (a.otrait[kOtDog]) {
        if (in({kOtOneHander, kOtFastShot, kOtGoodNatured, kOtSkilled, kOtGifted})) return false;
    }
    return trait < kCommonTraits;
}

SheetEdit::SheetEdit(const Attributes& base, const Attributes& live)
    : m_opened(base), m_base(base), m_worn(live) {
    Attributes summed = base;
    summed.Derive();
    AddSheet(&m_worn, summed, -1);
    Sum();
}

void SheetEdit::Sum() {
    m_bare = m_base;
    m_bare.Derive();
    m_shown = m_bare;
    AddSheet(&m_shown, m_worn, 1);
}

// The rules are `ApplyAttributeFieldChange@0060a490`'s (up) and
// `TryApplyPerkOrTraitChange@0060a870`'s (down), which read the summed sheet
// and write the stored one, and the limits `CheckWeaponSkillThresholdEffect
// @004639e0` adds for the screen: the stored value stays between what it was
// when the screen opened and 300.
bool SheetEdit::RaiseSkill(int skill) {
    if (skill < 0 || skill >= kSkillCount) return false;
    const int32_t step = m_shown.tagged[skill] ? 2 : 1;
    const int32_t cost = SkillStepCost(m_shown.skills[skill]);
    if (m_shown.skills[skill] + step > kMaxSkill || m_base.skills[skill] + step > kMaxSkill ||
        m_base.skillPoints < cost) {
        return false;
    }
    m_base.skills[skill] += step;
    m_base.skillPoints -= cost;
    m_changed = true;
    Sum();
    return true;
}

bool SheetEdit::LowerSkill(int skill) {
    if (skill < 0 || skill >= kSkillCount) return false;
    const int32_t step = m_shown.tagged[skill] ? 2 : 1;
    const int32_t next = m_base.skills[skill] - step;
    if (next < 0 || next < m_opened.skills[skill]) return false;
    m_base.skills[skill] = next;
    m_base.skillPoints += SkillStepCost(m_shown.skills[skill] - step);
    m_changed = true;
    Sum();
    return true;
}

void SheetEdit::TakePerk(int perk, int choice, int lost) {
    if (perk < 0 || perk >= kPerkRuleCount) return;
    Attributes& b = m_base;
    ++b.perks[perk];
    --b.perksToTake;
    if (int32_t* n = NumberNamed(&b, kPerkRules[perk].raises)) *n += kPerkRules[perk].by;

    auto raise = [](std::initializer_list<int32_t*> numbers, int32_t by) {
        for (int32_t* n : numbers) *n += by;
    };
    switch (perk) {
        case kPerkMrFixit: raise({&b.skills[kSkillRepair], &b.skills[kSkillScience]}, 10); break;
        case kPerkMedic: raise({&b.skills[kSkillFirstAid], &b.skills[kSkillDoctor]}, 10); break;
        case kPerkThief:
            raise({&b.skills[kSkillSneak], &b.skills[kSkillLockpick], &b.skills[kSkillSteal],
                   &b.skills[kSkillTraps]}, 10);
            break;
        case kPerkMasterThief:
            raise({&b.skills[kSkillLockpick], &b.skills[kSkillSteal]}, 15);
            break;
        case kPerkNegotiator: b.skills[kSkillBarter] += 20; break;
        case kPerkToughHide:
            for (int32_t& r : b.resist) r += 10;
            raise({&b.poisonResist, &b.radResist}, 10);
            b.armorClass += 15;
            break;
        case kPerkHideOfScars:
            for (int32_t& r : b.resist) r += 15;
            b.resist[kDmgFire] -= 15;    // every damage but fire
            raise({&b.poisonResist, &b.radResist}, 15);
            break;
        case kPerkDivineFavour: {    // the highest stat, or the first of them
            int best = 0;
            for (int i = 1; i < kStatCount; ++i) {
                if (*b.Stat(best) < *b.Stat(i)) best = i;
            }
            ++*b.Stat(best);
            break;
        }
        case kPerkTag:
            if (choice >= 0 && choice < kSkillCount) b.tagged[choice] = true;
            break;
        case kPerkMutate:
            if (choice >= 0 && choice < kOTraitCount) b.otrait[choice] = true;
            if (lost >= 0 && lost < kOTraitCount) b.otrait[lost] = false;
            break;
        case kPerkHereandNow: {    // experience enough for the next level
            const int32_t next = ExperienceForLevel(LevelForExperience(m_shown.experience) + 1);
            int32_t hitPoints = 0;
            GrantExperience(&b, m_shown, next - m_shown.experience, false, &hitPoints);
            break;
        }
        default: break;
    }
    std::copy(std::begin(b.skills), std::end(b.skills), std::begin(m_opened.skills));
    m_changed = true;
    Sum();
}

}  // namespace game
