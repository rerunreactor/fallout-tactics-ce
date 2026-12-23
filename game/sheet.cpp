// sheet.cpp -- changing a character's sheet.  See sheet.h.

#include "sheet.h"

namespace game {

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

}  // namespace game
