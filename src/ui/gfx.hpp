#pragma once

#include <SDL.h>
#include <SDL_ttf.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ls::ui
{

struct Color
{
    uint8_t r, g, b, a = 255;
};

// LocalSend's dark Material 3 palette (teal seed).
namespace palette
{
    constexpr Color background { 0x14, 0x19, 0x19 };
    constexpr Color rail { 0x1A, 0x20, 0x20 };
    constexpr Color card { 0x22, 0x2A, 0x2A };
    constexpr Color cardHigh { 0x2C, 0x36, 0x36 };
    constexpr Color primary { 0x4F, 0xD8, 0xCD };
    constexpr Color onPrimary { 0x00, 0x37, 0x34 };
    constexpr Color primaryContainer { 0x00, 0x50, 0x4C };
    constexpr Color secondaryContainer { 0x32, 0x4B, 0x49 };
    constexpr Color text { 0xE0, 0xE3, 0xE2 };
    constexpr Color muted { 0xA8, 0xB4, 0xB2 };
    constexpr Color outline { 0x5A, 0x66, 0x64 };
    constexpr Color error { 0xFF, 0xB4, 0xAB };
    constexpr Color scrim { 0, 0, 0, 160 };
} // namespace palette

// Material Icons code points.
namespace icon
{
    constexpr uint16_t receive = 0xE1E2; // wifi_tethering
    constexpr uint16_t send = 0xE163;
    constexpr uint16_t settings = 0xE8B8;
    constexpr uint16_t file = 0xE24D;   // insert_drive_file
    constexpr uint16_t media = 0xE413;  // photo_library
    constexpr uint16_t text = 0xE262;   // text_fields
    constexpr uint16_t folder = 0xE2C7;
    constexpr uint16_t desktop = 0xE30A; // computer
    constexpr uint16_t mobile = 0xE32C;  // smartphone
    constexpr uint16_t web = 0xE894;     // language
    constexpr uint16_t headless = 0xE86F; // code
    constexpr uint16_t server = 0xE875;   // dns
    constexpr uint16_t refresh = 0xE5D5;
    constexpr uint16_t scan = 0xE8B6; // search
    constexpr uint16_t check = 0xE5CA;
    constexpr uint16_t checkCircle = 0xE86C;
    constexpr uint16_t close = 0xE5CD;
    constexpr uint16_t errorIcon = 0xE000;
    constexpr uint16_t up = 0xE5D8; // arrow_upward
    constexpr uint16_t checkBox = 0xE834;
    constexpr uint16_t checkBoxBlank = 0xE835;
    constexpr uint16_t sdCard = 0xE623;
    constexpr uint16_t lock = 0xE897;
    constexpr uint16_t lockOpen = 0xE898;
    constexpr uint16_t edit = 0xE3C9;
    constexpr uint16_t info = 0xE88E;
} // namespace icon

enum class Align
{
    Left,
    Center,
    Right
};

struct Rect
{
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

// Drawing: shapes, text (Inter, with the console's fonts for scripts it lacks), Material icons, the logo.
class Gfx
{
  public:
    static constexpr int WIDTH = 1280, HEIGHT = 720;

    bool init(std::string& error);
    void shutdown();

    void beginFrame();
    void endFrame();

    void fillRect(const Rect& r, Color c);
    void fillRound(const Rect& r, float radius, Color c);
    void strokeRound(const Rect& r, float radius, float width, Color c);
    void fillCircle(float cx, float cy, float radius, Color c);
    // Angles in degrees, clockwise from 12 o'clock.
    void arc(float cx, float cy, float radius, float width, float from, float to, Color c);
    // The app's logo (assets/logo.svg): a dot between two arrows going round it, turned `turn` degrees.
    void logo(float cx, float cy, float radius, float turn, Color c);

    float textWidth(const std::string& text, int size, bool bold = false);
    // `y` is the top of the line; text wider than `maxWidth` (when set) ends in "…".
    void text(const std::string& text, float x, float y, int size, Color c, Align align = Align::Left, bool bold = false,
        float maxWidth = 0);
    float lineHeight(int size) const { return float(size) * 1.3f; }
    std::vector<std::string> wrap(const std::string& text, int size, float width, size_t maxLines = 0);
    void icon(uint16_t codepoint, float cx, float cy, int size, Color c);

    void clip(const Rect& r);
    void unclip();

  private:
    struct Face
    {
        std::string data; // TTF bytes, kept alive for SDL_ttf
        const void* external = nullptr;
        size_t externalSize  = 0;
        std::map<int, TTF_Font*> sizes;
    };
    struct Cached
    {
        SDL_Texture* texture = nullptr;
        int w = 0, h = 0;
        uint64_t used = 0;
    };

    // A convex polygon with anti-aliased edges.
    void fillConvex(const std::vector<SDL_FPoint>& points, Color c);
    TTF_Font* font(size_t face, int size, bool bold);
    // Splits `text` into runs each drawn with one face: Inter, or a fallback that has the glyphs.
    std::vector<std::pair<size_t, std::string>> runs(const std::string& text, int size);
    Cached* render(size_t face, const std::string& text, int size, bool bold);
    bool addFace(const std::string& path);
    void addFace(const void* data, size_t size);

    SDL_Window* window_     = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    std::vector<std::unique_ptr<Face>> faces_; // [0] Inter, [1] icons, [2] Inter SemiBold, then fallbacks
    std::unordered_map<std::string, Cached> cache_;
    uint64_t frame_ = 0;
};

} // namespace ls::ui
