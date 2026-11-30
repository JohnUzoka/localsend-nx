#include "ui/gfx.hpp"

#include <cmath>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "core/util.hpp"

namespace ls::ui
{

namespace palette
{
    Color background, rail, card, cardHigh, primary, onPrimary, primaryContainer, secondaryContainer, text, muted, outline,
        error, scrim;

    void apply(bool dark)
    {
        if (dark)
        {
            background         = { 0x14, 0x19, 0x19 };
            rail               = { 0x1A, 0x20, 0x20 };
            card               = { 0x22, 0x2A, 0x2A };
            cardHigh           = { 0x2C, 0x36, 0x36 };
            primary            = { 0x4F, 0xD8, 0xCD };
            onPrimary          = { 0x00, 0x37, 0x34 };
            primaryContainer   = { 0x00, 0x50, 0x4C };
            secondaryContainer = { 0x32, 0x4B, 0x49 };
            text               = { 0xE0, 0xE3, 0xE2 };
            muted              = { 0xA8, 0xB4, 0xB2 };
            outline            = { 0x5A, 0x66, 0x64 };
            error              = { 0xFF, 0xB4, 0xAB };
            scrim              = { 0, 0, 0, 160 };
        }
        else
        {
            background         = { 0xF4, 0xFB, 0xF9 };
            rail               = { 0xE9, 0xF1, 0xEF };
            card               = { 0xE3, 0xEA, 0xE8 };
            cardHigh           = { 0xD3, 0xDD, 0xDA };
            primary            = { 0x00, 0x6A, 0x64 };
            onPrimary          = { 0xFF, 0xFF, 0xFF };
            primaryContainer   = { 0x9E, 0xF2, 0xEA };
            secondaryContainer = { 0xC6, 0xE6, 0xE1 };
            text               = { 0x16, 0x1D, 0x1C };
            muted              = { 0x3F, 0x49, 0x47 };
            outline            = { 0x8A, 0x94, 0x92 };
            error              = { 0xBA, 0x1A, 0x1A };
            scrim              = { 0, 0, 0, 110 };
        }
    }

    bool systemIsDark()
    {
#ifdef __SWITCH__
        ColorSetId theme = ColorSetId_Dark;
        if (R_SUCCEEDED(setsysInitialize()))
        {
            setsysGetColorSetId(&theme);
            setsysExit();
        }
        return theme == ColorSetId_Dark;
#else
        return true;
#endif
    }
} // namespace palette

std::string resourceDir()
{
#ifdef __SWITCH__
    return "romfs:/";
#else
    char* base             = SDL_GetBasePath();
    const std::string path = std::string(base ? base : "./") + "resources/";
    SDL_free(base);
    return path;
#endif
}

namespace
{
    constexpr float PI = 3.14159265358979f;

    // The next code point of UTF-8 `text` at `i`, advancing `i`.
    uint32_t nextCodepoint(const std::string& text, size_t& i)
    {
        const unsigned char c = text[i];
        int extra             = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        uint32_t cp           = extra == 3 ? c & 0x07 : extra == 2 ? c & 0x0F : extra == 1 ? c & 0x1F : c;
        i++;
        for (; extra > 0 && i < text.size(); extra--, i++)
            cp = (cp << 6) | (uint32_t(text[i]) & 0x3F);
        return cp;
    }

    SDL_Vertex vertex(float x, float y, Color c, float alpha = 1)
    {
        SDL_Vertex v;
        v.position  = { x, y };
        v.color     = { c.r, c.g, c.b, uint8_t(float(c.a) * alpha) };
        v.tex_coord = { 0, 0 };
        return v;
    }

    struct Edge
    {
        float x, y, nx, ny; // a point on the outline and its outward normal
    };

    std::vector<Edge> roundedOutline(const Rect& r, float radius)
    {
        radius = std::max(0.0f, std::min(radius, std::min(r.w, r.h) / 2));
        const int steps = std::max(3, std::min(16, int(radius / 2)));
        const float centers[4][3] = {
            { r.x + r.w - radius, r.y + r.h - radius, 0 },      // bottom right, 0..90
            { r.x + radius, r.y + r.h - radius, 90 },           // bottom left
            { r.x + radius, r.y + radius, 180 },                // top left
            { r.x + r.w - radius, r.y + radius, 270 },          // top right
        };
        std::vector<Edge> outline;
        for (const auto& corner : centers)
            for (int i = 0; i <= steps; i++)
            {
                const float angle = (corner[2] + 90.0f * float(i) / float(steps)) * PI / 180;
                const float nx = std::cos(angle), ny = std::sin(angle);
                outline.push_back({ corner[0] + nx * radius, corner[1] + ny * radius, nx, ny });
            }
        return outline;
    }
} // namespace

bool Gfx::addFace(const std::string& path)
{
    auto face = std::make_unique<Face>();
    if (!readFile(path, face->data))
        return false;
    faces_.push_back(std::move(face));
    return true;
}

void Gfx::addFace(const void* data, size_t size)
{
    auto face          = std::make_unique<Face>();
    face->external     = data;
    face->externalSize = size;
    faces_.push_back(std::move(face));
}

bool Gfx::init(std::string& error)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0 || TTF_Init() != 0)
    {
        error = SDL_GetError();
        return false;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
#ifdef __SWITCH__
    const Uint32 flags = 0;
#else
    const Uint32 flags = SDL_WINDOW_RESIZABLE;
#endif
    window_ = SDL_CreateWindow("LocalSend", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, WIDTH, HEIGHT, flags);
    if (window_)
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_)
    {
        error = SDL_GetError();
        return false;
    }
    SDL_RenderSetLogicalSize(renderer_, WIDTH, HEIGHT);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    const std::string resources = resourceDir();
    if (!addFace(resources + "font/Inter-Regular.ttf") || !addFace(resources + "material/MaterialIcons-Regular.ttf") ||
        !addFace(resources + "font/Inter-SemiBold.ttf"))
    {
        error = "fonts missing in " + resources;
        return false;
    }
#ifdef __SWITCH__
    // The console's own fonts, for names in scripts Inter lacks.
    for (PlSharedFontType type : { PlSharedFontType_Standard, PlSharedFontType_ChineseSimplified,
             PlSharedFontType_ExtChineseSimplified, PlSharedFontType_ChineseTraditional, PlSharedFontType_KO })
    {
        PlFontData data;
        if (R_SUCCEEDED(plGetSharedFontByType(&data, type)))
            addFace(data.address, data.size);
    }
#endif
    return true;
}

void Gfx::shutdown()
{
    for (auto& [key, cached] : cache_)
        SDL_DestroyTexture(cached.texture);
    cache_.clear();
    for (auto& face : faces_)
        for (auto& [size, font] : face->sizes)
            TTF_CloseFont(font);
    faces_.clear();
    if (renderer_)
        SDL_DestroyRenderer(renderer_);
    if (window_)
        SDL_DestroyWindow(window_);
    TTF_Quit();
    SDL_Quit();
}

void Gfx::beginFrame()
{
    frame_++;
    SDL_SetRenderDrawColor(renderer_, palette::background.r, palette::background.g, palette::background.b, 255);
    SDL_RenderClear(renderer_);
}

void Gfx::endFrame()
{
    SDL_RenderPresent(renderer_);
    // Text not drawn for a while goes; a long file list would otherwise keep every name it showed.
    if (frame_ % 600 == 0)
        for (auto it = cache_.begin(); it != cache_.end();)
        {
            if (frame_ - it->second.used > 300)
            {
                SDL_DestroyTexture(it->second.texture);
                it = cache_.erase(it);
            }
            else
                ++it;
        }
}

TTF_Font* Gfx::font(size_t index, int size, bool bold)
{
    // Bold Inter is its own face (2); other faces have no bold.
    Face& face = *faces_[bold && index == 0 ? 2 : index];
    auto found = face.sizes.find(size);
    if (found != face.sizes.end())
        return found->second;
    SDL_RWops* rw = face.external ? SDL_RWFromConstMem(face.external, int(face.externalSize))
                                  : SDL_RWFromConstMem(face.data.data(), int(face.data.size()));
    TTF_Font* font   = TTF_OpenFontRW(rw, 1, size);
    face.sizes[size] = font;
    return font;
}

std::vector<std::pair<size_t, std::string>> Gfx::runs(const std::string& text, int size)
{
    std::vector<std::pair<size_t, std::string>> result;
    size_t i = 0;
    while (i < text.size())
    {
        const size_t start = i;
        const uint32_t cp  = nextCodepoint(text, i);
        size_t face        = 0;
        if (cp > 0x7F && !TTF_GlyphIsProvided32(font(0, size, false), cp))
            for (size_t f = 3; f < faces_.size(); f++)
                if (TTF_Font* candidate = font(f, size, false); candidate && TTF_GlyphIsProvided32(candidate, cp))
                {
                    face = f;
                    break;
                }
        // Spaces stay with the run they are in.
        if (!result.empty() && (result.back().first == face || cp == ' '))
            result.back().second.append(text, start, i - start);
        else
            result.push_back({ face, text.substr(start, i - start) });
    }
    return result;
}

Gfx::Cached* Gfx::render(size_t face, const std::string& text, int size, bool bold)
{
    const std::string key = std::to_string(face) + "|" + std::to_string(size) + (bold ? "b|" : "|") + text;
    auto found            = cache_.find(key);
    if (found != cache_.end())
    {
        found->second.used = frame_;
        return &found->second;
    }
    TTF_Font* f = font(face, size, bold);
    if (!f)
        return nullptr;
    SDL_Surface* surface = TTF_RenderUTF8_Blended(f, text.c_str(), SDL_Color { 255, 255, 255, 255 });
    if (!surface)
        return nullptr;
    Cached cached;
    cached.texture = SDL_CreateTextureFromSurface(renderer_, surface);
    cached.w       = surface->w;
    cached.h       = surface->h;
    cached.used    = frame_;
    SDL_FreeSurface(surface);
    if (!cached.texture)
        return nullptr;
    SDL_SetTextureBlendMode(cached.texture, SDL_BLENDMODE_BLEND);
    return &(cache_[key] = cached);
}

float Gfx::textWidth(const std::string& text, int size, bool bold)
{
    float width = 0;
    for (const auto& [face, part] : runs(text, size))
    {
        int w = 0, h = 0;
        if (TTF_Font* f = font(face, size, bold && face == 0))
            TTF_SizeUTF8(f, part.c_str(), &w, &h);
        width += float(w);
    }
    return width;
}

void Gfx::text(const std::string& content, float x, float y, int size, Color c, Align align, bool bold, float maxWidth)
{
    if (content.empty())
        return;
    std::string shown = content;
    float width       = textWidth(shown, size, bold);
    if (maxWidth > 0 && width > maxWidth)
    {
        // Drop whole code points from the end until it fits with the ellipsis.
        while (!shown.empty() && width > maxWidth)
        {
            size_t cut = shown.size() - 1;
            while (cut > 0 && (static_cast<unsigned char>(shown[cut]) & 0xC0) == 0x80)
                cut--;
            shown.erase(cut);
            width = textWidth(shown + "…", size, bold);
        }
        shown += "…";
    }
    if (align == Align::Center)
        x -= width / 2;
    else if (align == Align::Right)
        x -= width;
    // Runs in other fonts share Inter's baseline.
    TTF_Font* inter      = font(0, size, bold);
    const float baseline = y + (lineHeight(size) - float(TTF_FontHeight(inter))) / 2 + float(TTF_FontAscent(inter));
    for (const auto& [face, part] : runs(shown, size))
    {
        Cached* cached = render(face, part, size, bold && face == 0);
        if (!cached)
            continue;
        const float top = baseline - float(TTF_FontAscent(font(face, size, bold && face == 0)));
        SDL_SetTextureColorMod(cached->texture, c.r, c.g, c.b);
        SDL_SetTextureAlphaMod(cached->texture, c.a);
        const SDL_FRect dst { x, top, float(cached->w), float(cached->h) };
        SDL_RenderCopyF(renderer_, cached->texture, nullptr, &dst);
        x += float(cached->w);
    }
}

std::vector<std::string> Gfx::wrap(const std::string& text, int size, float width, size_t maxLines)
{
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size())
    {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        const std::string paragraph = text.substr(start, end - start);
        std::string line;
        size_t i = 0;
        while (i < paragraph.size())
        {
            size_t next = paragraph.find(' ', i);
            if (next == std::string::npos)
                next = paragraph.size();
            const std::string word = paragraph.substr(i, next - i);
            const std::string candidate = line.empty() ? word : line + " " + word;
            if (textWidth(candidate, size) <= width || line.empty())
                line = candidate;
            else
            {
                lines.push_back(line);
                line = word;
            }
            i = next + 1;
        }
        lines.push_back(line);
        start = end + 1;
    }
    if (maxLines > 0 && lines.size() > maxLines)
    {
        lines.resize(maxLines);
        lines.back() += "…";
    }
    return lines;
}

void Gfx::icon(uint16_t codepoint, float cx, float cy, int size, Color c)
{
    const std::string key = "icon|" + std::to_string(codepoint) + "|" + std::to_string(size);
    auto found            = cache_.find(key);
    Cached* cached        = nullptr;
    if (found != cache_.end())
        cached = &found->second;
    else if (TTF_Font* f = font(1, size, false))
    {
        if (SDL_Surface* surface = TTF_RenderGlyph32_Blended(f, codepoint, SDL_Color { 255, 255, 255, 255 }))
        {
            Cached fresh;
            fresh.texture = SDL_CreateTextureFromSurface(renderer_, surface);
            fresh.w       = surface->w;
            fresh.h       = surface->h;
            SDL_FreeSurface(surface);
            if (fresh.texture)
            {
                SDL_SetTextureBlendMode(fresh.texture, SDL_BLENDMODE_BLEND);
                cached = &(cache_[key] = fresh);
            }
        }
    }
    if (!cached)
        return;
    cached->used = frame_;
    SDL_SetTextureColorMod(cached->texture, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(cached->texture, c.a);
    const SDL_FRect dst { cx - float(cached->w) / 2, cy - float(cached->h) / 2, float(cached->w), float(cached->h) };
    SDL_RenderCopyF(renderer_, cached->texture, nullptr, &dst);
}

void Gfx::fillRect(const Rect& r, Color c)
{
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    const SDL_FRect rect { r.x, r.y, r.w, r.h };
    SDL_RenderFillRectF(renderer_, &rect);
}

void Gfx::fillRound(const Rect& r, float radius, Color c)
{
    // A fan over the outline, then a half-pixel fade outwards so the curves look smooth.
    const auto outline = roundedOutline(r, radius);
    std::vector<SDL_Vertex> vertices;
    std::vector<int> indices;
    vertices.push_back(vertex(r.x + r.w / 2, r.y + r.h / 2, c));
    for (const Edge& e : outline)
    {
        vertices.push_back(vertex(e.x - e.nx * 0.5f, e.y - e.ny * 0.5f, c));
        vertices.push_back(vertex(e.x + e.nx * 0.5f, e.y + e.ny * 0.5f, c, 0));
    }
    const int n = int(outline.size());
    for (int i = 0; i < n; i++)
    {
        const int a = 1 + i * 2, b = 1 + ((i + 1) % n) * 2;
        indices.insert(indices.end(), { 0, a, b, a, a + 1, b, b, a + 1, b + 1 });
    }
    SDL_RenderGeometry(renderer_, nullptr, vertices.data(), int(vertices.size()), indices.data(), int(indices.size()));
}

void Gfx::strokeRound(const Rect& r, float radius, float width, Color c)
{
    // Between the outline and one `width` inside it, each edge faded over half a pixel.
    const auto outline = roundedOutline(r, radius);
    std::vector<SDL_Vertex> vertices;
    std::vector<int> indices;
    for (const Edge& e : outline)
    {
        vertices.push_back(vertex(e.x + e.nx * 0.5f, e.y + e.ny * 0.5f, c, 0));
        vertices.push_back(vertex(e.x - e.nx * 0.5f, e.y - e.ny * 0.5f, c));
        vertices.push_back(vertex(e.x - e.nx * (width - 0.5f), e.y - e.ny * (width - 0.5f), c));
        vertices.push_back(vertex(e.x - e.nx * (width + 0.5f), e.y - e.ny * (width + 0.5f), c, 0));
    }
    const int n = int(outline.size());
    for (int i = 0; i < n; i++)
    {
        const int a = i * 4, b = ((i + 1) % n) * 4;
        for (int k = 0; k < 3; k++)
            indices.insert(indices.end(), { a + k, a + k + 1, b + k, b + k, a + k + 1, b + k + 1 });
    }
    SDL_RenderGeometry(renderer_, nullptr, vertices.data(), int(vertices.size()), indices.data(), int(indices.size()));
}

void Gfx::fillCircle(float cx, float cy, float radius, Color c)
{
    fillRound({ cx - radius, cy - radius, radius * 2, radius * 2 }, radius, c);
}

void Gfx::arc(float cx, float cy, float radius, float width, float from, float to, Color c)
{
    const int steps = std::max(4, int((to - from) / 4));
    std::vector<SDL_Vertex> vertices;
    std::vector<int> indices;
    const float inner = radius - width / 2, outer = radius + width / 2;
    for (int i = 0; i <= steps; i++)
    {
        const float angle = (from + (to - from) * float(i) / float(steps) - 90) * PI / 180;
        const float dx = std::cos(angle), dy = std::sin(angle);
        for (const auto& [distance, alpha] : { std::pair { inner - 0.5f, 0.0f }, { inner + 0.5f, 1.0f },
                 { outer - 0.5f, 1.0f }, { outer + 0.5f, 0.0f } })
            vertices.push_back(vertex(cx + dx * distance, cy + dy * distance, c, alpha));
        if (i == steps)
            break;
        const int a = i * 4, b = (i + 1) * 4;
        for (int k = 0; k < 3; k++)
            indices.insert(indices.end(), { a + k, a + k + 1, b + k, b + k, a + k + 1, b + k + 1 });
    }
    SDL_RenderGeometry(renderer_, nullptr, vertices.data(), int(vertices.size()), indices.data(), int(indices.size()));
}

void Gfx::fillConvex(const std::vector<SDL_FPoint>& points, Color c)
{
    // Like fillRound: a fan, then a half-pixel fade outwards along each corner's outward direction.
    float mx = 0, my = 0;
    for (const SDL_FPoint& p : points)
    {
        mx += p.x / float(points.size());
        my += p.y / float(points.size());
    }
    std::vector<SDL_Vertex> vertices { vertex(mx, my, c) };
    std::vector<int> indices;
    const int n = int(points.size());
    for (int i = 0; i < n; i++)
    {
        float dx = points[i].x - mx, dy = points[i].y - my;
        const float length = std::max(0.001f, std::hypot(dx, dy));
        dx /= length;
        dy /= length;
        vertices.push_back(vertex(points[i].x - dx * 0.5f, points[i].y - dy * 0.5f, c));
        vertices.push_back(vertex(points[i].x + dx * 0.7f, points[i].y + dy * 0.7f, c, 0));
    }
    for (int i = 0; i < n; i++)
    {
        const int a = 1 + i * 2, b = 1 + ((i + 1) % n) * 2;
        indices.insert(indices.end(), { 0, a, b, a, a + 1, b, b, a + 1, b + 1 });
    }
    SDL_RenderGeometry(renderer_, nullptr, vertices.data(), int(vertices.size()), indices.data(), int(indices.size()));
}

void Gfx::logo(float cx, float cy, float radius, float turn, Color c)
{
    // The same shape as assets/logo.svg: a dot between two arrows going round it.
    const float ring = radius * 0.78f, width = radius * 0.18f;
    const auto at = [&](float degrees, float distance) {
        const float a = (degrees - 90) * PI / 180;
        return SDL_FPoint { cx + std::cos(a) * distance, cy + std::sin(a) * distance };
    };
    fillCircle(cx, cy, radius * 0.32f, c);
    for (float from : { 30.0f, 210.0f })
    {
        const float start = turn + from, end = start + 105;
        // The line runs a few degrees under the head, so no seam shows where they meet.
        arc(cx, cy, ring, width, start, end + 4, c);
        const SDL_FPoint cap = at(start, ring);
        fillCircle(cap.x, cap.y, width / 2, c);
        fillConvex({ at(end + 22, ring), at(end, ring + width * 1.35f), at(end, ring - width * 1.35f) }, c);
    }
}

void Gfx::clip(const Rect& r)
{
    const SDL_Rect rect { int(r.x), int(r.y), int(r.w), int(r.h) };
    SDL_RenderSetClipRect(renderer_, &rect);
}

void Gfx::unclip() { SDL_RenderSetClipRect(renderer_, nullptr); }

} // namespace ls::ui
