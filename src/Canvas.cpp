#include "Canvas.h"

#include <algorithm>
#include <cmath>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

extern const unsigned char kSans[], kMono[];
extern const struct Picture { const unsigned char* data; int size; } kIcons[];
extern const int kIconCount;

namespace kwomo {
namespace {

// Hands over every size, and the desktop takes the one it wants. MoAS drew the small ones separately.
void setIcon(SDL_Window* window) {
    SDL_Surface* all = nullptr;
    std::vector<stbi_uc*> pixels;
    for (int i = 0; i < kIconCount; ++i) {
        int w = 0, h = 0, n = 0;
        stbi_uc* p = stbi_load_from_memory(kIcons[i].data, kIcons[i].size, &w, &h, &n, 4);
        if (!p) continue;
        pixels.push_back(p);
        SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, p, w * 4);
        if (!all) { all = s; continue; }
        SDL_AddSurfaceAlternateImage(all, s);
        SDL_DestroySurface(s);
    }
    if (all) SDL_SetWindowIcon(window, all);
    SDL_DestroySurface(all);
    for (stbi_uc* p : pixels) stbi_image_free(p);
}

// Next character, moving `i` past it. Anything that isn't UTF-8 becomes a question mark.
int nextCode(const std::string& s, size_t& i) {
    const auto b = [&](size_t k) { return k < s.size() ? static_cast<unsigned char>(s[k]) : 0u; };
    const unsigned c = b(i++);
    if (c < 0x80) return static_cast<int>(c);
    const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (!more) return '?';
    int v = static_cast<int>(c & (0x3Fu >> more));
    for (int k = 0; k < more; ++k) {
        if ((b(i) & 0xC0) != 0x80) return '?';
        v = v << 6 | static_cast<int>(b(i++) & 0x3F);
    }
    // Marks the font lacks, drawn as the nearest one it has.
    if (v == 0x2010 || v == 0x2011) return '-';
    if (v == 0x2032) return '\'';
    if (v == 0x2033) return '"';
    return v;
}

} // namespace

Canvas::Canvas(const char* title, int w, int h) {
    float s = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (s <= 0) s = 1;
#ifdef __APPLE__
    s = 1;
#endif
    window_ = SDL_CreateWindow(title, static_cast<int>(static_cast<float>(w) * s), static_cast<int>(static_cast<float>(h) * s),
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!window_) return;
    setIcon(window_);
    prepare();
}

Canvas::Canvas(const Canvas& over, Box b) {
    window_ = SDL_CreatePopupWindow(over.window_, over.toWindow(b.x), over.toWindow(b.y), over.toWindow(b.w), over.toWindow(b.h),
                                    SDL_WINDOW_POPUP_MENU | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (window_) prepare();
}

void Canvas::prepare() {
    renderer_ = SDL_CreateRenderer(window_, nullptr);
    if (!renderer_) return;
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    const unsigned char* data[] = {kSans, kMono};
    for (int i = 0; i < 2; ++i) {
        fonts_[i] = std::make_unique<stbtt_fontinfo>();
        stbtt_InitFont(fonts_[i].get(), data[i], 0);
    }
}

Canvas::~Canvas() {
    for (auto& g : glyphs_) SDL_DestroyTexture(g.second.texture);
    SDL_DestroyRenderer(renderer_);
    SDL_DestroyWindow(window_);
}

float Canvas::fromWindow(float v) const { return v * SDL_GetWindowPixelDensity(window_) / scale_; }

int Canvas::toWindow(float points) const {
    const float density = SDL_GetWindowPixelDensity(window_), s = SDL_GetWindowDisplayScale(window_);
    return static_cast<int>(std::ceil(points * (s > 0 ? s : 1) / (density > 0 ? density : 1)));
}

void Canvas::begin(SDL_Color bg) {
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(renderer_, &w, &h);
    scale_ = SDL_GetWindowDisplayScale(window_);
    if (scale_ <= 0) scale_ = 1;
    width_ = static_cast<float>(w) / scale_;
    height_ = static_cast<float>(h) / scale_;
    if (glyphs_.size() > 3000) {                 // moved between screens a lot, or a very well-travelled playlist
        for (auto& g : glyphs_) SDL_DestroyTexture(g.second.texture);
        glyphs_.clear();
    }
    SDL_SetRenderDrawColor(renderer_, bg.r, bg.g, bg.b, 255);
    SDL_RenderClear(renderer_);
}

SDL_FRect Canvas::px(Box b) const {
    const float x = std::round(b.x * scale_), y = std::round(b.y * scale_);
    return {x, y, std::round((b.x + b.w) * scale_) - x, std::round((b.y + b.h) * scale_) - y};
}

void Canvas::fill(Box b, SDL_Color c) {
    const SDL_FRect r = px(b);
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(renderer_, &r);
}

void Canvas::frame(Box b, SDL_Color c, float t) {
    fill({b.x, b.y, b.w, t}, c);
    fill({b.x, b.y + b.h - t, b.w, t}, c);
    fill({b.x, b.y + t, t, b.h - 2 * t}, c);
    fill({b.x + b.w - t, b.y + t, t, b.h - 2 * t}, c);
}

void Canvas::clip(Box b) {
    const SDL_FRect f = px(b);
    const SDL_Rect r{static_cast<int>(f.x), static_cast<int>(f.y), static_cast<int>(f.w), static_cast<int>(f.h)};
    SDL_SetRenderClipRect(renderer_, &r);
}

static SDL_FColor soft(SDL_Color c, float a = 1) {
    return {static_cast<float>(c.r) / 255, static_cast<float>(c.g) / 255, static_cast<float>(c.b) / 255, a};
}

// Solid along the middle and fading out over the last pixel on each side.
void Canvas::line(float x1, float y1, float x2, float y2, float thick, SDL_Color c) {
    x1 *= scale_; y1 *= scale_; x2 *= scale_; y2 *= scale_;
    const float n = std::max(0.01f, std::hypot(x2 - x1, y2 - y1)), nx = -(y2 - y1) / n, ny = (x2 - x1) / n;
    const float half = std::max(0.5f, thick * scale_ / 2), in = half - 0.5f, out = half + 0.5f;
    SDL_Vertex v[8];
    const float at[4] = {-out, -in, in, out};
    for (int i = 0; i < 4; ++i) {
        const SDL_FColor k = soft(c, i == 0 || i == 3 ? 0.0f : 1.0f);
        v[i] = {{x1 + nx * at[i], y1 + ny * at[i]}, k, {0, 0}};
        v[i + 4] = {{x2 + nx * at[i], y2 + ny * at[i]}, k, {0, 0}};
    }
    static const int order[] = {0, 1, 4, 4, 1, 5, 1, 2, 5, 5, 2, 6, 2, 3, 6, 6, 3, 7};
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer_, nullptr, v, 8, order, 18);
}

void Canvas::dot(float x, float y, float r, SDL_Color c) {
    constexpr int n = 28;
    SDL_Vertex v[1 + 2 * n];
    int order[9 * n];
    x *= scale_; y *= scale_; r *= scale_;
    v[0] = {{x, y}, soft(c), {0, 0}};
    for (int i = 0; i < n; ++i) {
        const float a = static_cast<float>(i) * 6.2831853f / n, dx = std::cos(a), dy = std::sin(a);
        v[1 + i] = {{x + dx * (r - 0.5f), y + dy * (r - 0.5f)}, soft(c), {0, 0}};
        v[1 + n + i] = {{x + dx * (r + 0.5f), y + dy * (r + 0.5f)}, soft(c, 0), {0, 0}};
        const int j = (i + 1) % n, put[9] = {0, 1 + i, 1 + j, 1 + i, 1 + n + i, 1 + j, 1 + j, 1 + n + i, 1 + n + j};
        std::copy(put, put + 9, order + 9 * i);
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer_, nullptr, v, 1 + 2 * n, order, 9 * n);
}

void Canvas::ring(float x, float y, float inner, float outer, float from, float to, SDL_Color c) {
    if (outer - inner < 0.5f || to <= from) return;
    constexpr int n = 24;
    x *= scale_; y *= scale_; inner *= scale_; outer *= scale_;
    const float at[4] = {std::max(0.0f, inner - 0.5f), inner + 0.5f, outer - 0.5f, outer + 0.5f};
    SDL_Vertex v[4 * (n + 1)];
    int order[18 * n], k = 0;
    for (int i = 0; i <= n; ++i) {
        const float a = from + (to - from) * static_cast<float>(i) / n, s = std::sin(a), o = -std::cos(a);
        for (int j = 0; j < 4; ++j) v[4 * i + j] = {{x + s * at[j], y + o * at[j]}, soft(c, j == 0 || j == 3 ? 0.0f : 1.0f), {0, 0}};
        if (i < n) for (int j = 0; j < 3; ++j) for (const int p : {0, 1, 4, 4, 1, 5}) order[k++] = 4 * i + j + p;
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer_, nullptr, v, 4 * (n + 1), order, k);
    if (to - from > 6.28f) return;
    for (const float a : {from, to}) {           // and smooth ends
        const float s = std::sin(a), o = -std::cos(a);
        line((x + s * inner) / scale_, (y + o * inner) / scale_, (x + s * outer) / scale_, (y + o * outer) / scale_, 1 / scale_, c);
    }
}

void Canvas::glow(Box b, float x, float y, SDL_Color middle, SDL_Color edge) {
    constexpr int across = 16, down = 10;
    std::vector<SDL_Vertex> v;
    std::vector<int> order;
    const float far = std::hypot(b.w / 2, b.h);
    const SDL_FColor m = soft(middle), e = soft(edge);
    for (int j = 0; j <= down; ++j) for (int i = 0; i <= across; ++i) {
        const float px = b.x + b.w * static_cast<float>(i) / across, py = b.y + b.h * static_cast<float>(j) / down;
        const float t = std::min(1.0f, std::hypot(px - x, py - y) / far), k = t * t;
        v.push_back({{px * scale_, py * scale_}, {m.r + (e.r - m.r) * k, m.g + (e.g - m.g) * k, m.b + (e.b - m.b) * k, 1}, {0, 0}});
        if (i == across || j == down) continue;
        const int at = j * (across + 1) + i;
        for (const int o : {at, at + 1, at + across + 1, at + 1, at + across + 1, at + across + 2}) order.push_back(o);
    }
    SDL_RenderGeometry(renderer_, nullptr, v.data(), static_cast<int>(v.size()), order.data(), static_cast<int>(order.size()));
}

void Canvas::icon(Icon i, Box b, SDL_Color c) {
    const float s = std::min(b.w, b.h) * 0.38f, cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    const SDL_FColor fc{static_cast<float>(c.r) / 255, static_cast<float>(c.g) / 255, static_cast<float>(c.b) / 255, 1};
    const auto tri = [&](float x1, float y1, float x2, float y2, float x3, float y3) {
        const SDL_Vertex v[3] = {{{x1 * scale_, y1 * scale_}, fc, {0, 0}}, {{x2 * scale_, y2 * scale_}, fc, {0, 0}}, {{x3 * scale_, y3 * scale_}, fc, {0, 0}}};
        SDL_RenderGeometry(renderer_, nullptr, v, 3, nullptr, 0);
    };
    const float h = s / 2, bar = std::max(1.5f, s * 0.18f);
    switch (i) {
    case Icon::Play: tri(cx - h * 0.8f, cy - h, cx - h * 0.8f, cy + h, cx + h, cy); break;
    case Icon::Pause:
        fill({cx - h * 0.8f, cy - h, s * 0.28f, s}, c);
        fill({cx + h * 0.8f - s * 0.28f, cy - h, s * 0.28f, s}, c);
        break;
    case Icon::Previous:
        fill({cx - h, cy - h, bar, s}, c);
        tri(cx + h, cy - h, cx + h, cy + h, cx - h + bar, cy);
        break;
    case Icon::Next:
        fill({cx + h - bar, cy - h, bar, s}, c);
        tri(cx - h, cy - h, cx - h, cy + h, cx + h - bar, cy);
        break;
    case Icon::Fold: tri(cx - h, cy + h * 0.5f, cx + h, cy + h * 0.5f, cx, cy - h * 0.5f); break;
    case Icon::Unfold: tri(cx - h, cy - h * 0.5f, cx + h, cy - h * 0.5f, cx, cy + h * 0.5f); break;
    case Icon::Shuffle:                          // two lines that swap places
    case Icon::Repeat: {                         // two halves of a loop
        const float u = s * 0.72f, t = std::max(1.5f, s * 0.13f) / 2;
        const auto line = [&](float x1, float y1, float x2, float y2) {
            x1 = cx + x1 * u; y1 = cy + y1 * u; x2 = cx + x2 * u; y2 = cy + y2 * u;
            const float n = std::max(0.01f, std::hypot(x2 - x1, y2 - y1)), dx = (x2 - x1) / n * t, dy = (y2 - y1) / n * t;
            tri(x1 - dx - dy, y1 - dy + dx, x1 - dx + dy, y1 - dy - dx, x2 + dx - dy, y2 + dy + dx);
            tri(x2 + dx - dy, y2 + dy + dx, x1 - dx + dy, y1 - dy - dx, x2 + dx + dy, y2 + dy - dx);
        };
        const auto head = [&](float x, float y, float way) {
            tri(cx + (x - way * 0.45f) * u, cy + (y - 0.36f) * u, cx + (x - way * 0.45f) * u, cy + (y + 0.36f) * u, cx + x * u, cy + y * u);
        };
        if (i == Icon::Shuffle) for (const float d : {1.0f, -1.0f}) {
            line(-1, -0.55f * d, -0.55f, -0.55f * d);
            line(-0.55f, -0.55f * d, 0.2f, 0.55f * d);
            line(0.2f, 0.55f * d, 0.6f, 0.55f * d);
            head(1.05f, 0.55f * d, 1);
        }
        else for (const float d : {1.0f, -1.0f}) {
            line(-1 * d, 0.05f * d, -1 * d, -0.62f * d);
            line(-1 * d, -0.62f * d, 0.45f * d, -0.62f * d);
            head(0.95f * d, -0.62f * d, d);
        }
        break;
    }
    }
}

const Canvas::Glyph& Canvas::glyph(Key k) {
    const auto found = glyphs_.find(k);
    if (found != glyphs_.end()) return found->second;
    Glyph g;
    const stbtt_fontinfo* font = fonts_[static_cast<int>(k.face)].get();
    int w = 0, h = 0, dx = 0, dy = 0;
    const float s = stbtt_ScaleForMappingEmToPixels(font, static_cast<float>(k.px));
    unsigned char* bits = stbtt_GetCodepointBitmap(font, s, s, k.code, &w, &h, &dx, &dy);
    if (bits) {
        std::vector<unsigned char> rgba(static_cast<size_t>(w * h) * 4, 255);
        for (int i = 0; i < w * h; ++i) rgba[static_cast<size_t>(i) * 4 + 3] = bits[i];
        g.texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (g.texture) {
            SDL_UpdateTexture(g.texture, nullptr, rgba.data(), w * 4);
            SDL_SetTextureBlendMode(g.texture, SDL_BLENDMODE_BLEND);
        }
        stbtt_FreeBitmap(bits, nullptr);
    }
    g.w = static_cast<float>(w); g.h = static_cast<float>(h); g.dx = static_cast<float>(dx); g.dy = static_cast<float>(dy);
    return glyphs_.emplace(k, g).first->second;
}

float Canvas::textWidth(const std::string& s, float size, Face f) const {
    const stbtt_fontinfo* font = fonts_[static_cast<int>(f)].get();
    const float k = stbtt_ScaleForMappingEmToPixels(font, size);
    float w = 0;
    for (size_t i = 0; i < s.size();) {
        int advance = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(font, nextCode(s, i), &advance, &bearing);
        w += static_cast<float>(advance) * k;
    }
    return w;
}

void Canvas::text(const std::string& full, Box b, float size, SDL_Color c, Face f, Align align) {
    if (b.w <= 0) return;
    std::string s = full;
    float w = textWidth(s, size, f);
    if (w > b.w + 0.5f) {
        const std::string dots = "\xE2\x80\xA6";
        while (!s.empty() && w > b.w) {
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
            if (!s.empty()) s.pop_back();
            while (!s.empty() && s.back() == ' ') s.pop_back();
            w = textWidth(s + dots, size, f);
        }
        s += dots;
    }
    const stbtt_fontinfo* font = fonts_[static_cast<int>(f)].get();
    const int whole = static_cast<int>(std::lround(size * scale_));
    const float k = stbtt_ScaleForMappingEmToPixels(font, static_cast<float>(whole));
    float x = (align == Left ? b.x : align == Right ? b.x + b.w - w : b.x + (b.w - w) / 2) * scale_;
    const float base = std::round((b.y + b.h / 2 + size * 0.34f) * scale_);
    for (size_t i = 0; i < s.size();) {
        const int code = nextCode(s, i);
        const Glyph& g = glyph({f, whole, code});
        if (g.texture) {
            SDL_SetTextureColorMod(g.texture, c.r, c.g, c.b);
            const SDL_FRect to{std::round(x + g.dx), base + g.dy, g.w, g.h};
            SDL_RenderTexture(renderer_, g.texture, nullptr, &to);
        }
        int advance = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(font, code, &advance, &bearing);
        x += static_cast<float>(advance) * k;
    }
}

} // namespace kwomo
