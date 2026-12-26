#include "App.h"

#include "Find.h"
#include "Modules.h"
#include "Tags.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace kwomo {
namespace {

constexpr float kPad = 8, kGap = 6, kRow = 26, kFoot = 28, kButton = 32, kSeek = 16, kBar = 12;
constexpr int kLeast = 190;                      // narrowest useful window

// The smaller the window, the less the display says.
struct Step { float width, height; };
constexpr Step kSteps[] = {{0, 36}, {270, 58}, {390, 78}, {510, 136}};
float headHeight(int step) { return kPad + kSteps[step].height + kGap + kSeek + kGap + kButton + kPad; }
int stepFor(float w, float h) {
    int s = 0;
    for (int i = 1; i < 4; ++i) if (w >= kSteps[i].width && h >= headHeight(i) - 1) s = i;
    return s;
}
int stepWanted(float w) { return stepFor(w, 1e9f); }

std::string clock(double s) {
    const long t = static_cast<long>(std::max(0.0, s));
    char b[32];
    if (t >= 3600) std::snprintf(b, sizeof b, "%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60);
    else std::snprintf(b, sizeof b, "%ld:%02ld", t / 60, t % 60);
    return b;
}

// A whole library is easier to picture in days.
std::string lengthOf(double s) {
    return s >= 2 * 86400 ? std::to_string(static_cast<long>(s / 86400)) + " days" : clock(s);
}

std::string kilohertz(int hz) {
    char b[24];
    std::snprintf(b, sizeof b, hz % 1000 ? (hz % 100 ? "%.2f kHz" : "%.1f kHz") : "%.0f kHz", hz / 1000.0);
    return b;
}

enum Told { Length, Trouble, End, Opened, SaveAs, Tagged, Looked, Found };
struct Tell { unsigned id = 0; double seconds = 0; std::string text; std::vector<std::string> files; Playlist list; };

void SDLCALL feed(void* user, SDL_AudioStream* stream, int more, int) {
    float b[2048];
    while (more > 0) {
        const int frames = std::min(1024, (more + 7) / 8);
        static_cast<Engine*>(user)->pull(b, frames);
        SDL_PutAudioStreamData(stream, b, frames * 8);
        more -= frames * 8;
    }
}

std::string home() {
    char* p = SDL_GetPrefPath(nullptr, "kwomo");
    const std::string s = p ? p : "";
    SDL_free(p);
    return s;
}

const SDL_DialogFileFilter* openKinds() {
    static const std::string all = [] { std::string s = "xspf;m3u;m3u8"; for (const auto& e : playableExtensions()) s += ";" + e; return s; }();
    static const SDL_DialogFileFilter kinds[] = {{"Music and playlists", all.c_str()}, {"All files", "*"}};
    return kinds;
}
const SDL_DialogFileFilter kSaveKinds[] = {{"XSPF playlist", "xspf"}, {"M3U playlist", "m3u8"}};

} // namespace

App::App() = default;

App::~App() {
    enough_ = true;
    if (adder_.joinable()) adder_.join();
    if (measurer_.joinable()) measurer_.join();
    if (engine_) saveSettings();
    SDL_DestroyAudioStream(sound_);              // stops the sound card before the engine goes
    engine_.reset();
    popped_.canvas.reset();
    main_.canvas.reset();
    SDL_Quit();
}

// SDL tries PipeWire first even where it isn't running, and its library then complains in the terminal.
static bool startAudio() {
#ifdef SDL_PLATFORM_LINUX
    const char* at = SDL_getenv("PIPEWIRE_RUNTIME_DIR");
    if (!at) at = SDL_getenv("XDG_RUNTIME_DIR");
    std::error_code ec;
    if (!SDL_getenv("PIPEWIRE_REMOTE") && !(at && fs::exists(fs::path(at) / "pipewire-0", ec))) {
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "pulseaudio,alsa");   // SDL_AUDIO_DRIVER in the environment still wins
        if (SDL_InitSubSystem(SDL_INIT_AUDIO)) return true;
        SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
    }
#endif
    return SDL_InitSubSystem(SDL_INIT_AUDIO);
}

bool App::start(const std::vector<std::string>& files, std::string& why) {
    SDL_SetAppMetadata("kWomo", "0.5.1", "org.uncletallest.kwomo");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_ROLE, "music");
#if defined(SDL_PLATFORM_UNIX) && !defined(SDL_PLATFORM_APPLE) && !defined(SDL_PLATFORM_HAIKU)
    // Left to itself, SDL picks XWayland on Wayland desktops that lack a feature only games need.
    if (SDL_getenv("WAYLAND_DISPLAY")) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "wayland,x11");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO)) { why = SDL_GetError(); return false; }
    events_ = SDL_RegisterEvents(1);
    loadSettings();

    // Play at the sound card's own rate, so sound is converted once at most.
    int rate = 48000;
    std::string deaf;
    if (startAudio()) {
        SDL_AudioSpec have{};
        if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &have, nullptr) && have.freq >= 8000) rate = have.freq;
    }
    engine_ = std::make_unique<Engine>(rate);
    const auto tell = [this](Told what, Tell t) {
        SDL_Event e{};
        e.type = events_;
        e.user.code = what;
        e.user.data1 = new Tell(std::move(t));
        if (!SDL_PushEvent(&e)) delete static_cast<Tell*>(e.user.data1);
    };
    engine_->onLength = [tell](unsigned id, double s) { Tell t; t.id = id; t.seconds = s; tell(Length, std::move(t)); };
    engine_->onTrouble = [tell](unsigned id, const std::string& w) { Tell t; t.id = id; t.text = w; tell(Trouble, std::move(t)); };
    engine_->onEnd = [tell] { tell(End, {}); };
    engine_->setVolume(volume_);
    const SDL_AudioSpec ours{SDL_AUDIO_F32, 2, rate};
    sound_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &ours, feed, engine_.get());
    if (!sound_) deaf = SDL_GetError();
    silent_ = true;                              // it opens paused

    main_.canvas = std::make_unique<Canvas>("kWomo", wide_, folded_ ? static_cast<int>(headHeight(stepWanted(static_cast<float>(wide_)))) : tall_);
    if (!main_.canvas->ok()) { why = SDL_GetError(); return false; }
    SDL_SetWindowMinimumSize(main_.canvas->window(), main_.canvas->toWindow(kLeast), main_.canvas->toWindow(headHeight(0)));

    // One song opened from a file manager shouldn't wipe out the list you had. A whole list or folder takes its place.
    lastTrack_ = selected_;
    remember_ = files.empty();                   // and not before it has been read
    whole_ = std::any_of(files.begin(), files.end(), [](const std::string& f) {
        std::error_code ec;
        const std::string e = plain(fs::u8path(f).extension().u8string());
        return e == ".xspf" || e == ".m3u" || e == ".m3u8" || fs::is_directory(fs::u8path(f), ec);
    });
    if (!files.empty()) {
        selected_ = 0;
        playFirst_ = true;
        addFiles(files);
    } else {                                     // opened by itself: put back the last list, ready but quiet
        const int at = selected_;
        std::error_code ec;
        for (const char* last : {"last.xspf", "last.m3u8"})      // before 0.2.1 it was an M3U8
            if (fs::exists(fs::u8path(home() + last), ec)) { list_.add(home() + last); break; }
        selected_ = at;
        for (const Track& t : list_.tracks()) if (t.artist.empty() || t.seconds <= 0) break; else measured_ = t.id;
        listChanged();
    }
    for (const Module& m : modules()) if (!m.trouble.empty()) say("Didn't load " + m.name + ": " + m.trouble);
    if (!deaf.empty()) say("No sound: " + deaf);
    draw();
    SDL_ShowWindow(main_.canvas->window());
    return true;
}

void App::run() {
    Uint64 fitAt = 0;
    while (!quit_) {
        const Uint64 t = SDL_GetTicks();
        // Wake only when something will look different. Paused, kWomo sleeps until you touch it.
        int wait = -1;
        const bool seen = !(SDL_GetWindowFlags(main_.canvas->window()) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN));
        const bool meters = stepFor(main_.canvas->width(), main_.canvas->height()) == 3;
        const bool falling = now_.peak[0] > 0.01f || now_.peak[1] > 0.01f;
        if (now_.state == Now::Playing) wait = seen ? (meters ? 33 : 200) : 1000;
        else if (meters && seen && falling && !silent_) wait = 33;
        else if (!silent_) wait = 200;
        if (noteUntil_) wait = std::min<int>(wait < 0 ? 5000 : wait, static_cast<int>(noteUntil_ > t ? noteUntil_ - t + 1 : 1));
        if (fitAt) wait = std::min<int>(wait < 0 ? 200 : wait, 100);

        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, wait)) {
            do {
                if (e.type == SDL_EVENT_WINDOW_RESIZED && e.window.windowID == main_.canvas->id()) fitAt = SDL_GetTicks() + 250;
                handle(e);
            } while (!quit_ && SDL_PollEvent(&e));
        }
        if (quit_) break;
        const Uint64 after = SDL_GetTicks();
        if (fitAt && after >= fitAt) { fitAt = 0; fit(); }
        if (noteUntil_ && after >= noteUntil_) { noteUntil_ = 0; note_.clear(); dirty_ = true; }

        const Now was = now_;
        now_ = engine_->now();
        if (now_.id != was.id || now_.state != was.state) {
            current_ = now_.id ? list_.find(now_.id) : -1;
            if (current_ >= 0 && now_.id != was.id) {
                reveal_ = true;
                { std::lock_guard<std::mutex> l(soonLock_); soon_ = now_.id; soonPath_ = list_.at(current_).path; }
                look();
            }
            SDL_SetWindowTitle(main_.canvas->window(), current_ >= 0 ? (list_.at(current_).label() + " - kWomo").c_str() : "kWomo");
            dirty_ = true;
        }
        if (now_.state == Now::Playing) quietSince_ = 0;
        else if (!silent_) {                     // let the sound card rest once the last of it has faded
            if (!quietSince_) quietSince_ = after;
            else if (after - quietSince_ > 400) { SDL_PauseAudioStreamDevice(sound_); silent_ = true; }
        }
        if (dirty_ || (seen && (now_.state == Now::Playing || falling))) draw();
    }
}

// ---------------------------------------------------------------- drawing

void App::draw() {
    dirty_ = false;
    drawMain();
    if (popped_.canvas) {
        Canvas& c = *popped_.canvas;
        popped_.hot.clear();
        c.begin(look_.back);
        drawList(popped_, {kPad, kPad, c.width() - 2 * kPad, c.height() - 2 * kPad});
        c.end();
    }
    reveal_ = false;
    listen();
}

void App::drawMain() {
    Canvas& c = *main_.canvas;
    View& v = main_;
    v.hot.clear();
    c.begin(look_.back);
    const float w = c.width() - 2 * kPad;
    const int detail = stepFor(c.width(), c.height());
    float y = kPad;
    const bool alone = folded_ || popped_.canvas;
    // Folded, any spare height goes to the display.
    const float display = alone ? std::max(kSteps[detail].height, c.height() - headHeight(detail) + kSteps[detail].height) : kSteps[detail].height;
    drawDisplay(c, {kPad, y, w, display});
    y += display + kGap;

    const double at = seekTo_ >= 0 ? static_cast<double>(seekTo_) * now_.length : now_.seconds;
    slider(v, Seek, {kPad, y, w, kSeek}, now_.length > 0 ? static_cast<float>(at / now_.length) : 0, [this](float f) { if (now_.length > 0) seekTo_ = f; });
    y += kSeek + kGap;

    float x = kPad;
    const float bw = w < 200 ? (w - 4 * 3) / 4 : 40;
    iconButton(v, Prev, {x, y, bw, kButton}, Icon::Previous, [this] { step(-1); });
    x += bw + 4;
    iconButton(v, PlayPause, {x, y, bw, kButton}, now_.state == Now::Playing ? Icon::Pause : Icon::Play, [this] { playPause(); }, true);
    x += bw + 4;
    iconButton(v, Next, {x, y, bw, kButton}, Icon::Next, [this] { step(1); });
    x += bw + 4;
    const float foldX = kPad + w - bw;
    if (!popped_.canvas) iconButton(v, FoldIt, {foldX, y, bw, kButton}, folded_ ? Icon::Unfold : Icon::Fold, [this] { fold(!folded_); });
    float end = popped_.canvas ? kPad + w : foldX - 10;
    if (end - x >= 180) {
        const float s = 34;
        end -= 2 * s + 4;
        iconButton(v, Shuffle, {end, y, s, kButton}, Icon::Shuffle, [this] { setShuffle(!shuffle_); }, shuffle_);
        const Box l{end + s + 4, y, s, kButton};
        iconButton(v, Loop, l, Icon::Repeat, [this] { nextLoop(); }, loop_ != Engine::Once);
        if (loop_ == Engine::One) c.text("1", l, 11, look_.onAccent, Face::Sans, Canvas::Centre);
        end -= 10;
    }
    if (end - x > 90) {
        x += 8;
        if (end - x > 180) { c.text("Volume", {x, y, 52, kButton}, 13, look_.soft); x += 58; }
        slider(v, Volume, {x, y, std::min(end - x, 180.0f), kButton}, volume_, [this](float f) { setVolume(f); });
    }
    y += kButton + kGap;

    if (!alone && c.height() - y > 60) drawList(v, {kPad, y, w, c.height() - y - kPad});
    c.end();
}

void App::drawDisplay(Canvas& c, Box b) {
    c.fill(b, look_.glass);
    c.frame(b, look_.line);
    const int step = stepFor(c.width(), c.height());
    const Box in{b.x + 10, b.y + 7, b.w - 20, b.h - 14};
    const bool some = now_.id != 0 && current_ >= 0;
    const bool hidden = folded_ || popped_.canvas;
    const std::string title = hidden && !note_.empty() ? note_ : some ? list_.at(current_).label() : list_.empty() ? "Drop some music here" : "kWomo";
    const float big = step == 3 ? 24 : 17, top = step == 3 ? 30 : 22;
    const std::string time = some ? clock(seekTo_ >= 0 ? static_cast<double>(seekTo_) * now_.length : now_.seconds) : "";
    const float tw = time.empty() ? 0 : c.textWidth(time, big, Face::Mono);
    const float mid = step == 0 ? (in.h - top) / 2 : 0;
    c.text(title, {in.x, in.y + mid, in.w - tw - (tw > 0 ? 10 : 0), top}, step == 3 ? 19 : 15, look_.lit);
    c.text(time, {in.x, in.y + mid, in.w, top}, big, look_.lit, Face::Mono, Canvas::Right);
    if (step == 0) return;

    float y = in.y + top + 2, x = in.x;
    const auto word = [&](const std::string& s, SDL_Color col, float size = 13) {
        c.text(s, {x, y, in.x + in.w - x, 18}, size, col, Face::Mono);
        x += c.textWidth(s, size, Face::Mono) + 14;
    };
    word(now_.state == Now::Playing ? "Play" : now_.state == Now::Paused ? "Pause" : "Stop", look_.warm);
    if (some) {
        if (now_.format.rate) word(now_.format.name, look_.lit);
        word(std::to_string(current_ + 1) + "/" + std::to_string(list_.size()), look_.lit);
        const std::string all = now_.length > 0 ? clock(now_.length) : "";
        c.text(all, {in.x, y, in.w, 18}, 13, look_.lit, Face::Mono, Canvas::Right);
        const float room = in.x + in.w - c.textWidth(all, 13, Face::Mono) - 10;
        const std::string again = loop_ == Engine::One ? "Repeat 1" : "Repeat";
        if (step < 3 && shuffle_ && x + c.textWidth("Shuffle", 13, Face::Mono) < room) word("Shuffle", look_.warm);
        if (step < 3 && loop_ != Engine::Once && x + c.textWidth(again, 13, Face::Mono) < room) word(again, look_.warm);
    }
    if (step == 1) return;

    const Format& f = now_.format;
    y += 20;
    x = in.x;
    if (some && f.rate) {
        char k[32];
        std::snprintf(k, sizeof k, "%-4d kbps", now_.kbps);     // fixed width, so it doesn't jitter
        word(now_.kbps ? k : "-    kbps", look_.lit);
        word(kilohertz(f.rate), look_.lit);
        if (f.bits) word(std::to_string(f.bits) + " bit", look_.lit);
    }
    // Unlit labels stay faintly visible, like the real thing.
    const bool known = some && f.rate;
    word("Mono", known && f.channels == 1 ? look_.lit : look_.unlit);
    word(f.channels > 2 && known ? "Surround" : "Stereo", known && f.channels > 1 ? look_.lit : look_.unlit);
    if (step == 2) return;

    y += 24;
    const int lights = 32;
    for (int ch = 0; ch < 2; ++ch, y += 14) {
        c.text(ch ? "R" : "L", {in.x, y, 14, 10}, 12, look_.lit, Face::Mono);
        const float db = 20 * std::log10(std::max(1e-5f, now_.peak[static_cast<size_t>(ch)]));
        const int on = static_cast<int>(std::lround(std::clamp((db + 48) / 48, 0.0f, 1.0f) * lights));
        const float w = (in.w - 18) / lights;
        for (int i = 0; i < lights; ++i)
            c.fill({in.x + 18 + static_cast<float>(i) * w, y + 1, w - 2, 8}, i >= on ? look_.dark : i >= lights - 4 ? look_.warm : look_.lit);
    }
    y += 2;
    x = in.x;
    for (const char* kind : {"MP3", "FLAC", "WAV"}) word(kind, known && f.name == kind ? look_.lit : look_.unlit, 12);
    if (known && f.name != "MP3" && f.name != "FLAC" && f.name != "WAV") word(f.name, look_.lit, 12);
    const std::string again = loop_ == Engine::One ? "Repeat 1" : "Repeat";
    x = in.x + in.w - c.textWidth("Shuffle", 12, Face::Mono) - 14 - c.textWidth(again, 12, Face::Mono);
    word("Shuffle", shuffle_ ? look_.warm : look_.unlit, 12);
    word(again, loop_ != Engine::Once ? look_.warm : look_.unlit, 12);
}

void App::drawList(View& v, Box b) {
    Canvas& c = *v.canvas;
    if (finding_) {
        const Box box{b.x, b.y, b.w, kFoot};
        c.fill(box, look_.panel);
        c.frame(box, typing_ ? look_.text : look_.line, typing_ ? 2 : 1);
        const float cw = 26;
        const std::string count = words_.empty() ? "" : found_.empty() ? "nothing" : std::to_string(found_.size()) + " found";
        const float nw = count.empty() ? 0 : c.textWidth(count, 13, Face::Sans) + 10;
        const Box in{box.x + 8, box.y, box.w - 16 - cw - nw, box.h};
        v.hot.push_back({Hot::Button, {box.x, box.y, box.w - cw, box.h}, Words, [this] { typing_ = true; }, {}, -1});
        // Show the end of what's typed when it's longer than the box.
        std::string shown = words_;
        while (c.textWidth(shown, 14, Face::Sans) > in.w - 6 && !shown.empty()) {
            size_t n = 1;
            while (n < shown.size() && (static_cast<unsigned char>(shown[n]) & 0xC0) == 0x80) ++n;
            shown.erase(0, n);
        }
        if (words_.empty()) c.text("Artist, title, album or file", in, 14, look_.soft);
        else c.text(shown, in, 14, look_.text);
        if (typing_) c.fill({in.x + (words_.empty() ? -3 : c.textWidth(shown, 14, Face::Sans) + 1), box.y + 6, 2, box.h - 12}, look_.accent);
        c.text(count, {in.x, box.y, box.w - 16 - cw, box.h}, 13, look_.soft, Face::Sans, Canvas::Right);
        const Box x{box.x + box.w - cw, box.y, cw, box.h};
        c.text("x", x, 15, x.has(v.mx, v.my) ? look_.text : look_.soft, Face::Sans, Canvas::Centre);
        v.hot.push_back({Hot::Button, x, Find, [this] { closeFind(); }, {}, -1});
        b.y += kFoot + kGap;
        b.h -= kFoot + kGap;
    }
    const Box rows{b.x, b.y, b.w, b.h - kFoot - kGap};
    v.list = rows;
    c.fill(rows, look_.panel);
    const Box in{rows.x + 1, rows.y + 1, rows.w - 2, rows.h - 2};
    const int count = this->rows(), playing = rowOf(current_);
    const float all = static_cast<float>(count) * kRow;
    const bool bar = all > in.h;
    if (reveal_ && playing >= 0) {
        const float t = static_cast<float>(playing) * kRow;
        if (t < scroll_ || t + kRow > scroll_ + in.h) scroll_ = t - (in.h - kRow) / 2;
    }
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, all - in.h));
    c.clip(in);
    if (list_.empty()) c.text("Drop files or folders here, or press Add", in, 14, look_.soft, Face::Sans, Canvas::Centre);
    else if (!count) c.text("Nothing here by that name", in, 14, look_.soft, Face::Sans, Canvas::Centre);
    for (int row = static_cast<int>(scroll_ / kRow); row < count; ++row) {
        const int i = trackAt(row);
        const Box r{in.x, in.y + static_cast<float>(row) * kRow - scroll_, in.w - (bar ? kBar : 0), kRow};
        if (r.y > in.y + in.h) break;
        const Track& t = list_.at(i);
        const bool on = i == current_;
        if (on) c.fill(r, look_.accent);
        if (i == selected_) c.frame(r, on ? look_.text : look_.accent, 1);
        const SDL_Color ink = on ? look_.onAccent : t.trouble.empty() ? look_.text : look_.soft;
        const std::string len = t.trouble == kMissing ? "missing" : !t.trouble.empty() ? "won't play" : t.seconds > 0 ? clock(t.seconds) : "";
        const float lw = len.empty() ? 0 : c.textWidth(len, 13, Face::Sans) + 12;
        c.text(std::to_string(i + 1) + ". " + t.label(), {r.x + 8, r.y, r.w - 16 - lw, r.h}, 14, ink);
        c.text(len, {r.x, r.y, r.w - 8, r.h}, 13, ink, Face::Sans, Canvas::Right);
        Hot h{Hot::Row, r, List, {}, {}, i};
        // Rows half out of sight only answer where they can be seen.
        h.box.y = std::max(r.y, in.y);
        h.box.h = std::min(r.y + r.h, in.y + in.h) - h.box.y;
        v.hot.push_back(h);
    }
    c.unclip();
    if (bar) {
        const float size = std::max(24.0f, in.h * in.h / all), at = scroll_ / (all - in.h) * (in.h - size);
        const Box lane{in.x + in.w - kBar, in.y, kBar, in.h};
        const bool lit = held_ == Scroll || (!held_ && lane.has(v.mx, v.my));
        c.fill({lane.x + 2, in.y + at, kBar - 3, size}, lit ? look_.accent : look_.line);
        // Take hold of it anywhere on the grip; press beside the grip and it comes to you.
        v.hot.push_back({Hot::Bar, lane, Scroll, {}, [this, &v, lane, size, at, room = all - in.h](float) {
            if (held_ != Scroll) grip_ = v.my >= lane.y + at && v.my < lane.y + at + size ? v.my - lane.y - at : size / 2;
            scroll_ = std::clamp((v.my - lane.y - grip_) / std::max(1.0f, lane.h - size), 0.0f, 1.0f) * room;
            reveal_ = false;
        }, -1});
    }
    c.frame(rows, v.focus == List ? look_.text : look_.line);

    const float y = b.y + b.h - kFoot;
    float x = b.x, right = b.x + b.w;
    const bool tight = b.w < 330;
    if (b.w >= 480) { button(v, Open, {x, y, 54, kFoot}, "Open", [this] { askOpen(true); }); x += 58; }
    button(v, Add, {x, y, 50, kFoot}, "Add", [this] { askOpen(false); });
    x += 54;
    if (!tight) { button(v, Save, {x, y, 54, kFoot}, "Save", [this] { askSave(); }); x += 58; }
    if (!tight && !finding_ && !list_.empty()) { button(v, Find, {x, y, 50, kFoot}, "Find", [this] { openFind(); }); x += 54; }
    if (b.w >= 390 && !finding_ && !list_.empty()) { button(v, Clear, {x, y, 54, kFoot}, "Clear", [this] { clearList(); }); x += 58; }
    const float pw = popped_.canvas ? 76 : 70;
    button(v, Pop, {right - pw, y, pw, kFoot}, popped_.canvas ? "Put back" : "Pop out", [this] { popOut(!popped_.canvas); });
    right -= pw + 8;
    if (repeats_ && !finding_ && b.w >= 560) {
        const std::string label = "Clear " + std::to_string(repeats_) + (repeats_ == 1 ? " repeat" : " repeats");
        const float rw = c.textWidth(label, 13, Face::Sans) + 20;
        button(v, Repeats, {right - rw + 4, y, rw, kFoot}, label, [this] { clearRepeats(); });
        right -= rw + 4;
    }
    std::string foot = note_;
    if (foot.empty() && !list_.empty()) {
        foot = std::to_string(list_.size()) + (list_.size() == 1 ? " track" : " tracks");
        const std::string more = list_.seconds() > 0 ? ", " + lengthOf(list_.seconds()) + (measuring_ ? " so far" : "") : "";
        if (c.textWidth(foot + more, 13, Face::Sans) < right - x - 6) foot += more;
    }
    c.text(foot, {x + 4, y, right - x - 4, kFoot}, 13, look_.soft, Face::Sans, Canvas::Centre);
}

void App::button(View& v, Name n, Box b, const std::string& label, std::function<void()> press, bool strong) {
    Canvas& c = *v.canvas;
    const bool down = held_ == n && heldIn_ == &v, over = b.has(v.mx, v.my);
    c.fill(b, strong ? look_.accent : down ? look_.line : look_.panel);
    c.frame(b, v.focus == n ? look_.text : over ? look_.accent : look_.line, v.focus == n ? 2 : 1);
    if (!label.empty()) c.text(label, b, 13, strong ? look_.onAccent : look_.text, Face::Sans, Canvas::Centre);
    v.hot.push_back({Hot::Button, b, n, std::move(press), {}, -1});
}

void App::iconButton(View& v, Name n, Box b, Icon i, std::function<void()> press, bool strong) {
    button(v, n, b, "", std::move(press), strong);
    v.canvas->icon(i, b, strong ? look_.onAccent : look_.text);
}

void App::slider(View& v, Name n, Box b, float at, std::function<void(float)> slide) {
    Canvas& c = *v.canvas;
    at = std::clamp(at, 0.0f, 1.0f);
    const float y = b.y + b.h / 2, knob = b.x + 5 + at * (b.w - 10);
    c.fill({b.x, y - 2, b.w, 4}, look_.line);
    c.fill({b.x, y - 2, knob - b.x, 4}, look_.accent);
    c.fill({knob - 5, y - 7, 10, 14}, look_.text);
    if (v.focus == n) c.frame({b.x - 2, y - 9, b.w + 4, 18}, look_.text);
    v.hot.push_back({Hot::Slider, b, n, {}, std::move(slide), -1});
}

// ---------------------------------------------------------------- input

App::View* App::viewOf(SDL_WindowID id) {
    if (main_.canvas && id == main_.canvas->id()) return &main_;
    if (popped_.canvas && id == popped_.canvas->id()) return &popped_;
    return nullptr;
}

void App::handle(const SDL_Event& e) {
    if (e.type == events_) {
        const std::unique_ptr<Tell> t(static_cast<Tell*>(e.user.data1));
        const int i = list_.find(t->id);
        switch (e.user.code) {
        case Length: if (i >= 0) { list_.at(i).seconds = t->seconds; list_.at(i).trouble.clear(); } break;
        case Trouble:
            if (i >= 0) { list_.at(i).trouble = t->text; say("Skipped " + list_.at(i).label() + ": " + t->text); }
            if (t->text == kMissing && std::all_of(list_.tracks().rbegin(), list_.tracks().rend(), [](const Track& k) { return k.trouble == kMissing; }))
                say("None of these files are there. Is the drive plugged in?");
            break;
        case End: break;
        case Looked:
            if (finding_) found_ = find(list_, words_);  // by the names that have come in since
            look();                                      // in case the list grew meanwhile
            break;
        case Tagged:
            if (i >= 0 && !t->files[0].empty()) {
                Track& k = list_.at(i);
                k.title = t->files[0];
                k.artist = t->files[1];
                k.album = t->files[2];
                if (i == current_) SDL_SetWindowTitle(main_.canvas->window(), (k.label() + " - kWomo").c_str());
            }
            break;
        case Opened: addFiles(t->files, t->id != 0); break;
        case Found: {
            adder_.join();
            adding_ = false;
            const bool any = !t->list.empty(), instead = t->id && any, had = !list_.empty();
            if (instead) {
                if (finding_) closeFind();
                if (had) keepForUndo();
                engine_->stop();
                now_ = {};
                list_.clear();
                selected_ = 0;
                scroll_ = 0;
                playFirst_ = true;
            } else if (any) canUndo_ = false;
            if (any && (instead || whole_ || !playFirst_)) remember_ = true;
            const bool first = list_.empty();
            const int n = list_.add(std::move(t->list));
            listChanged();
            const std::string many = std::to_string(n) + (n == 1 ? " track" : " tracks");
            say(!t->text.empty() ? "Can't find anything to play in " + t->text
                : instead ? "Opened " + many + (had ? ". Ctrl+Z goes back" : "") : "Added " + many);
            if (playFirst_ && first && n) playFirst();
            if (n) playFirst_ = false;
            addNext();
            break;
        }
        case SaveAs: saveTo(t->text); break;
        }
        dirty_ = true;
        return;
    }
    switch (e.type) {
    case SDL_EVENT_QUIT: quit_ = true; break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (popped_.canvas && e.window.windowID == popped_.canvas->id()) popOut(false);
        else quit_ = true;
        break;
    case SDL_EVENT_TEXT_INPUT: if (typing_) type(e.text.text); break;
    case SDL_EVENT_KEY_DOWN: if (View* v = viewOf(e.key.windowID)) key(*v, e.key); break;
    case SDL_EVENT_MOUSE_MOTION: if (View* v = viewOf(e.motion.windowID)) mouse(*v, e); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: if (View* v = viewOf(e.button.windowID)) mouse(*v, e); break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (View* v = viewOf(e.wheel.windowID)) {
            if (v->list.h > 0 && v->list.has(v->mx, v->my)) scroll_ -= e.wheel.y * kRow * 3;
            else setVolume(volume_ + e.wheel.y * 0.04f);
            dirty_ = true;
        }
        break;
    case SDL_EVENT_DROP_FILE: addFiles({e.drop.data}); break;
    default:
        if (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST) {
            if (e.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) if (View* v = viewOf(e.window.windowID)) v->mx = v->my = -1;
            dirty_ = true;
        }
    }
}

void App::mouse(View& v, const SDL_Event& e) {
    const bool move = e.type == SDL_EVENT_MOUSE_MOTION;
    v.mx = v.canvas->fromWindow(move ? e.motion.x : e.button.x);
    v.my = v.canvas->fromWindow(move ? e.motion.y : e.button.y);
    dirty_ = true;
    const auto slideTo = [&](const Hot& h) { h.slide(std::clamp((v.mx - h.box.x - 5) / (h.box.w - 10), 0.0f, 1.0f)); };

    if (move) {
        if (!held_ || heldIn_ != &v) return;
        if (dragRow_ >= 0) {
            if (finding_) return;                // the neighbours aren't really neighbours
            for (const Hot& h : v.hot)
                if (h.kind == Hot::Row && h.row != dragRow_ && h.box.has(v.mx, v.my)) {
                    canUndo_ = false;
                    remember_ = true;
                    list_.move(dragRow_, h.row);
                    selected_ = dragRow_ = h.row;
                    clickRow_ = -1;
                    listChanged();
                    break;
                }
            return;
        }
        for (const Hot& h : v.hot) {
            if (h.name != held_ || (h.kind != Hot::Slider && h.kind != Hot::Bar)) continue;
            h.kind == Hot::Bar ? h.slide(0) : slideTo(h);
            break;
        }
        return;
    }
    if (e.button.button != SDL_BUTTON_LEFT) return;

    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        v.focus = None;
        typing_ = false;
        for (const Hot& h : v.hot) {
            if (!h.box.has(v.mx, v.my)) continue;
            if (h.kind == Hot::Bar) h.slide(0);      // before it counts as held
            held_ = h.name;
            heldIn_ = &v;
            if (h.kind == Hot::Slider) slideTo(h);
            if (h.kind == Hot::Row) {
                select(h.row);
                const Uint64 t = SDL_GetTicks();
                if (clickRow_ == h.row && t - clickAt_ < 450) { clickRow_ = -1; playAt(h.row); }
                else { clickRow_ = h.row; clickAt_ = t; dragRow_ = h.row; }
            }
            break;
        }
        return;
    }
    const int was = held_;
    const bool here = heldIn_ == &v;
    held_ = None;
    heldIn_ = nullptr;
    dragRow_ = -1;
    if (was == Seek && seekTo_ >= 0) { engine_->seek(static_cast<double>(seekTo_) * now_.length); seekTo_ = -1; }
    if (!was || !here) return;
    for (const Hot& h : v.hot)
        if (h.name == was && h.kind == Hot::Button && h.box.has(v.mx, v.my)) { const auto press = h.press; press(); return; }   // may close this window
}

void App::key(View& v, const SDL_KeyboardEvent& k) {
    const bool ctrl = k.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI), alt = k.mod & SDL_KMOD_ALT, shift = k.mod & SDL_KMOD_SHIFT;
    dirty_ = true;
    const Hot* on = nullptr;
    for (const Hot& h : v.hot) if (v.focus && h.name == v.focus) { on = &h; break; }
    const float nudge = k.key == SDLK_LEFT ? -1.0f : 1.0f;

    if (typing_ && !ctrl) switch (k.key) {       // letters arrive on their own; these are the keys that aren't letters
    case SDLK_BACKSPACE:
        while (!words_.empty() && (static_cast<unsigned char>(words_.back()) & 0xC0) == 0x80) words_.pop_back();
        if (!words_.empty()) words_.pop_back();
        findAgain();
        return;
    case SDLK_RETURN:
    case SDLK_KP_ENTER: if (!found_.empty()) { playAt(selected_); closeFind(); } return;
    case SDLK_TAB: typing_ = false; v.focus = List; return;
    case SDLK_ESCAPE:
    case SDLK_UP: case SDLK_DOWN: case SDLK_PAGEUP: case SDLK_PAGEDOWN:
    case SDLK_MEDIA_PLAY_PAUSE: case SDLK_MEDIA_PLAY: case SDLK_MEDIA_PAUSE: case SDLK_MEDIA_NEXT_TRACK: case SDLK_MEDIA_PREVIOUS_TRACK: break;
    default: return;
    }
    if (typing_ && ctrl) {
        if (k.key == SDLK_V) { if (char* s = SDL_GetClipboardText()) { type(s); SDL_free(s); } return; }
        if (k.key == SDLK_BACKSPACE || k.key == SDLK_U) { words_.clear(); findAgain(); return; }
    }

    switch (k.key) {
    case SDLK_TAB: {
        std::vector<int> names;
        for (const Hot& h : v.hot) if (h.kind != Hot::Bar && std::find(names.begin(), names.end(), h.name) == names.end()) names.push_back(h.name);
        if (names.empty()) return;
        const auto at = std::find(names.begin(), names.end(), v.focus);
        const size_t n = names.size();
        const size_t i = at == names.end() ? (shift ? n - 1 : 0) : (static_cast<size_t>(at - names.begin()) + (shift ? n - 1 : 1)) % n;
        v.focus = names[i];
        return;
    }
    case SDLK_SPACE:
        if (on && on->kind == Hot::Button) { const auto press = on->press; if (!k.repeat) press(); }
        else if (!k.repeat) playPause();
        return;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        if (on && on->kind == Hot::Button) { const auto press = on->press; if (!k.repeat) press(); }
        else playAt(selected_);
        return;
    case SDLK_ESCAPE: v.focus = None; if (finding_) closeFind(); return;
    case SDLK_LEFT:
    case SDLK_RIGHT:
        if (ctrl) step(static_cast<int>(nudge));
        else if (v.focus == Volume) setVolume(volume_ + nudge * 0.05f);
        else if (now_.id) engine_->seek(std::max(0.0, now_.seconds + static_cast<double>(nudge) * (shift ? 30 : 5)));
        return;
    case SDLK_UP: alt ? moveSelected(-1) : selectRow(rowOf(selected_) - 1); reveal_ = false; return;
    case SDLK_DOWN: alt ? moveSelected(1) : selectRow(rowOf(selected_) + 1); reveal_ = false; return;
    case SDLK_PAGEUP: selectRow(rowOf(selected_) - 10); return;
    case SDLK_PAGEDOWN: selectRow(rowOf(selected_) + 10); return;
    case SDLK_HOME: selectRow(0); return;
    case SDLK_END: selectRow(rows() - 1); return;
    case SDLK_DELETE: removeSelected(); return;
    case SDLK_PLUS: case SDLK_EQUALS: case SDLK_KP_PLUS: setVolume(volume_ + 0.05f); return;
    case SDLK_MINUS: case SDLK_KP_MINUS: setVolume(volume_ - 0.05f); return;
    case SDLK_MEDIA_PLAY_PAUSE: case SDLK_MEDIA_PLAY: case SDLK_MEDIA_PAUSE: playPause(); return;
    case SDLK_MEDIA_NEXT_TRACK: step(1); return;
    case SDLK_MEDIA_PREVIOUS_TRACK: step(-1); return;
    case SDLK_O: if (ctrl) askOpen(!shift); return;
    case SDLK_S: if (ctrl) askSave(); else setShuffle(!shuffle_); return;
    case SDLK_R: if (!ctrl) nextLoop(); return;
    case SDLK_N: if (ctrl) clearList(); return;
    case SDLK_Q: if (ctrl) quit_ = true; return;
    case SDLK_F: if (ctrl) openFind(); else if (!popped_.canvas) fold(!folded_); return;
    case SDLK_J: if (!ctrl) openFind(); return;      // Winamp's "jump to file"
    case SDLK_Z: if (ctrl) undo(); return;
    default: return;
    }
}

// ---------------------------------------------------------------- doing things

void App::listChanged() {
    queueUp();
    current_ = now_.id ? list_.find(now_.id) : -1;
    selected_ = std::clamp(selected_, 0, std::max(0, list_.size() - 1));
    repeats_ = list_.repeats();
    if (finding_) found_ = find(list_, words_);
    dirty_ = true;
    look();
}

// Tells the engine what plays after what. Shuffling is only a different order; the list you see doesn't move.
void App::queueUp() {
    std::vector<Item> q;
    q.reserve(static_cast<size_t>(list_.size()));
    if (!shuffle_) {
        for (const Track& t : list_.tracks()) q.push_back({t.id, t.path});
    } else {
        std::unordered_map<unsigned, const Track*> left;
        for (const Track& t : list_.tracks()) left[t.id] = &t;
        std::vector<unsigned> kept;
        for (const unsigned id : order_) if (left.count(id)) kept.push_back(id);
        std::vector<unsigned> added;
        const std::unordered_set<unsigned> known(kept.begin(), kept.end());
        for (const Track& t : list_.tracks()) if (!known.count(t.id)) added.push_back(t.id);
        order_ = std::move(kept);
        if (!added.empty()) {                    // new ones land anywhere among those still to come
            order_.insert(order_.end(), added.begin(), added.end());
            const auto at = std::find(order_.begin(), order_.end(), now_.id);
            std::shuffle(at == order_.end() ? order_.begin() : at + 1, order_.end(), dice_);
        }
        for (const unsigned id : order_) q.push_back({id, left[id]->path});
    }
    engine_->setQueue(std::move(q), loop_);
}

void App::setShuffle(bool on) {
    shuffle_ = on;
    order_.clear();
    if (on && now_.id) order_.push_back(now_.id);    // this one first, then the rest in any order
    queueUp();
    say(on ? "Shuffle on" : "Shuffle off");
}

void App::nextLoop() {
    loop_ = loop_ == Engine::Once ? Engine::All : loop_ == Engine::All ? Engine::One : Engine::Once;
    queueUp();
    say(loop_ == Engine::Once ? "Repeat off" : loop_ == Engine::All ? "Repeating the list" : "Repeating this track");
}

int App::rowOf(int track) const {
    if (!finding_) return track;
    const auto at = std::lower_bound(found_.begin(), found_.end(), track);
    return at != found_.end() && *at == track ? static_cast<int>(at - found_.begin()) : -1;
}

void App::selectRow(int row) {
    if (rows()) select(trackAt(std::clamp(row, 0, rows() - 1)));
}

void App::openFind() {
    if (list_.empty()) return;
    if (folded_ && !popped_.canvas) fold(false);
    typing_ = true;
    if (finding_) return;
    const int was = selected_;
    finding_ = true;
    words_.clear();
    findAgain();
    selected_ = from_ = current_ >= 0 ? current_ : was;
    reveal_ = true;
}

void App::closeFind() {
    if (found_.empty()) selected_ = from_;
    finding_ = typing_ = false;
    words_.clear();
    found_.clear();
    select(selected_);                           // the whole list again, still showing the one you were on
    dirty_ = true;
}

void App::findAgain() {
    found_ = find(list_, words_);
    scroll_ = 0;
    if (!found_.empty()) selected_ = found_.front();
    dirty_ = true;
}

void App::type(const std::string& s) {
    for (const char c : s) {
        if (words_.size() >= 200) break;
        if (static_cast<unsigned char>(c) >= 32 && c != 127) words_ += c;
        else if (!words_.empty() && words_.back() != ' ') words_ += ' ';           // a pasted line break
    }
    while (words_.size() >= 200 && (static_cast<unsigned char>(words_.back()) & 0x80)) words_.pop_back();   // no half letters
    findAgain();
}

// Letters are only asked for while the box wants them: on a phone or tablet that's what brings up the keyboard.
void App::listen() {
    for (const View* v : {&main_, &popped_}) {
        if (!v->canvas) continue;
        SDL_Window* w = v->canvas->window();
        if (typing_ && !SDL_TextInputActive(w)) SDL_StartTextInput(w);
        if (!typing_ && SDL_TextInputActive(w)) SDL_StopTextInput(w);
    }
}

void App::clearList() {
    if (list_.empty()) return;
    if (finding_) closeFind();
    keepForUndo();
    engine_->stop();
    now_ = {};
    list_.clear();
    listChanged();
    say("Cleared. Ctrl+Z puts it back");
}

void App::keepForUndo() {
    remember_ = true;                            // you're working on it now, so it's yours
    before_ = list_;
    canUndo_ = true;
}

void App::undo() {
    if (!canUndo_) { say("Nothing to undo"); return; }
    canUndo_ = false;
    before_.idsAfter(list_);
    list_ = std::move(before_);
    if (now_.id && list_.find(now_.id) < 0) { engine_->stop(); now_ = {}; }     // it belonged to the list that just left
    before_ = {};
    listChanged();
    say("Put back");
}

void App::clearRepeats() {
    if (!repeats_) { say("No song is listed twice in a row"); return; }
    keepForUndo();
    const unsigned on = selected_ < list_.size() ? list_.at(selected_).id : 0;
    const int n = list_.clearRepeats(now_.id);
    if (const int i = list_.find(on); i >= 0) selected_ = i;
    listChanged();
    say("Cleared " + std::to_string(n) + ". Ctrl+Z puts " + (n == 1 ? "it" : "them") + " back");
}

// Finds out, in the background, what each new track is called and how long it is.
void App::look() {
    if (measuring_) return;
    struct Job { unsigned id; std::string path; bool length; };
    std::vector<Job> todo;
    for (const Track& t : list_.tracks())
        if (t.id > measured_) todo.push_back({t.id, t.path, t.seconds <= 0});
    { std::lock_guard<std::mutex> l(soonLock_); if (todo.empty() && !soon_) return; }
    for (const Job& j : todo) measured_ = std::max(measured_, j.id);
    if (measurer_.joinable()) measurer_.join();
    measuring_ = true;
    measurer_ = std::thread([this, todo = std::move(todo)] {
        const auto tell = [this](Told what, Tell t) {
            SDL_Event e{};
            e.type = events_;
            e.user.code = what;
            e.user.data1 = new Tell(std::move(t));
            if (!SDL_PushEvent(&e)) delete static_cast<Tell*>(e.user.data1);
        };
        const auto read = [&](const Job& j) {
            const Tags g = readTags(j.path);
            Tell t;
            t.id = j.id;
            if (!g.empty()) { t.files = {g.title, g.artist, g.album}; tell(Tagged, t); }
            if (!j.length) return;
            std::string why;
            const auto d = openDecoder(j.path, why);
            if (d && d->format().frames) { t.seconds = static_cast<double>(d->format().frames) / d->format().rate; tell(Length, t); }
        };
        const auto readSoon = [&] {
            Job j{0, {}, false};
            { std::lock_guard<std::mutex> l(soonLock_); std::swap(j.id, soon_); j.path.swap(soonPath_); }
            if (j.id) read(j);
        };
        for (const Job& j : todo) {
            if (enough_) return;
            readSoon();
            read(j);
        }
        readSoon();
        measuring_ = false;
        tell(Looked, {});
    });
}

void App::addFiles(const std::vector<std::string>& paths, bool instead) {
    if (instead) { toAdd_.clear(); instead_ = true; }
    toAdd_.insert(toAdd_.end(), paths.begin(), paths.end());
    addNext();
}

void App::addNext() {
    if (adding_ || toAdd_.empty()) return;
    adding_ = true;
    note_ = "Looking for music...";              // until there's something better to say
    noteUntil_ = 0;
    dirty_ = true;
    adder_ = std::thread([this, paths = std::move(toAdd_), instead = instead_] {
        auto* t = new Tell;
        t->id = instead;
        t->list.stopWhen(&enough_);
        for (const auto& p : paths) if (!t->list.add(p) && t->text.empty()) t->text = fs::u8path(p).filename().u8string();
        SDL_Event e{};
        e.type = events_;
        e.user.code = Found;
        e.user.data1 = t;
        if (!SDL_PushEvent(&e)) delete t;
    });
    toAdd_.clear();
    instead_ = false;
}

void App::playAt(int i) {
    if (shuffle_ && i >= 0 && i < list_.size()) {    // slip it in next, so nothing still to come is passed over
        const unsigned id = list_.at(i).id;
        if (id != now_.id) {
            order_.erase(std::remove(order_.begin(), order_.end(), id), order_.end());
            const auto at = std::find(order_.begin(), order_.end(), now_.id);
            order_.insert(at == order_.end() ? order_.begin() : at + 1, id);
            queueUp();
        }
    }
    sound(i);
}

void App::playFirst() {
    playAt(shuffle_ ? std::uniform_int_distribution<int>(0, list_.size() - 1)(dice_) : 0);
}

void App::sound(int i) {
    if (i < 0 || i >= list_.size()) return;
    if (!sound_) { say("There's no sound device to play on"); return; }
    seekTo_ = -1;
    list_.at(i).trouble.clear();
    engine_->play(list_.at(i).id);
    if (silent_) { SDL_ResumeAudioStreamDevice(sound_); silent_ = false; }
    quietSince_ = 0;
    selected_ = i;
    dirty_ = true;
}

void App::playPause() {
    if (now_.state == Now::Stopped) { playAt(selected_); return; }
    const bool on = now_.state == Now::Paused;
    engine_->pause(!on);
    if (on && silent_) { SDL_ResumeAudioStreamDevice(sound_); silent_ = false; }
}

void App::step(int by) {
    if (current_ < 0) { select(selected_ + by); return; }
    int at = current_;
    if (shuffle_) at = static_cast<int>(std::find(order_.begin(), order_.end(), now_.id) - order_.begin());
    int to = at + by;
    if (loop_ == Engine::All) to = (to + list_.size()) % list_.size();
    if (by < 0 && (now_.seconds > 3 || to < 0)) { engine_->seek(0); return; }
    if (to >= list_.size()) return;
    const bool paused = now_.state == Now::Paused;
    sound(shuffle_ ? list_.find(order_[static_cast<size_t>(to)]) : to);
    if (paused) engine_->pause(true);
}

void App::select(int i) {
    selected_ = std::clamp(i, 0, std::max(0, list_.size() - 1));
    const View& v = popped_.canvas ? popped_ : main_;
    const float t = static_cast<float>(std::max(0, rowOf(selected_))) * kRow, h = v.list.h - 2;
    if (t < scroll_) scroll_ = t;
    else if (h > 0 && t + kRow > scroll_ + h) scroll_ = t + kRow - h;
    if (!list_.empty() && !list_.at(selected_).trouble.empty()) say("Won't play: " + list_.at(selected_).trouble);
}

void App::removeSelected() {
    if (list_.empty() || rowOf(selected_) < 0) return;
    keepForUndo();
    const bool playing = selected_ == current_ && now_.state == Now::Playing, was = selected_ == current_;
    const int i = selected_;
    list_.remove(i);
    if (was) { engine_->stop(); now_ = {}; }
    listChanged();
    if (playing && i < list_.size()) playAt(i);
}

void App::moveSelected(int by) {
    const int to = selected_ + by;
    if (finding_ || to < 0 || to >= list_.size()) return;
    canUndo_ = false;
    remember_ = true;
    list_.move(selected_, to);
    listChanged();
    select(to);
}

void App::setVolume(float v) {
    volume_ = std::clamp(v, 0.0f, 1.0f);
    engine_->setVolume(volume_);
    dirty_ = true;
}

void App::say(const std::string& s) {
    note_ = s;
    noteUntil_ = SDL_GetTicks() + 5000;
    dirty_ = true;
}

// Folded or popped out, the window is exactly as tall as what's left in it.
void App::fit() {
    Canvas& c = *main_.canvas;
    if ((!folded_ && !popped_.canvas) || (SDL_GetWindowFlags(c.window()) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN))) return;
    int w = 0, h = 0;
    SDL_GetWindowSize(c.window(), &w, &h);
    const int want = c.toWindow(headHeight(stepWanted(c.width())));
    if (std::abs(h - want) > 2) SDL_SetWindowSize(c.window(), w, want);
}

void App::fold(bool on) {
    Canvas& c = *main_.canvas;
    int w = 0, h = 0;
    SDL_GetWindowSize(c.window(), &w, &h);
    if (on && !folded_ && !popped_.canvas) tall_ = static_cast<int>(c.height());
    folded_ = on;
    if (on) fit();
    else SDL_SetWindowSize(c.window(), w, c.toWindow(std::max(static_cast<float>(tall_), headHeight(stepWanted(c.width())) + 140)));
    dirty_ = true;
}

void App::popOut(bool on) {
    if (on == static_cast<bool>(popped_.canvas)) return;
    held_ = None;
    heldIn_ = nullptr;
    if (on) {
        if (!folded_) tall_ = static_cast<int>(main_.canvas->height());
        auto c = std::make_unique<Canvas>("Playlist - kWomo", std::max(340, static_cast<int>(main_.canvas->width())), 360);
        if (!c->ok()) { say("Can't open another window"); return; }
        SDL_SetWindowMinimumSize(c->window(), c->toWindow(kLeast), c->toWindow(140));
        popped_.canvas = std::move(c);
        main_.list = {};
        SDL_ShowWindow(popped_.canvas->window());
        fit();
    } else {
        popped_.canvas.reset();
        popped_.hot.clear();
        popped_.list = {};
        fold(false);
    }
    dirty_ = true;
}

void App::askOpen(bool instead) {
    struct Ask { App* app; bool instead; };
    SDL_ShowOpenFileDialog([](void* user, const char* const* files, int) {
        const std::unique_ptr<Ask> ask(static_cast<Ask*>(user));
        if (!files || !*files) return;           // cancelled
        auto* t = new Tell;
        t->id = ask->instead;
        for (; *files; ++files) t->files.push_back(*files);
        SDL_Event e{};
        e.type = ask->app->events_;
        e.user.code = Opened;
        e.user.data1 = t;
        if (!SDL_PushEvent(&e)) delete t;
    }, new Ask{this, instead}, main_.canvas->window(), openKinds(), 2, nullptr, true);
}

void App::askSave() {
    if (list_.empty()) { say("There's nothing to save yet"); return; }
    SDL_ShowSaveFileDialog([](void* user, const char* const* files, int) {
        if (!files || !*files) return;
        auto* t = new Tell;
        t->text = *files;
        SDL_Event e{};
        e.type = static_cast<App*>(user)->events_;
        e.user.code = SaveAs;
        e.user.data1 = t;
        if (!SDL_PushEvent(&e)) delete t;
    }, this, main_.canvas->window(), kSaveKinds, 2, nullptr);
}

void App::saveTo(const std::string& path) {
    fs::path p = fs::u8path(path);
    const std::string e = p.extension().u8string();
    if (e != ".xspf" && e != ".m3u8" && e != ".m3u") p += ".xspf";
    say(list_.save(p.u8string()) ? "Saved " + p.filename().u8string() : "Couldn't save " + p.filename().u8string());
}

// ---------------------------------------------------------------- remembering

void App::loadSettings() {
    wide_ = 420;
    tall_ = 420;
    const std::string dir = home();
    if (dir.empty()) return;
    std::ifstream in(fs::u8path(dir + "settings"));
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        const double v = std::atof(line.c_str() + eq + 1);
        if (k == "volume") volume_ = static_cast<float>(std::clamp(v, 0.0, 1.0));
        if (k == "width") wide_ = static_cast<int>(std::clamp(v, static_cast<double>(kLeast), 4000.0));
        if (k == "height") tall_ = static_cast<int>(std::clamp(v, 120.0, 4000.0));
        if (k == "folded") folded_ = v != 0;
        if (k == "track") selected_ = static_cast<int>(v);
        if (k == "shuffle") shuffle_ = v != 0;
        if (k == "repeat") loop_ = v == 1 ? Engine::All : v == 2 ? Engine::One : Engine::Once;
    }
}

void App::saveSettings() {
    const std::string dir = home();
    if (dir.empty()) return;
    const bool alone = folded_ || popped_.canvas;
    std::ofstream out(fs::u8path(dir + "settings"));
    out << "volume=" << volume_ << "\nwidth=" << static_cast<int>(main_.canvas ? main_.canvas->width() : 420)
        << "\nheight=" << (alone || !main_.canvas ? tall_ : static_cast<int>(main_.canvas->height())) << "\nfolded=" << (folded_ ? 1 : 0)
        << "\ntrack=" << (!remember_ ? lastTrack_ : current_ >= 0 ? current_ : selected_)
        << "\nshuffle=" << (shuffle_ ? 1 : 0) << "\nrepeat=" << static_cast<int>(loop_) << '\n';
    if (remember_) list_.save(dir + "last.xspf");
}

} // namespace kwomo
