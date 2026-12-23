// char_screen.h -- the character screen, `WCharacter@00458b40`: a squad
// member's whole sheet, and the skill points they have to spend.

#ifndef GAME_CHAR_SCREEN_H
#define GAME_CHAR_SCREEN_H

#include <cstdint>
#include <string>
#include <vector>

#include "sheet.h"

namespace game {

class Font;
class Scene;
class Ui;
struct Canvas;
struct LiveEntity;

class CharScreen {
public:
    explicit CharScreen(Ui* ui) : m_ui(ui) {}

    static constexpr int32_t kWidth = 800, kHeight = 472;

    // The campaign's year, which a member's age counts from.
    void SetYear(int32_t year) { m_year = year; }

    // Shows the selected member.  When the window already shows another one,
    // that one keeps what the player changed.
    void Follow(Scene* scene);
    // Copies the edited sheet to the member (Done).
    void Accept(Scene* scene);
    // Forgets it: Cancel, and every other way out of the window.
    void Close() { m_member = -1; }

    // The window's top left corner is at (x, y).
    void Draw(Scene* scene, Canvas* c, int32_t x, int32_t y);

    // A button acts when it's let go, and only while the pointer is still on
    // it.  `MouseUp` returns true when the window should close.
    void MouseMove(int32_t x, int32_t y);
    void MouseDown(int32_t x, int32_t y);
    bool MouseUp(Scene* scene, int32_t x, int32_t y, bool shift, bool ctrl);

private:
    enum SpotId : int32_t {
        kNone = -1,
        kDone, kCancel, kPlus, kMinus, kListUp, kListDown, kTextUp, kTextDown,
        kKey,             // a text that shows its description
        kTab0 = 10,       // and the two after it
        kSquad0 = 20,     // and the five after it
        kMember0 = 30,    // and the three after it: the member's own description
        kPickDone = 40, kPickCancel, kPickUp, kPickDown,
        kRow0 = 100,      // a row of the tab's list
        kChoice0 = 1000,  // a row of the picking window
    };
    // What the window over the sheet asks for: a perk, then for Tag! a skill and
    // for Mutate a trait and the one it replaces.
    enum class Pick { None, Perk, Tag, Trait, Lose };
    struct Spot {
        int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        int32_t id = kNone;
        std::string key;
    };
    // A line of the list under the tabs.
    struct Row {
        std::string text, key;
        bool heading = false;
    };

    void DrawSquad(Scene* scene, Canvas* c);
    void DrawTopBar(Canvas* c, const LiveEntity& e);
    void DrawAttributes(Canvas* c);
    void DrawStatus(Scene* scene, Canvas* c, const LiveEntity& e);
    void DrawSkills(Canvas* c);
    void DrawTabs(Canvas* c, const LiveEntity& e);
    // `WPipDesc` at (x, y), about `key` or, when that's empty, the member.
    void DrawDescription(Canvas* c, const LiveEntity& e, int32_t x, int32_t y,
                         const std::string& key);
    void DrawPick(Canvas* c, const LiveEntity& e);
    void DrawButtons(Canvas* c);
    void SmallButton(Canvas* c, int32_t x, int32_t y, int32_t id, const char* key);

    // Asks for a perk when the member has one to take and can take any.
    void OfferPerk();
    void StartPick(Pick what);
    void PickDone();
    static const char* ChoiceName(Pick what, int32_t choice);

    std::vector<Row> TabRows(const LiveEntity& e) const;

    // A `WBOSSelectText@0065e070`: a text that shows the description of `key`
    // when clicked, and is drawn in the selected colour while it's the one shown.
    void Label(Canvas* c, const Font& f, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
               const std::string& text, uint32_t rgb, int align, const std::string& key);
    // The same with a number `tab` pixels in, in a colour of its own.
    void Line(Canvas* c, int32_t x0, int32_t y0, int32_t x1, const std::string& text, int32_t tab,
              const std::string& number, uint32_t rgb, const std::string& key);
    // Two digits of `gui/font/spin_large`, as `WBOSSpinner::DrawSpinnerDigits
    // @0065ded0` sets them.
    void Digits(Canvas* c, int32_t x, int32_t y, int32_t value, uint32_t rgb);
    // `up` or `dn` art, by whether the button is held down.
    void Button(Canvas* c, int32_t x, int32_t y, const std::string& art, int32_t id);
    bool Pressed(int32_t id) const;

    void AddSpot(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t id,
                 const std::string& key = std::string());
    const Spot* SpotAt(int32_t x, int32_t y) const;
    void Show(const std::string& key);
    void StepSkill(bool up, bool shift, bool ctrl);
    void Sound(Scene* scene, const char* wav) const;

    Ui* m_ui;
    int32_t m_year = 2197;

    int32_t m_member = -1;    // the entity shown, or -1 when closed
    bool m_readOnly = false;
    SheetEdit m_edit;
    int32_t m_skill = 0;      // the row the slider is on
    Pick m_pick = Pick::None;
    std::vector<int32_t> m_choices;    // in the order of their names
    int32_t m_choice = -1, m_choiceTop = 0;    // the row picked and the first shown
    int32_t m_perk = -1, m_gained = -1;        // what's been picked so far
    int32_t m_most[7] = {0};                   // what the member's race can reach
    std::string m_key;        // whose description shows; empty for the member's own
    int32_t m_tab = 0;
    int32_t m_row = -1, m_rowTop = 0;    // the list's selected and first rows
    int32_t m_textTop = 0;    // the description's first line

    int32_t m_x = 0, m_y = 0;
    int32_t m_down = kNone, m_over = kNone;    // the spots pressed and pointed at
    std::vector<Spot> m_spots;    // from the last draw
};

}  // namespace game

#endif  // GAME_CHAR_SCREEN_H
