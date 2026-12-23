// sheet.h -- changing a character's sheet: what the character screen
// (`WCharacter@00458b40`) lets the player do to it, without the drawing.

#ifndef GAME_SHEET_H
#define GAME_SHEET_H

#include "combat.h"

namespace game {

// The most a skill can reach (`ApplyAttributeFieldChange@0060a490`).
constexpr int32_t kMaxSkill = 300;

// The working copy of a member's sheet while the screen is open.  Nothing here
// touches the member: Done copies `Base()` back, Cancel forgets it.
//
// A sheet is kept as the `.ent` stores it, before `Attributes::Derive`, and the
// screen shows two sums of it: with what the member wears, which is what the
// prices and limits go by, and without, to tell which numbers equipment moves.
class SheetEdit {
public:
    SheetEdit() = default;
    // `base` is the member's stored sheet; `live` is the one in play, summed and
    // with the armour's effect on it.
    SheetEdit(const Attributes& base, const Attributes& live);

    const Attributes& Base() const { return m_base; }
    const Attributes& Opened() const { return m_opened; }
    const Attributes& Bare() const { return m_bare; }
    const Attributes& Shown() const { return m_shown; }
    bool Changed() const { return m_changed; }

    // One step of a skill: a point, or two when it's tagged.  Raising costs
    // `SkillStepCost` of the value before the step; lowering gives back that of
    // the value after it, and stops where the skill was when the screen opened.
    // Each returns false, changing nothing, when the step isn't allowed.
    bool RaiseSkill(int skill);
    bool LowerSkill(int skill);

private:
    void Sum();

    Attributes m_opened, m_base;
    Attributes m_worn;      // what equipment adds: `live` less the summed `base`
    Attributes m_bare, m_shown;
    bool m_changed = false;
};

}  // namespace game

#endif  // GAME_SHEET_H
