#include "ui/ui.hpp"

#include <cmath>
#include <cstdio>
#include <iostream>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace ls::ui
{

namespace
{
    constexpr Uint32 REPEAT_DELAY = 380, REPEAT_EVERY = 90;

    bool isDirection(Button b) { return b == Button::Up || b == Button::Down || b == Button::Left || b == Button::Right; }

    int keyButton(SDL_Keycode key)
    {
        switch (key)
        {
            case SDLK_UP: return int(Button::Up);
            case SDLK_DOWN: return int(Button::Down);
            case SDLK_LEFT: return int(Button::Left);
            case SDLK_RIGHT: return int(Button::Right);
            case SDLK_RETURN:
            case SDLK_KP_ENTER: return int(Button::A);
            case SDLK_ESCAPE:
            case SDLK_BACKSPACE: return int(Button::B);
            case SDLK_x: return int(Button::X);
            case SDLK_y: return int(Button::Y);
            case SDLK_q:
            case SDLK_PAGEUP: return int(Button::L);
            case SDLK_e:
            case SDLK_PAGEDOWN: return int(Button::R);
            case SDLK_p:
            case SDLK_PLUS:
            case SDLK_EQUALS: return int(Button::Plus);
            case SDLK_MINUS: return int(Button::Minus);
            default: return -1;
        }
    }

    // switch-sdl2's joystick: A B X Y LSTICK RSTICK L R ZL ZR PLUS MINUS DLEFT DUP DRIGHT DDOWN, then the left stick's
    // directions as buttons.
    int joyButton(int index)
    {
        switch (index)
        {
            case 0: return int(Button::A);
            case 1: return int(Button::B);
            case 2: return int(Button::X);
            case 3: return int(Button::Y);
            case 6:
            case 8: return int(Button::L);
            case 7:
            case 9: return int(Button::R);
            case 10: return int(Button::Plus);
            case 11: return int(Button::Minus);
            case 12:
            case 16: return int(Button::Left);
            case 13:
            case 17: return int(Button::Up);
            case 14:
            case 18: return int(Button::Right);
            case 15:
            case 19: return int(Button::Down);
            default: return -1;
        }
    }
} // namespace

bool Ui::init(std::string& error)
{
    if (!gfx.init(error))
        return false;
    if (SDL_NumJoysticks() > 0)
        joystick_ = SDL_JoystickOpen(0);
    return true;
}

void Ui::shutdown()
{
    if (joystick_)
        SDL_JoystickClose(joystick_);
    gfx.shutdown();
}

void Ui::press(Button button, std::vector<Button>& pressed)
{
    pressed.push_back(button);
    if (isDirection(button))
    {
        held_      = int(button);
        heldSince_ = lastRepeat_ = SDL_GetTicks();
    }
}

bool Ui::poll(std::vector<Button>& pressed)
{
    SDL_Event event;
    while (SDL_PollEvent(&event))
    {
        int button = -1;
        switch (event.type)
        {
            case SDL_QUIT: return false;
            case SDL_JOYDEVICEADDED:
                if (!joystick_)
                    joystick_ = SDL_JoystickOpen(event.jdevice.which);
                break;
            case SDL_KEYDOWN:
                if (!event.key.repeat && (button = keyButton(event.key.keysym.sym)) >= 0)
                    press(Button(button), pressed);
                break;
            case SDL_KEYUP:
                if (keyButton(event.key.keysym.sym) == held_)
                    held_ = -1;
                break;
            case SDL_JOYBUTTONDOWN:
                if ((button = joyButton(event.jbutton.button)) >= 0)
                    press(Button(button), pressed);
                break;
            case SDL_JOYBUTTONUP:
                if (joyButton(event.jbutton.button) == held_)
                    held_ = -1;
                break;
            case SDL_FINGERDOWN:
            case SDL_MOUSEBUTTONDOWN:
            {
                if (event.type == SDL_MOUSEBUTTONDOWN && event.button.which == SDL_TOUCH_MOUSEID)
                    break;
                const bool finger = event.type == SDL_FINGERDOWN;
                fingerDown_       = true;
                dragging_         = false;
                startX_ = fingerX_ = finger ? event.tfinger.x * Gfx::WIDTH : float(event.button.x);
                startY_ = fingerY_ = finger ? event.tfinger.y * Gfx::HEIGHT : float(event.button.y);
                break;
            }
            case SDL_FINGERMOTION:
            case SDL_MOUSEMOTION:
            {
                if (!fingerDown_ || (event.type == SDL_MOUSEMOTION && event.motion.which == SDL_TOUCH_MOUSEID))
                    break;
                const bool finger = event.type == SDL_FINGERMOTION;
                const float x     = finger ? event.tfinger.x * Gfx::WIDTH : float(event.motion.x);
                const float y     = finger ? event.tfinger.y * Gfx::HEIGHT : float(event.motion.y);
                if (std::hypot(x - startX_, y - startY_) > 12)
                    dragging_ = true;
                if (dragging_)
                    dragDelta_ += y - fingerY_;
                fingerX_ = x;
                fingerY_ = y;
                break;
            }
            case SDL_FINGERUP:
            case SDL_MOUSEBUTTONUP:
                if (event.type == SDL_MOUSEBUTTONUP && event.button.which == SDL_TOUCH_MOUSEID)
                    break;
                if (fingerDown_ && !dragging_)
                    // The last frame's items, topmost (registered last) first.
                    for (auto it = items_.rbegin(); it != items_.rend(); ++it)
                        if (it->rect.contains(startX_, startY_))
                        {
                            focus_    = it->id;
                            activate_ = it->id;
                            break;
                        }
                fingerDown_ = false;
                dragging_   = false;
                break;
        }
    }
    const Uint32 now = SDL_GetTicks();
    if (held_ >= 0 && now - heldSince_ > REPEAT_DELAY && now - lastRepeat_ > REPEAT_EVERY)
    {
        lastRepeat_ = now;
        pressed.push_back(Button(held_));
    }
    return true;
}

void Ui::beginFrame()
{
    items_.clear();
    group_  = 0;
    region_ = 0;
}

bool Ui::item(const std::string& id, const Rect& r)
{
    items_.push_back({ id, r, group_, region_ });
    if (!activate_.empty() && activate_ == id)
    {
        activate_.clear();
        return true;
    }
    return false;
}

void Ui::endFrame(int group)
{
    if (focusedGroup() < 0 && !focusFirst(group) && !items_.empty())
        focus_ = items_[0].id;
    dragDelta_     = 0;
    scrollPending_ = false;
    activate_.clear();
}

int Ui::focusedGroup() const
{
    for (const Item& item : items_)
        if (item.id == focus_)
            return item.group;
    return -1;
}

bool Ui::focusFirst(int group)
{
    for (const Item& item : items_)
        if (item.group == group)
        {
            focus_         = item.id;
            scrollPending_ = true;
            return true;
        }
    return false;
}

bool Ui::move(Button direction, int group)
{
    const Item* current = nullptr;
    for (const Item& item : items_)
        if (item.id == focus_)
            current = &item;
    if (!current)
        return focusFirst(group >= 0 ? group : 0) || (!items_.empty() && (focus_ = items_[0].id, true));

    const bool vertical = direction == Button::Up || direction == Button::Down;
    const float sign    = direction == Button::Down || direction == Button::Right ? 1 : -1;
    const Rect& from    = current->rect;
    const float fromMid = vertical ? from.y + from.h / 2 : from.x + from.w / 2;
    const Item* best    = nullptr;
    float bestScore     = 0;
    for (const Item& item : items_)
    {
        if (&item == current || (group >= 0 && item.group != group))
            continue;
        const Rect& to     = item.rect;
        const float toMid  = vertical ? to.y + to.h / 2 : to.x + to.w / 2;
        const float ahead  = (toMid - fromMid) * sign;
        if (ahead <= 1)
            continue;
        // How far apart they are across the direction of travel (0 when they overlap).
        const float gap = vertical ? std::max(0.0f, std::max(to.x, from.x) - std::min(to.x + to.w, from.x + from.w))
                                   : std::max(0.0f, std::max(to.y, from.y) - std::min(to.y + to.h, from.y + from.h));
        const float score = ahead + gap * 3 + (gap > 0 ? 200 : 0);
        if (!best || score < bestScore)
        {
            best      = &item;
            bestScore = score;
        }
    }
    if (!best)
        return false;
    focus_         = best->id;
    scrollPending_ = true;
    return true;
}

void Ui::keepFocusVisible(int region, float& scroll, const Rect& viewport, float contentHeight)
{
    const float most = std::max(0.0f, contentHeight - viewport.h);
    scroll           = std::max(0.0f, std::min(scroll, most));
    if (!scrollPending_)
        return;
    for (const Item& item : items_)
    {
        if (item.id != focus_ || item.region != region)
            continue;
        const float pad = 24;
        if (item.rect.y < viewport.y + pad)
            scroll -= viewport.y + pad - item.rect.y;
        else if (item.rect.y + item.rect.h > viewport.y + viewport.h - pad)
            scroll += item.rect.y + item.rect.h - (viewport.y + viewport.h - pad);
        scroll         = std::max(0.0f, std::min(scroll, most));
        scrollPending_ = false;
    }
}

float Ui::drag(const Rect& viewport)
{
    if (!dragging_ || !viewport.contains(startX_, startY_))
        return 0;
    const float delta = dragDelta_;
    dragDelta_        = 0;
    return delta;
}

void Ui::focusRing(const Rect& r, float radius)
{
    const float pulse = 0.75f + 0.25f * std::sin(time() * 5);
    Color c           = palette::primary;
    c.a               = uint8_t(255 * pulse);
    gfx.strokeRound({ r.x - 4, r.y - 4, r.w + 8, r.h + 8 }, radius + 4, 3, c);
}

bool askText(const std::string& header, const std::string& initial, size_t maxLength, std::string& out, bool numbers)
{
#ifdef __SWITCH__
    SwkbdConfig keyboard;
    if (R_FAILED(swkbdCreate(&keyboard, 0)))
        return false;
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetHeaderText(&keyboard, header.c_str());
    swkbdConfigSetGuideText(&keyboard, header.c_str());
    swkbdConfigSetInitialText(&keyboard, initial.c_str());
    swkbdConfigSetStringLenMax(&keyboard, u32(maxLength));
    if (numbers)
        swkbdConfigSetType(&keyboard, SwkbdType_NumPad);
    std::string buffer(maxLength * 4 + 1, '\0');
    const Result rc = swkbdShow(&keyboard, &buffer[0], buffer.size());
    swkbdClose(&keyboard);
    if (R_FAILED(rc))
        return false;
    out = buffer.c_str();
    return true;
#else
    // Desktop builds are for trying the app out: the terminal stands in for the keyboard.
    (void)numbers;
    std::printf("%s [%s]: ", header.c_str(), initial.c_str());
    std::fflush(stdout);
    std::string line;
    if (!std::getline(std::cin, line))
        return false;
    out = line.substr(0, maxLength);
    return true;
#endif
}

} // namespace ls::ui
