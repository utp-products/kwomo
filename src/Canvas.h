#pragma once
// One window and the few things kWomo needs to draw in it. All sizes are in points; the canvas works out pixels, so
// everything stays sharp on a dense screen.

#include <SDL3/SDL.h>

#include <map>
#include <memory>
#include <string>

struct stbtt_fontinfo;

namespace kwomo {

struct Box {
    float x = 0, y = 0, w = 0, h = 0;
    bool has(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

enum class Icon { Play, Pause, Previous, Next, Fold, Unfold, Shuffle, Repeat };
enum class Face { Sans, Mono };

class Canvas {
public:
    Canvas(const char* title, int w, int h);
    Canvas(const Canvas& over, Box b);           // a menu that hangs from another window, and may stick out of it
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    bool ok() const { return renderer_ != nullptr; }
    SDL_Window* window() const { return window_; }
    SDL_WindowID id() const { return SDL_GetWindowID(window_); }
    float width() const { return width_; }
    float height() const { return height_; }
    float scale() const { return scale_; }       // pixels in a point
    float fromWindow(float v) const;             // mouse position to points
    int toWindow(float points) const;            // points to SDL's window units

    void begin(SDL_Color background);
    void end() { SDL_RenderPresent(renderer_); }
    void fill(Box b, SDL_Color c);
    void frame(Box b, SDL_Color c, float thick = 1);
    void icon(Icon i, Box b, SDL_Color c);
    void line(float x1, float y1, float x2, float y2, float thick, SDL_Color c);    // smooth at any angle
    void dot(float x, float y, float r, SDL_Color c);
    void ring(float x, float y, float inner, float outer, float from, float to, SDL_Color c);     // part of one; angles from the top
    void glow(Box b, float x, float y, SDL_Color middle, SDL_Color edge);           // lit from (x, y)
    void clip(Box b);
    void unclip() { SDL_SetRenderClipRect(renderer_, nullptr); }

    // Text sits on the middle of the box. Too long for it, and the end becomes an ellipsis.
    enum Align { Left, Centre, Right };
    void text(const std::string& s, Box b, float size, SDL_Color c, Face f = Face::Sans, Align a = Left);
    float textWidth(const std::string& s, float size, Face f = Face::Sans) const;

private:
    struct Glyph { SDL_Texture* texture = nullptr; float w = 0, h = 0, dx = 0, dy = 0; };
    struct Key { Face face; int px; int code; bool operator<(const Key& o) const {
        return face != o.face ? face < o.face : px != o.px ? px < o.px : code < o.code; } };
    const Glyph& glyph(Key k);
    void prepare();
    SDL_FRect px(Box b) const;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    std::map<Key, Glyph> glyphs_;
    std::unique_ptr<stbtt_fontinfo> fonts_[2];
    float width_ = 0, height_ = 0, scale_ = 1;
};

} // namespace kwomo
