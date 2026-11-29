#pragma once

#include <SDL.h>

#include <memory>
#include <string>
#include <vector>

#include "ui/gfx.hpp"

namespace ls::ui
{

enum class Button
{
    Up,
    Down,
    Left,
    Right,
    A,
    B,
    X,
    Y,
    L,
    R,
    Plus,
    Minus,
};

// A footer hint: the button and what it does.
struct Hint
{
    Button button;
    std::string label;
};

class Ui;

// A screen. Pages are immediate mode: draw() paints everything and registers what can be focused, every frame.
class Page
{
  public:
    virtual ~Page() = default;
    virtual void draw(Ui& ui) = 0;
    // A button press, before the default handling (moving focus with the D-pad, A on the focused item).
    virtual bool handle(Ui& ui, Button button)
    {
        (void)ui;
        (void)button;
        return false;
    }
    virtual std::vector<Hint> hints() const { return {}; }
    // Drawn over the page below it (a dialog).
    virtual bool overlay() const { return false; }

    bool closed = false; // removed from the stack at the end of the frame
    std::string savedFocus;
};

// Input, focus and the frame's focusable items.
class Ui
{
  public:
    Gfx gfx;

    bool init(std::string& error);
    void shutdown();

    // Reads input; false when the app should quit. `pressed` gets this frame's button presses (with D-pad repeat).
    bool poll(std::vector<Button>& pressed);

    void beginFrame();
    // Registers a focusable item; true when it was activated (A while focused, or tapped).
    bool item(const std::string& id, const Rect& r);
    // After the page drew: when the focused item is gone, focus goes to the first of `group` (or the first item).
    void endFrame(int group);
    bool focused(const std::string& id) const { return focus_ == id; }
    const std::string& focus() const { return focus_; }
    void setFocus(const std::string& id) { focus_ = id; }
    // Items registered from now on belong to `group`; focus moves within a group unless told otherwise.
    void group(int group) { group_ = group; }
    int focusedGroup() const;
    // Moves focus towards `direction` among the last frame's items (only in `group` when >= 0).
    bool move(Button direction, int group);
    // Focuses the first item of `group` drawn last frame.
    bool focusFirst(int group);
    void activateFocused() { activate_ = focus_; }

    // Scrolling: items registered after scrollRegion(n) are inside region n (0 = none). After drawing it, the page
    // calls keepFocusVisible to scroll the focused item into view, and takes touch drags with drag().
    void scrollRegion(int region) { region_ = region; }
    void keepFocusVisible(int region, float& scroll, const Rect& viewport, float contentHeight);
    float drag(const Rect& viewport);

    // Draws the standard focus ring around `r`.
    void focusRing(const Rect& r, float radius);
    // Time in seconds, for animation.
    float time() const { return float(SDL_GetTicks()) / 1000.0f; }

  private:
    struct Item
    {
        std::string id;
        Rect rect;
        int group;
        int region;
    };
    void press(Button button, std::vector<Button>& pressed);

    std::vector<Item> items_, lastItems_;
    std::string focus_;
    std::string activate_;
    int group_  = 0;
    int region_ = 0;
    bool scrollPending_ = false;

    // D-pad and stick repeat
    int held_ = -1;
    Uint32 heldSince_ = 0, lastRepeat_ = 0;
    // Touch
    bool fingerDown_ = false, dragging_ = false;
    float fingerX_ = 0, fingerY_ = 0, startX_ = 0, startY_ = 0, dragDelta_ = 0;
    std::string tapped_;
    SDL_Joystick* joystick_ = nullptr;
};

// The system keyboard. False when the user cancelled.
bool askText(const std::string& header, const std::string& initial, size_t maxLength, std::string& out, bool numbers = false);

} // namespace ls::ui
