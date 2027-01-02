#include "App.h"
#include "Defaults.h"

#include "Find.h"
#include "Json.h"
#include "Modules.h"
#include "Tags.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

extern const unsigned char kWelcome[], kSkip[];  // Uncle Tallest. Made from assets/sounds when kWomo is built
extern const unsigned kWelcomeSize, kSkipSize;

namespace fs = std::filesystem;

namespace kwomo {
namespace {

constexpr int kEdition = 1;                      // of the welcome. One more for each new recording: everyone hears it once
constexpr float kWelcomeOneIn = 20, kSkipOneIn = 50;            // starts, and skips
constexpr float kHot = 4;                       // dB from the top, where the bars turn warm or red
constexpr float kPad = 8, kGap = 6, kRow = 26, kFoot = 28, kButton = 32, kSeek = 16, kBar = 12, kItem = 25, kMore = 20;
constexpr int kLeast = 190;                      // narrowest useful window

// The smaller the window, the less the display says.
struct Step { float width, height; };
constexpr Step kSteps[] = {{0, 36}, {270, 58}, {390, 78}, {510, 136}};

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

constexpr double kSkipFade = 0.8, kEndFade = 3;          // seconds

enum Told { Length, Trouble, End, Opened, SaveAs, Tagged, Looked, Found, Unshown, Passed };
struct Tell { unsigned id = 0; double seconds = 0; std::string text; std::vector<std::string> files; Playlist list; bool play = false; };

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

std::string settingsFile() { return defaults::userFile(defaults::Config, "settings", home()); }
std::string lastFile(const char* name) { return defaults::userFile(defaults::State, name, home()); }

// Its folder may not be there yet.
void makeRoom(const std::string& file) {
    std::error_code ec;
    fs::create_directories(fs::u8path(file).parent_path(), ec);
}

// A list or a folder takes the place of what's there; songs join it.
bool isWhole(const std::vector<std::string>& files) {
    return std::any_of(files.begin(), files.end(), [](const std::string& f) {
        std::error_code ec;
        const std::string e = plain(fs::u8path(f).extension().u8string());
        return e == ".xspf" || e == ".m3u" || e == ".m3u8" || fs::is_directory(fs::u8path(f), ec);
    });
}

// Where the system has a mimeapps.list to write to.
#if defined(SDL_PLATFORM_UNIX) && !defined(SDL_PLATFORM_APPLE) && !defined(SDL_PLATFORM_HAIKU)
constexpr bool kMimeApps = true;
#else
constexpr bool kMimeApps = false;
#endif

const SDL_DialogFileFilter* openKinds() {
    static const std::string all = [] { std::string s = "xspf;m3u;m3u8"; for (const auto& e : playableExtensions()) s += ";" + e; return s; }();
    static const SDL_DialogFileFilter kinds[] = {{"Music and playlists", all.c_str()}, {"All files", "*"}};
    return kinds;
}
const SDL_DialogFileFilter kSaveKinds[] = {{"XSPF playlist", "xspf"}, {"M3U playlist", "m3u8"}};

} // namespace

// Needles, dials and reels need room, so a skin that has them gets a taller display.
float App::displayHeight(int step) const {
    const float more = look_.gear == Look::Bars || step < 2 ? 0 : (step == 2 ? 98.0f : 84.0f) + (look_.gear == Look::Reels ? 24.0f : 0.0f);
    return kSteps[step].height + more;
}
float App::headHeight(int step) const { return kPad + displayHeight(step) + kGap + kSeek + kGap + kButton + kPad; }
int App::stepWanted(float w) const { return stepFor(w, 1e9f); }
int App::stepFor(float w, float h) const {
    // The taller display mustn't push the list out of a window that has one.
    const float list = look_.gear == Look::Bars || folded_ || popped_.canvas ? 0 : 130;
    int s = 0;
    for (int i = 1; i < 4; ++i) if (w >= kSteps[i].width && h >= headHeight(i) + (i > 1 ? list : 0) - 1) s = i;
    return s;
}

App::App() = default;

App::~App() {
    enough_ = true;
    if (adder_.joinable()) adder_.join();
    if (measurer_.joinable()) measurer_.join();
    if (shower_.joinable()) shower_.join();
    if (engine_) saveSettings();
    helpers_.clear();
    SDL_DestroyAudioStream(sound_);              // stops the sound card before the engine goes
    engine_.reset();
    hanging_.reset();
    keys_.canvas.reset();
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
    SDL_SetAppMetadata("kWomo", KWOMO_VERSION, "org.uncletallest.kwomo");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_ROLE, "music");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");          // or the click that brings a window forward does nothing else
#if defined(SDL_PLATFORM_UNIX) && !defined(SDL_PLATFORM_APPLE) && !defined(SDL_PLATFORM_HAIKU)
    // Left to itself, SDL picks XWayland on Wayland desktops that lack a feature only games need.
    if (SDL_getenv("WAYLAND_DISPLAY")) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "wayland,x11");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO)) { why = SDL_GetError(); return false; }
    events_ = SDL_RegisterEvents(1);
    loadSettings();
    wear(skin_);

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
    engine_->setFade(fade_ > 0 ? kSkipFade : 0, fade_ > 1 ? kEndFade : 0);
    const SDL_AudioSpec ours{SDL_AUDIO_F32, 2, rate};
    sound_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &ours, feed, engine_.get());
    if (!sound_) deaf = SDL_GetError();
    silent_ = true;                              // it opens paused

    main_.canvas = std::make_unique<Canvas>("kWomo", wide_, folded_ ? static_cast<int>(headHeight(stepWanted(static_cast<float>(wide_)))) : tall_);
    if (!main_.canvas->ok()) { why = SDL_GetError(); return false; }
    SDL_SetWindowMinimumSize(main_.canvas->window(), main_.canvas->toWindow(kLeast), main_.canvas->toWindow(headHeight(0)));
    if (placed_) {                               // back where it was, if there's still a screen there
        const SDL_Point middle{left_ + main_.canvas->toWindow(static_cast<float>(wide_)) / 2, top_ + 20};
        int n = 0;
        SDL_DisplayID* screens = SDL_GetDisplays(&n);
        for (int i = 0; i < n; ++i) {
            SDL_Rect r;
            if (SDL_GetDisplayBounds(screens[i], &r) && SDL_PointInRect(&middle, &r)) SDL_SetWindowPosition(main_.canvas->window(), left_, top_);
        }
        SDL_free(screens);
    }

    // One song opened from a file manager shouldn't wipe out the list you had. A whole list or folder takes its place.
    lastTrack_ = selected_;
    remember_ = files.empty();                   // and not before it has been read
    whole_ = isWhole(files);
    if (!files.empty()) {
        selected_ = 0;
        playFirst_ = true;
        addFiles(files);
    } else {                                     // opened by itself: put back the last list, ready but quiet
        const int at = selected_;
        std::error_code ec;
        for (const char* last : {"last.xspf", "last.m3u8"})      // before 0.2.1 it was an M3U8
            if (const std::string f = lastFile(last); fs::exists(fs::u8path(f), ec)) { list_.add(f); break; }
        selected_ = at;
        for (const Track& t : list_.tracks()) if (t.artist.empty() || t.seconds <= 0) break; else measured_ = t.id;
        listChanged();
    }
    for (const Module& m : modules()) if (!m.trouble.empty()) say("Didn't load " + m.name + ": " + m.trouble);
    if (!deaf.empty()) say("No sound: " + deaf);
    draw();
    SDL_ShowWindow(main_.canvas->window());
    const std::vector<ProgramInfo> there = wanted_.empty() ? std::vector<ProgramInfo>() : findPrograms();
    const ProgramInfo* ask = nullptr;
    for (const auto& w : wanted_) {
        const auto p = std::find_if(there.begin(), there.end(), [&](const ProgramInfo& i) { return i.id == w.id; });
        if (p != there.end() && !p->told().empty() && agreed_[w.id] != p->told()) { say(p->name + " is off"); ask = &*p; }
        else turnOn(w.id, w.wide, w.tall);
    }
    wanted_.clear();
    if (ask) askFirst(main_, kPad, kPad, *ask);
    else askDefault();
    // The first time, and now and then after that. Never when you came to play something.
    if (files.empty() && (welcomed_ >= kEdition ? lucky(kWelcomeOneIn) : uncle_ > 0) && speak(kWelcome, kWelcomeSize)) welcomed_ = kEdition;
    return true;
}

void App::run() {
    Uint64 fitAt = 0;
    while (!quit_) {
        const Uint64 t = SDL_GetTicks();
        // Wake only when something will look different. Paused, kWomo sleeps until you touch it.
        int wait = -1;
        const bool seen = !(SDL_GetWindowFlags(main_.canvas->window()) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN));
        const bool needles = look_.gear == Look::Needles || look_.gear == Look::Reels;
        const bool meters = stepFor(main_.canvas->width(), main_.canvas->height()) >= (look_.gear == Look::Bars ? 3 : 2);
        const bool falling = now_.peak[0] > 0.004f || now_.peak[1] > 0.004f || now_.needle[0] > 0.01f || now_.needle[1] > 0.01f;
        if (now_.state == Now::Playing || now_.spoken) wait = seen ? (meters ? needles ? 16 : 33 : 200) : 1000;
        else if (meters && seen && falling && !silent_) wait = needles ? 16 : 33;
        else if (!silent_) wait = 200;
        if (noteUntil_) wait = std::min<int>(wait < 0 ? 5000 : wait, static_cast<int>(noteUntil_ > t ? noteUntil_ - t + 1 : 1));
        if (fitAt) wait = std::min<int>(wait < 0 ? 200 : wait, 100);

        if (!helpers_.empty()) wait = std::min<int>(wait < 0 ? 250 : wait, t < lively_ ? 40 : 250);
        for (const auto& h : helpers_) if (h->gliding) wait = std::min(wait, 16);
        if (hanging_) wait = std::min<int>(wait < 0 ? 30 : wait, 30);

        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, wait)) {
            do {
                if (e.type == SDL_EVENT_WINDOW_RESIZED && e.window.windowID == main_.canvas->id()) fitAt = SDL_GetTicks() + 250;
                handle(e);
            } while (!quit_ && SDL_PollEvent(&e));
        }
        if (quit_) break;
        // X11 says nothing about a press on another program while a menu is open, so look.
        if (hanging_ && !std::strcmp(SDL_GetCurrentVideoDriver(), "x11")) {
            if (!SDL_GetGlobalMouseState(nullptr, nullptr)) menu_.settled = true;      // the press that opened it is over
            else if (menu_.settled && !menu_.stays && !SDL_GetMouseFocus()) closeMenu();
        }
        const Uint64 after = SDL_GetTicks();
        if (fitAt && after >= fitAt) { fitAt = 0; fit(); }
        if (noteUntil_ && after >= noteUntil_) { noteUntil_ = 0; note_.clear(); dirty_ = true; }

        const Now was = now_;
        engine_->setZero(look_.zero);
        engine_->setOnBeat(onBeat_);
        now_ = engine_->now();
        if (now_.spoken != was.spoken) dirty_ = true;
        if (now_.id != was.id || now_.state != was.state) {
            current_ = now_.id ? list_.find(now_.id) : -1;
            if (now_.id != was.id) moved();
            if (current_ >= 0 && now_.id != was.id) {
                reveal_ = true;
                { std::lock_guard<std::mutex> l(soonLock_); soon_ = now_.id; soonPath_ = list_.at(current_).path; }
                look();
            }
            SDL_SetWindowTitle(main_.canvas->window(), current_ >= 0 ? (list_.at(current_).label() + " - kWomo").c_str() : "kWomo");
            dirty_ = true;
        }
        if (now_.state == Now::Playing || now_.spoken) quietSince_ = 0;
        else if (!silent_) {                     // let the sound card rest once the last of it has faded and the meters are down
            if (!quietSince_) quietSince_ = after;
            else if (after - quietSince_ > 400 && (!falling || after - quietSince_ > 3000)) { SDL_PauseAudioStreamDevice(sound_); silent_ = true; }
        }
        helpersHear();
        const bool turned = helpersSpeak();
        if (dirty_ || turned || (seen && (now_.state == Now::Playing || now_.spoken || falling))) draw();
    }
}

// ---------------------------------------------------------------- drawing

void App::draw() {
    const bool all = dirty_;
    dirty_ = false;
    drawMain();
    for (const auto& h : helpers_) if (h->view.canvas && (all || h->gliding || h->lit != litLine(*h))) drawHelper(*h);
    if (popped_.canvas) {
        Canvas& c = *popped_.canvas;
        popped_.hot.clear();
        c.begin(look_.back);
        drawList(popped_, {kPad, kPad, c.width() - 2 * kPad, c.height() - 2 * kPad});
        if (menu_.on == &popped_ && !hanging_) drawMenu(c, menu_.box);
        c.end();
    }
    if (keys_.canvas && all) drawPage();
    if (hanging_ && all) {
        hanging_->begin(look_.panel);
        drawMenu(*hanging_, {0, 0, hanging_->width(), hanging_->height()});
        hanging_->end();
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
    const float display = alone ? std::max(displayHeight(detail), c.height() - headHeight(detail) + displayHeight(detail)) : displayHeight(detail);
    drawDisplay(c, {kPad, y, w, display}, detail);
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
    if (menu_.on == &main_ && !hanging_) drawMenu(c, menu_.box);
    c.end();
}

// What the bars show. Peaks touch the top all the time in anything mastered lately, so they'd say nothing: this is how loud it sounds.
float App::decibels(int channel) const { return 20 * std::log10(std::max(1e-5f, now_.level[static_cast<size_t>(channel)])); }

// Even steps of voltage, as on a real one, which is why the numbers crowd together on the left.
void App::drawDial(Canvas& c, Box b, int channel) {
    c.clip(b);
    const float cx = b.x + b.w / 2, sweep = 0.75f, r = (b.w / 2 - 24) / std::sin(sweep), arc = b.y + 27, py = arc + r;
    c.glow(b, cx, b.y + b.h, look_.dial, look_.dialEdge);
    const auto angle = [&](float volts) { return (std::clamp(volts / 1.4125f, 0.0f, 1.06f) * 2 - 1) * sweep; };    // the right end is +3
    const auto spot = [&](float a, float at) { return SDL_FPoint{cx + std::sin(a) * at, py - std::cos(a) * at}; };
    const auto curve = [&](float from, float to, float at, float thick, SDL_Color k) {
        const int n = 20;
        for (int i = 0; i < n; ++i) {
            const SDL_FPoint p = spot(from + (to - from) * static_cast<float>(i) / n, at), q = spot(from + (to - from) * static_cast<float>(i + 1) / n, at);
            c.line(p.x, p.y, q.x, q.y, thick, k);
        }
    };
    curve(-sweep, angle(1), r, 1.5f, look_.ink);
    curve(angle(1), sweep, r + 1.5f, 4.5f, look_.red);
    const bool roomy = b.w > 200;
    for (const int db : {-20, -10, -7, -5, -3, -2, -1, 0, 1, 2, 3}) {
        const float a = angle(std::pow(10.0f, static_cast<float>(db) / 20));
        const bool named = db == -20 || db == -10 || db == -5 || db == 0 || db == 3 || (roomy && (db == -7 || db == -3));
        const SDL_FPoint p = spot(a, r), q = spot(a, r + (named ? 7 : 4.5f)), t = spot(a, r + 14);
        const SDL_Color k = db > 0 ? look_.red : look_.ink;
        c.line(p.x, p.y, q.x, q.y, named ? 1.5f : 1, k);
        if (named) c.text(std::to_string(std::abs(db)), {t.x - 14, t.y - 7, 28, 14}, 10.5f, k, Face::Sans, Canvas::Centre);
    }
    c.text("VU", {cx - 20, b.y + b.h * 0.6f - 8, 40, 16}, roomy ? 15 : 13, look_.ink, Face::Sans, Canvas::Centre);
    c.text(channel ? "R" : "L", {b.x + 8, b.y + b.h - 20, 16, 14}, 12, look_.ink);
    const size_t ch = static_cast<size_t>(channel);
    c.dot(b.x + b.w - 14, b.y + b.h - 13, 3.5f, now_.clipped[ch] ? look_.red : look_.dialEdge);
    const SDL_FPoint tip = spot(angle(now_.needle[ch]), r + 5), root = spot(angle(now_.needle[ch]), 0);
    c.line(root.x, root.y, tip.x, tip.y, 1.6f, look_.needle);
    c.unclip();
    c.frame(b, look_.line);
}

// The pointer is where you are in the song. Drag it to tune to another part.
void App::drawTuner(Canvas& c, Box b) {
    c.glow(b, b.x + b.w / 2, b.y + b.h * 0.42f, look_.dial, look_.dialEdge);
    const float left = b.x + 48, wide = b.w - 48 - 24, fm = b.y + 20, rule = b.y + b.h * 0.5f, under = rule + 16;
    c.text("FM", {b.x + 8, fm - 8, 24, 16}, 12, look_.red);
    const bool roomy = wide > 400;
    for (int m = 88; m <= 108; ++m) {
        const float x = left + wide * static_cast<float>(m - 88) / 20;
        const bool named = m % (roomy ? 2 : 4) == 0;
        c.line(x, rule - (named ? 11 : m % 2 ? 5 : 8), x, rule - 1, named ? 1.5f : 1, look_.ink);
        if (named) c.text(std::to_string(m), {x - 16, fm - 8, 32, 16}, roomy ? 14 : 13, look_.ink, Face::Sans, Canvas::Centre);
    }
    c.fill({left, rule, wide, 1.5f}, look_.ink);
    if (now_.length > 0) {                       // and the song's own scale below
        double every = 15;
        for (const double e : {30.0, 60.0, 120.0, 300.0, 600.0, 1800.0, 3600.0, 7200.0}) if (now_.length / every > (roomy ? 9 : 6)) every = e;
        for (double t = 0; t <= now_.length; t += every) {
            const float x = left + wide * static_cast<float>(t / now_.length);
            c.line(x, rule + 2, x, rule + 8, 1, look_.red);
            if (t > 0 && x > b.x + b.w - 20) break;
            c.text(clock(t), {x - 24, under - 7, 48, 14}, 11, look_.red, Face::Sans, Canvas::Centre);
        }
    }
    const float y = b.y + b.h - 13, db = std::max(decibels(0), decibels(1));
    c.text("Signal", {b.x + 8, y - 7, 44, 14}, 11, look_.ink);
    for (int i = 0; i < 10; ++i) c.fill({b.x + 52 + static_cast<float>(i) * 9, y - 3, 7, 7}, db > -36 + static_cast<float>(i) * 3.6f ? look_.lit : look_.dark);
    const bool on = now_.id && now_.state == Now::Playing;
    c.text("Tuned", {b.x + b.w - 68, y - 7, 44, 14}, 11, look_.ink, Face::Sans, Canvas::Right);
    c.dot(b.x + b.w - 14, y, 3.5f, on ? look_.warm : look_.dark);
    if (now_.length > 0) {
        const float at = seekTo_ >= 0 ? seekTo_ : static_cast<float>(std::clamp(now_.seconds / now_.length, 0.0, 1.0)), x = left + wide * at;
        c.line(x, b.y + 5, x, under - 8, 2.5f, look_.needle);
        main_.hot.push_back({Hot::Slider, {left - 5, b.y, wide + 10, b.h}, Tune, {}, [this](float f) { if (now_.length > 0) seekTo_ = f; }, -1});
    }
    c.frame(b, look_.line);
}

// A column of lamps, quiet at the bottom.
void App::ladder(Canvas& c, Box b, int channel) {
    const float db = decibels(channel);
    const int n = 12;
    const float h = (b.h - 14) / n;
    for (int i = 0; i < n; ++i) {
        const bool on = db > -36 + static_cast<float>(i) * 3.3f, hot = i >= n - 2;
        c.fill({b.x, b.y + b.h - 14 - static_cast<float>(i + 1) * h, b.w, h - 2}, on ? hot ? look_.warm : look_.lit : look_.dark);
    }
    c.text(channel ? "R" : "L", {b.x - 6, b.y + b.h - 13, b.w + 12, 13}, 11, look_.lit, Face::Mono, Canvas::Centre);
}

double App::heard() const {
    return !now_.id ? 0 : seekTo_ >= 0 ? static_cast<double>(seekTo_) * now_.length : now_.seconds;
}

namespace {

// A reel of tape, in centimetres and seconds. The tape moves at the real speed, so the emptier reel turns faster, and by the end
// of the song it has all gone across.
struct Tape {
    double hub, full, speed, whole;
    double thick() const { return (full * full - hub * hub) / (speed * whole); }
    double radius(double t) const { return std::sqrt(hub * hub + thick() * speed * t); }      // with this much of the song on it
    double turned(double t) const { return 2 / thick() * (radius(t) - hub); }                  // to wind that much on
    // How far round it is, and how full from 0 to 1. Side 0 gives the tape out, side 1 takes it up.
    float angle(int side, double at) const { return static_cast<float>(std::fmod(-(side ? turned(at) : turned(whole) - turned(whole - at)), 6.283185307)); }
    float fullness(int side, double at) const { return static_cast<float>((radius(side ? at : whole - at) - hub) / (full - hub)); }
};

} // namespace

// What shows through the window of a cassette.
void App::drawHubs(Canvas& c, Box window, SDL_Color wheel) {
    c.fill(window, look_.glass);
    const float cy = window.y + window.h / 2, full = window.h / 2 - 1, hub = full * 0.46f;
    const Tape tape{1.1, 2.4, 4.76, std::max(1.0, now_.length)};
    const double at = std::clamp(heard(), 0.0, tape.whole);
    c.clip(window);
    for (const int side : {0, 1}) {
        const float cx = window.x + window.w * (side ? 0.77f : 0.23f), a = tape.angle(side, at);
        c.dot(cx, cy, hub + (full * 1.35f - hub) * tape.fullness(side, at), look_.needle);
        c.dot(cx, cy, hub, wheel);
        c.dot(cx, cy, hub * 0.62f, look_.glass);
        for (int i = 0; i < 6; ++i) {
            const float t = a + static_cast<float>(i) * 1.0471976f, s = std::sin(t), o = std::cos(t);
            c.line(cx + o * hub * 0.36f, cy + s * hub * 0.36f, cx + o * hub * 0.7f, cy + s * hub * 0.7f, hub * 0.2f, wheel);
        }
    }
    c.unclip();
}

void App::drawCassette(Canvas& c, Box b) {
    const float w = std::min(b.w - 80, b.h * 2.5f), x = b.x + (b.w - w) / 2;
    ladder(c, {b.x + (x - b.x) / 2 - 8, b.y, 16, b.h}, 0);
    ladder(c, {x + w + (b.x + b.w - x - w) / 2 - 8, b.y, 16, b.h}, 1);
    const Box shell{x, b.y, w, b.h}, label{x + 10, b.y + 7, w - 20, b.h - 26};
    c.fill(shell, look_.dialEdge);
    c.fill(label, look_.dial);
    c.fill({label.x, label.y + 17, label.w, 3}, look_.red);
    c.text("A", {label.x + 6, label.y, 14, 17}, 13, look_.ink);
    char count[16];
    std::snprintf(count, sizeof count, "%03d", static_cast<int>(heard() * 0.55) % 1000);
    c.text(count, {label.x, label.y, label.w - 6, 17}, 13, look_.ink, Face::Mono, Canvas::Right);
    drawHubs(c, {label.x + label.w * 0.12f, label.y + 24, label.w * 0.76f, label.h - 28}, look_.dial);
    const float foot = b.y + b.h - 10;           // the opening the heads go in, and its holes
    for (const float at2 : {0.3f, 0.42f, 0.58f, 0.7f}) c.dot(x + w * at2, foot, 2.5f, look_.glass);
    for (const float px : {x + 5, x + w - 5}) for (const float py : {b.y + 5, b.y + b.h - 5}) c.dot(px, py, 1.6f, look_.line);
    c.frame(shell, look_.line);
}

// Ten-inch reels at 19 cm a second. The tape shows through the openings in the metal.
void App::drawReels(Canvas& c, Box b) {
    const float big = b.h / 2, cy = b.y + big, left = b.x + big, right = b.x + b.w - big, middle = b.x + b.w / 2;
    const Tape tape{4.4, 12.4, 19, std::max(1.0, now_.length)};
    const double at = std::clamp(heard(), 0.0, tape.whole);
    const float foot = b.y + b.h - 11, from = b.x + 2 * big + 10, wide = b.w - 4 * big - 20;
    // The tape: off the bottom of one reel, across the heads, and up to the other.
    const float packs[2] = {big * (0.36f + 0.5f * tape.fullness(0, at)), big * (0.36f + 0.5f * tape.fullness(1, at))};
    const float rollers[2] = {left + big + 4, right - big - 4};
    c.line(left + packs[0] * 0.5f, cy + packs[0] * 0.87f, rollers[0], foot + 5, 1.5f, look_.needle);
    c.line(rollers[0], foot + 5, rollers[1], foot + 5, 1.5f, look_.needle);
    c.line(rollers[1], foot + 5, right - packs[1] * 0.5f, cy + packs[1] * 0.87f, 1.5f, look_.needle);
    for (const float x : rollers) c.dot(x, foot + 2, 3.5f, look_.accent);
    for (const int side : {0, 1}) {
        const float cx = side ? right : left, a = tape.angle(side, at);
        c.dot(cx, cy, big - 1, look_.accent);
        c.ring(cx, cy, big - 3, big - 1.5f, 0, 6.2831853f, look_.line);
        for (int i = 0; i < 3; ++i) {
            const float s = a + static_cast<float>(i) * 2.0943951f, e = s + 1.35f, in = big * 0.36f, out = big * 0.86f, pack = std::clamp(packs[side], in, out);
            c.ring(cx, cy, in, out, s, e, look_.glass);
            c.ring(cx, cy, in, pack, s, e, look_.needle);
        }
        c.dot(cx, cy, big * 0.17f, look_.line);
        c.dot(cx, cy, big * 0.1f, look_.accent);
        for (int i = 0; i < 3; ++i) {
            const float t = a - 0.37f + static_cast<float>(i) * 2.0943951f;
            c.line(cx, cy, cx + std::sin(t) * big * 0.17f, cy - std::cos(t) * big * 0.17f, 2, look_.accent);
        }
    }
    c.fill({middle - 26, foot - 6, 52, 14}, look_.panel);
    c.frame({middle - 26, foot - 6, 52, 14}, look_.line);
    for (const float x : {-14.0f, 0.0f, 14.0f}) c.fill({middle + x - 3, foot - 3, 6, 8}, look_.accent);
    if (wide >= 260) {
        const float w = (wide - 8) / 2;
        for (int ch = 0; ch < 2; ++ch) drawDial(c, {from + static_cast<float>(ch) * (w + 8), b.y + 2, w, b.h - 30}, ch);
    } else if (wide > 40) for (int ch = 0; ch < 2; ++ch) {
        const float x = from + wide / 2 + (ch ? 8.0f : -24.0f);
        ladder(c, {x, b.y + 4, 16, b.h - 30}, ch);
    }
}

// The cones jump a little with the music.
void App::drawBoombox(Canvas& c, Box b) {
    const float big = b.h / 2, from = b.x + 2 * big + 12, wide = b.w - 4 * big - 24;
    for (int ch = 0; ch < 2; ++ch) {
        const float cx = ch ? b.x + b.w - big : b.x + big, cy = b.y + big, loud = std::min(1.0f, now_.level[static_cast<size_t>(ch)]);
        c.dot(cx, cy, big - 1, look_.dialEdge);
        c.dot(cx, cy, big - 5, look_.glass);
        c.dot(cx, cy, big * (0.76f + 0.05f * loud), look_.dial);
        for (const float r : {0.64f, 0.52f, 0.4f}) c.ring(cx, cy, big * (r + 0.05f * loud) - 0.6f, big * (r + 0.05f * loud) + 0.6f, 0, 6.2831853f, look_.glass);
        c.dot(cx, cy, big * (0.24f + 0.06f * loud), look_.dialEdge);
        for (int i = 0; i < 8; ++i) {
            const float t = static_cast<float>(i) * 0.7853982f + 0.39f;
            c.dot(cx + std::sin(t) * (big - 3), cy - std::cos(t) * (big - 3), 1.1f, look_.glass);
        }
    }
    const int lights = wide > 260 ? 24 : 14;
    for (int ch = 0; ch < 2; ++ch) {
        const float y = b.y + 3 + static_cast<float>(ch) * 13, w = (wide - 16) / static_cast<float>(lights);
        const float db = decibels(ch);
        c.text(ch ? "R" : "L", {from, y - 2, 12, 12}, 11, look_.ink, Face::Mono);
        for (int i = 0; i < lights; ++i) {
            const float at = static_cast<float>(i) / static_cast<float>(lights);
            const SDL_Color k = at >= 1 - kHot / 40 ? look_.red : at >= 0.6f ? look_.warm : look_.lit;
            c.fill({from + 16 + static_cast<float>(i) * w, y, w - 2, 8}, db > -40 * (1 - at) ? k : look_.dark);
        }
    }
    const Box door{from, b.y + 32, wide, b.h - 33};
    c.fill(door, look_.dialEdge);
    c.frame(door, look_.line);
    drawHubs(c, {door.x + 6, door.y + 6, door.w - 12, door.h - 12}, look_.ink);
}

namespace {

// Seven-segment digits, with the segments that are off just showing.
float digitsWide(const std::string& s, float h) {
    float w = 0;
    for (const char k : s) w += h * (k == ':' ? 0.3f : 0.72f);
    return w;
}

void drawDigits(Canvas& c, const std::string& s, float x, float y, float h, SDL_Color on, SDL_Color off) {
    static const int lit[] = {0x77, 0x24, 0x5D, 0x6D, 0x2E, 0x6B, 0x7B, 0x25, 0x7F, 0x6F};      // top, left, right, middle, left, right, bottom
    const float w = h * 0.5f, t = h * 0.12f, g = t * 0.62f;
    const auto lean = [&](float py) { return (y + h - py) * 0.09f; };
    const auto bar = [&](float x1, float y1, float x2, float y2, bool is) { c.line(x1 + lean(y1), y1, x2 + lean(y2), y2, t, is ? on : off); };
    for (const char k : s) {
        if (k == ':') {
            for (const float py : {y + h * 0.3f, y + h * 0.7f}) c.dot(x + h * 0.1f + lean(py), py, t * 0.62f, on);
            x += h * 0.3f;
            continue;
        }
        const int m = k >= '0' && k <= '9' ? lit[k - '0'] : k == '-' ? 0x08 : 0;
        const float top = y + t / 2, mid = y + h / 2, low = y + h - t / 2;
        // The top and bottom run the full width; the sides fit between them, with a hair of space.
        bar(x - t * 0.4f, top, x + w + t * 0.4f, top, m & 0x01);
        bar(x, top + g, x, mid - t * 0.12f, m & 0x02);
        bar(x + w, top + g, x + w, mid - t * 0.12f, m & 0x04);
        bar(x + g, mid, x + w - g, mid, m & 0x08);
        bar(x, mid + t * 0.12f, x, low - g, m & 0x10);
        bar(x + w, mid + t * 0.12f, x + w, low - g, m & 0x20);
        bar(x - t * 0.4f, low, x + w + t * 0.4f, low, m & 0x40);
        x += h * 0.72f;
    }
}

} // namespace

// The numbers on the right are the tracks. One goes dark once it has been played, and pressing one plays it.
void App::drawDisc(Canvas& c, Box b) {
    const bool roomy = b.w > 450;
    const float grid = roomy ? 230 : 140, left = b.w - grid - 16;
    const std::string track = std::to_string(now_.id && current_ >= 0 ? current_ + 1 : 0), time = clock(heard());
    const std::string two = track.size() < 2 ? "0" + track : track;
    const float gap = roomy ? 26 : 14;
    const float h = std::min(b.h - 26, (left - gap) / (digitsWide(two, 1) + digitsWide(time, 1)));
    const float y = b.y + 18 + (b.h - 22 - h) / 2, tw = digitsWide(two, h);
    c.text("Track", {b.x, y - 19, 60, 14}, 11, look_.lit);
    c.text("Time", {b.x + tw + gap, y - 19, 60, 14}, 11, look_.lit);
    drawDigits(c, two, b.x + 3, y, h, look_.lit, look_.dark);
    drawDigits(c, time, b.x + tw + gap, y, h, look_.lit, look_.dark);

    const int size = list_.size(), page = std::max(0, current_ >= 0 ? current_ : selected_) / 20 * 20;
    const auto here = std::find(plays_.begin(), plays_.end(), now_.id);
    const float w = grid / 5, tall = b.h / 4;
    for (int i = 0; i < 20; ++i) {
        const int n = page + i;
        const Box cell{b.x + b.w - grid + static_cast<float>(i % 5) * w, b.y + static_cast<float>(i / 5) * tall, w, tall};
        const Box key{cell.x + 1.5f, cell.y + 1.5f, w - 3, tall - 3};
        const bool there = n < size, on = there && n == current_;
        const bool played = there && !on && now_.id && here != plays_.end() && std::find(plays_.begin(), here, list_.at(n).id) != here;
        std::string label = std::to_string(n + 1);
        if (c.textWidth(label, 13, Face::Sans) > key.w - 2) label = label.substr(label.size() - 2);
        if (on) c.fill(key, look_.lit);
        else if (there && key.has(main_.mx, main_.my)) c.frame(key, look_.unlit);
        c.text(label, key, 13, on ? look_.glass : there && !played ? look_.lit : look_.unlit, Face::Sans, Canvas::Centre);
        if (there) main_.hot.push_back({Hot::Button, key, Number + i, [this, id = list_.at(n).id] { mark(list_.find(id), false, false); playAt(list_.find(id)); }, {}, -1});
    }
}

// A little gray screen. The arrows march along while it plays.
void App::drawPocket(Canvas& c, Box b) {
    const std::string time = clock(heard());
    const float side = b.w > 450 ? 200 : 104, h = std::min(b.h - 24, (b.w - side - 24) / digitsWide(time, 1)), wide = digitsWide(time, h);
    drawDigits(c, time, b.x + b.w - wide - 2, b.y + 2, h, look_.lit, look_.dark);
    const bool on = now_.id && now_.state == Now::Playing;
    const int step = on ? static_cast<int>(now_.seconds * 3) % 4 : 0;
    const float x = b.x + 2, w = std::min(side, b.w - wide - 30);
    for (int i = 0; i < 4; ++i) {
        const float ax = x + 5 + static_cast<float>(i) * 17, ay = b.y + 13;
        const SDL_Color k = on && i == step ? look_.lit : look_.dark;
        c.line(ax, ay - 6, ax + 7, ay, 3, k);
        c.line(ax + 7, ay, ax, ay + 6, 3, k);
    }
    for (int ch = 0; ch < 2; ++ch) {             // level, in blocks that grow
        const float y = b.y + (h > 70 ? 36 : 32) + static_cast<float>(ch) * 20, db = decibels(ch);
        const int n = w > 150 ? 16 : 9;
        const float each = (w - 16) / static_cast<float>(n);
        c.text(ch ? "R" : "L", {x, y, 14, 14}, 11, look_.lit, Face::Mono);
        for (int i = 0; i < n; ++i) {
            const float at = static_cast<float>(i) / static_cast<float>(n), tall = 5 + 9 * at;
            c.fill({x + 16 + static_cast<float>(i) * each, y + 14 - tall, each - 2, tall}, db > -40 * (1 - at) ? look_.lit : look_.dark);
        }
    }
    const int parts = b.w > 450 ? 48 : 28;       // and how far through the song it is
    const float each = b.w / static_cast<float>(parts), y = b.y + b.h - 12;
    const double done = now_.length > 0 ? heard() / now_.length : 0;
    for (int i = 0; i < parts; ++i) c.fill({b.x + static_cast<float>(i) * each, y, each - 2, 8}, now_.id && static_cast<double>(i) < done * parts ? look_.lit : look_.dark);
}

void App::drawDisplay(Canvas& c, Box b, int step) {
    c.fill(b, look_.glass);
    c.frame(b, look_.line);
    const Box in{b.x + 10, b.y + 7, b.w - 20, b.h - 14};
    const bool some = now_.id != 0 && current_ >= 0;
    const bool hidden = folded_ || popped_.canvas;
    const std::string title = hidden && !note_.empty() ? note_ : some ? list_.at(current_).label() : now_.spoken ? "Uncle Tallest" : list_.empty() ? "Drop some music here" : "kWomo";
    const float big = step == 3 ? 24 : 17, top = step == 3 ? 30 : 22;
    const bool digits = step >= 2 && (look_.gear == Look::Disc || look_.gear == Look::Pocket);     // those show the time their own way
    const std::string time = some && !digits ? clock(seekTo_ >= 0 ? static_cast<double>(seekTo_) * now_.length : now_.seconds) : "";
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
    const bool dials = look_.gear != Look::Bars;
    if (step == 2 && !dials) return;

    y += 24;
    const int lights = dials ? 0 : 32;
    if (dials) {
        const float room = in.y + in.h - y - (step == 3 ? 20 : -2), h = std::max(40.0f, room), gap = 10, w = std::min((in.w - gap) / 2, h * 2.6f);
        if (look_.gear == Look::Tuner) drawTuner(c, {in.x, y, in.w, h});
        else if (look_.gear == Look::Cassette) drawCassette(c, {in.x, y, in.w, h});
        else if (look_.gear == Look::Reels) drawReels(c, {in.x, y, in.w, h});
        else if (look_.gear == Look::Boombox) drawBoombox(c, {in.x, y, in.w, h});
        else if (look_.gear == Look::Disc) drawDisc(c, {in.x, y, in.w, h});
        else if (look_.gear == Look::Pocket) drawPocket(c, {in.x, y, in.w, h});
        else for (int ch = 0; ch < 2; ++ch) drawDial(c, {in.x + (in.w - 2 * w - gap) / 2 + static_cast<float>(ch) * (w + gap), y, w, h}, ch);
        if (step == 2) return;
        y += h;
    } else
    for (int ch = 0; ch < 2; ++ch, y += 14) {
        c.text(ch ? "R" : "L", {in.x, y, 14, 10}, 12, look_.lit, Face::Mono);
        const float db = decibels(ch);
        const int on = static_cast<int>(std::lround(std::clamp((db + 48) / 48, 0.0f, 1.0f) * lights));
        const float w = (in.w - 18) / lights;
        for (int i = 0; i < lights; ++i)
            c.fill({in.x + 18 + static_cast<float>(i) * w, y + 1, w - 2, 8}, i >= on ? look_.dark : static_cast<float>(i) >= lights * (1 - kHot / 48) ? look_.warm : look_.lit);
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
        const bool on = i == current_, marked = marked_.count(t.id);
        if (on) c.fill(r, look_.accent);
        else if (marked) c.fill(r, look_.line);
        if (on && marked) c.fill({r.x, r.y, 4, r.h}, look_.text);
        if (i == selected_) c.frame(r, on ? look_.text : look_.accent, 1);
        const SDL_Color ink = on ? look_.onAccent : t.trouble.empty() ? look_.text : look_.soft;
        const bool waiting = !upNext_.empty() && !on && std::find(upNext_.begin(), upNext_.end(), t.id) != upNext_.end();
        const std::string len = waiting ? "next" : t.trouble == kMissing ? "missing" : !t.trouble.empty() ? "won't play" : t.seconds > 0 ? clock(t.seconds) : "";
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
    if (foot.empty() && marked_.size() > 1) {
        double s = 0;
        for (const Track& t : list_.tracks()) if (marked_.count(t.id)) s += t.seconds;
        foot = std::to_string(marked_.size()) + " selected";
        if (const std::string more = ", " + lengthOf(s); s > 0 && c.textWidth(foot + more, 13, Face::Sans) < right - x - 6) foot += more;
    }
    if (foot.empty() && !list_.empty()) {
        foot = std::to_string(list_.size()) + (list_.size() == 1 ? " track" : " tracks");
        const std::string more = list_.seconds() > 0 ? ", " + lengthOf(list_.seconds()) + (measuring_ ? " so far" : "") : "";
        if (c.textWidth(foot + more, 13, Face::Sans) < right - x - 6) foot += more;
    }
    c.text(foot, {x + 4, y, right - x - 4, kFoot}, 13, look_.soft, Face::Sans, Canvas::Centre);
}

void App::drawMenu(Canvas& c, Box b) {
    c.fill(b, look_.panel);
    const int all = static_cast<int>(menu_.items.size());
    const bool more = menu_.shown < all;
    for (int i = 0; i < menu_.shown; ++i) {
        const Box r{b.x + 1, b.y + 1 + static_cast<float>(i) * kItem, b.w - 2 - (more ? kMore : 0), kItem};
        const int item = menu_.first + i;
        const bool lit = item == menu_.lit;
        if (lit) c.fill(r, look_.accent);
        const Menu::Item& it = menu_.items[static_cast<size_t>(item)];
        if (it.slide) {
            const float left = r.x + 10, wide = r.w - 20, y = r.y + r.h / 2, knob = left + 5 + it.at * (wide - 10);
            c.fill({left, y - 2, wide, 4}, lit ? look_.onAccent : look_.line);
            if (!lit) c.fill({left, y - 2, knob - left, 4}, look_.accent);
            c.fill({knob - 5, y - 7, 10, 14}, lit ? look_.onAccent : look_.text);
        } else c.text(it.label, {r.x + 10, r.y, r.w - 20, r.h}, 14, lit ? look_.onAccent : it.press ? look_.text : look_.soft);
    }
    if (more) {                                  // there's more than fits: an arrow at each end that has some, and how far along this is
        const Box side{b.x + b.w - 1 - kMore, b.y + 1, kMore, b.h - 2};
        c.fill(side, look_.glass);
        const auto arrow = [&](float y, float point) {
            const float x = side.x + side.w / 2;
            c.line(x - 6, y - point, x, y + point, 2.5f, look_.warm);
            c.line(x, y + point, x + 6, y - point, 2.5f, look_.warm);
        };
        if (menu_.first > 0) arrow(side.y + kMore / 2, -3);
        if (menu_.first + menu_.shown < all) arrow(side.y + side.h - kMore / 2, 3);
        const float run = side.h - 2 * kMore, part = static_cast<float>(menu_.shown) / static_cast<float>(all);
        if (run > 12) c.fill({side.x + side.w / 2 - 2, side.y + kMore + run * static_cast<float>(menu_.first) / static_cast<float>(all), 4, run * part}, look_.accent);
    }
    c.frame(b, look_.soft);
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

// ---------------------------------------------------------------- help and the keyboard shortcuts

namespace {
// A space between keys pressed together, a | between ones that do the same.
struct Shortcut { const char *keys, *does; };
struct Section { const char* title; std::vector<Shortcut> rows; };
const std::vector<Section>& shortcuts() {
    static const std::vector<Section> all = {
        {"Playing", {{"Space", "Play or pause"}, {"Left|Right", "Back or ahead 5 seconds"}, {"Shift Left|Right", "Back or ahead 30 seconds"},
                     {"Ctrl Left|Right", "Previous or next song"}, {"+|-", "Louder or quieter"}, {"S", "Shuffle on or off"},
                     {"R", "Repeat: all, one, off"}}},
        {"The window", {{"F", "Fold the playlist away"}, {"T|Shift T", "Next or previous skin"}, {"M", "Modules"},
                        {"Tab", "Move between buttons"}, {"F1", "Help"}, {"Ctrl ?", "These shortcuts"}, {"Esc", "Close this window"}, {"Ctrl Q", "Quit"}}},
        {"The playlist", {{"Up|Down", "Choose a song"}, {"PgUp|PgDn", "Jump ten songs"}, {"Home|End", "First or last song"},
                          {"Enter", "Play the chosen song"}, {"Shift Up|Down", "Choose several"}, {"Ctrl A", "Choose them all"},
                          {"Alt Up|Down", "Move the chosen up or down"}, {"Delete", "Remove from the list"}, {"J|Ctrl F", "Find a song"},
                          {"Ctrl C", "Copy the file's location"}, {"Ctrl Z", "Undo"}, {"Ctrl Y", "Redo"}, {"Menu|Shift F10", "Song menu"}}},
        {"Files", {{"Ctrl O", "Open, replacing the list"}, {"Ctrl Shift O", "Add to the list"}, {"Ctrl S", "Save the list"},
                   {"Ctrl N", "Clear the list"}}},
    };
    return all;
}
constexpr float kLine = 27, kHeading = 34, kKeys = 160;

// Plain words for someone who has just installed it. Keep it short, and true when a feature changes.
struct Topic { const char* title; std::vector<const char*> says; };
const std::vector<Topic>& topics() {
    static const std::vector<Topic> all = {
        {"Playing music", {"Drop songs or folders on the window, or press Add. Double-click a song to play it.",
                           "kWomo never changes your music files."}},
        {"Playlists", {"The list you had is there next time you open kWomo.",
                       "Save keeps a list in a file of its own. Ctrl+O opens a saved list in place of the current one.",
                       "Find looks through the list as you type. Ctrl+Z undoes a change to the list."}},
        {"The window", {"The arrow button folds the playlist away. Pop out gives it a window of its own.",
                        "Make the window bigger and the display shows more."}},
        {"Skins and modules", {"Right-click anywhere but a song, then choose Skins to change how kWomo looks. Choose Make your own for a copy of the current skin that you can edit.",
                               "Modules add things such as lyrics. Find them under Settings. All are off until you turn them on. One that declares it goes online shows you what it says it sends, and where, and waits for your yes. Script modules are held to the sites they name."}},
        {"Where your files are",
#ifdef _WIN32
            {"Settings, your last list, skins and modules are in %AppData%\\kwomo."}},
#elif defined(__APPLE__) || defined(__HAIKU__)
            {"Settings, your last list, skins and modules are kept together in kWomo's settings folder."}},
#else
            {"Settings are in ~/.config/kwomo, your last list in ~/.local/state/kwomo, and skins and modules in ~/.local/share/kwomo.",
             "If you used an earlier kWomo, choose Settings, then Move settings to standard folders."}},
#endif
        {"Something wrong?", {"Open About kWomo, below or on the right-click menu, and click Copy the version number. Then tell us on the project page."}},
    };
    return all;
}
} // namespace

void App::closePage() {
    if (menu_.on == &keys_) closeMenu();         // it hangs from the window that's going
    keys_.canvas.reset();
    keys_.hot.clear();
    dirty_ = true;
}

void App::showPage(Page p) {
    const char* title = p == Page::Help ? "Help - kWomo" : "Keyboard shortcuts - kWomo";
    if (!keys_.canvas) {
        int tall = p == Page::Help ? 800 : 590;  // no taller than the screen
        SDL_Rect screen{};
        if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &screen) && screen.h > 0)
            tall = std::min(tall, static_cast<int>(main_.canvas->fromWindow(static_cast<float>(screen.h))) - 60);
        auto c = std::make_unique<Canvas>(title, p == Page::Help ? 560 : 760, tall);
        if (!c->ok()) { say("Can't open another window"); return; }
        SDL_SetWindowMinimumSize(c->window(), c->toWindow(340), c->toWindow(200));
        keys_.canvas = std::move(c);
        SDL_ShowWindow(keys_.canvas->window());
    } else {
        SDL_SetWindowTitle(keys_.canvas->window(), title);
        if (p == Page::Keys && keys_.canvas->width() < 760) SDL_SetWindowSize(keys_.canvas->window(), keys_.canvas->toWindow(760), keys_.canvas->toWindow(590));
        SDL_RaiseWindow(keys_.canvas->window());
    }
    page_ = p;
    keysScroll_ = 0;
    dirty_ = true;
}

void App::drawPage() {
    Canvas& c = *keys_.canvas;
    keys_.hot.clear();
    c.begin(look_.panel);
    keysScroll_ = std::clamp(keysScroll_, 0.0f, keysRoom_);
    const float tall = page_ == Page::Help ? drawHelp(c) : drawKeys(c);
    const float room = std::max(0.0f, tall - c.height());
    if (room != keysRoom_) { keysRoom_ = room; dirty_ = true; }
    if (menu_.on == &keys_ && !hanging_) drawMenu(c, menu_.box);
    if (room > 0) {                              // there's more: a mark at the side says how far down you are
        const float size = std::max(24.0f, c.height() * c.height() / tall);
        c.fill({c.width() - 7, keysScroll_ / room * (c.height() - size), 5, size}, look_.line);
    }
    c.end();
}

float App::drawHelp(Canvas& c) {
    const float x = 20, wide = c.width() - 2 * x;
    float y = 8 - keysScroll_;
    for (const Topic& t : topics()) {
        c.text(t.title, {x, y, wide, kHeading}, 17, look_.text);
        c.fill({x, y + kHeading - 4, wide, 2}, look_.accent);
        y += kHeading + 2;
        for (const char* says : t.says) {
            std::istringstream words(says);
            std::string line;
            const auto put = [&] { c.text(line, {x, y, wide, 21}, 14, look_.text); y += 21; };
            for (std::string w; words >> w;) {
                const std::string more = line.empty() ? w : line + ' ' + w;
                if (!line.empty() && c.textWidth(more, 14, Face::Sans) > wide) { put(); line = w; }
                else line = more;
            }
            put();
            y += 6;
        }
        y += 8;
    }
    float at = x;
    const auto press = [&](float w, const char* label, std::function<void()> then) {
        if (at > x && at + w > x + wide) { at = x; y += kButton + 8; }
        const Box b{at, y, w, kButton};
        at += w + 8;
        c.fill(b, look_.back);
        c.frame(b, look_.line);
        c.text(label, b, 13, look_.text, Face::Sans, Canvas::Centre);
        keys_.hot.push_back({Hot::Button, b, None, std::move(then), {}, -1});
    };
    press(150, "Keyboard shortcuts", [this] { showPage(Page::Keys); });
    press(120, "Project page", [this] {
        if (!SDL_OpenURL("https://github.com/utp-products/kwomo")) say("Can't open the page: " + std::string(SDL_GetError()));
    });
    const float aboutAt = at, aboutTop = y;
    press(120, "About kWomo", [this, aboutAt, aboutTop] { openAbout(keys_, aboutAt, aboutTop); });
    return y + kButton + 16 + keysScroll_;
}

float App::drawKeys(Canvas& c) {
    const bool two = c.width() >= 680;
    const float gap = 20, wide = (c.width() - (two ? 3 : 2) * gap) / (two ? 2 : 1);
    keysScroll_ = std::clamp(keysScroll_, 0.0f, keysRoom_);
    float x = gap, y = 8 - keysScroll_, tallest = 0;
    int n = 0;
    for (const Section& s : shortcuts()) {
        if (two && n++ == 2) { x += wide + gap; y = 8 - keysScroll_; }     // two sections to a column
        c.text(s.title, {x, y, wide, kHeading}, 17, look_.text);
        c.fill({x, y + kHeading - 4, wide, 2}, look_.accent);
        y += kHeading + 2;
        for (const Shortcut& k : s.rows) {
            float at = x;
            std::string key;
            const auto cap = [&] {
                const float w = std::max(24.0f, c.textWidth(key, 13, Face::Sans) + 12);
                const Box b{at, y + 3, w, kLine - 6};
                c.fill(b, look_.back);
                c.frame(b, look_.line);
                c.text(key, b, 13, look_.text, Face::Sans, Canvas::Centre);
                at += w + 4;
                key.clear();
            };
            for (const char* p = k.keys; *p; ++p) {
                if (*p == ' ') cap();
                else if (*p == '|') { cap(); c.text("/", {at, y, 8, kLine}, 13, look_.soft, Face::Sans, Canvas::Centre); at += 12; }
                else key += *p;
            }
            cap();
            const float from = std::max(at + 6, x + kKeys);
            c.text(k.does, {from, y, x + wide - from, kLine}, 14, look_.text);
            y += kLine;
        }
        y += 12;
        tallest = std::max(tallest, y + keysScroll_);
    }
    return tallest;
}

// ---------------------------------------------------------------- input

App::View* App::viewOf(SDL_WindowID id) {
    if (hanging_ && id == hanging_->id()) return menu_.on;
    if (main_.canvas && id == main_.canvas->id()) return &main_;
    if (popped_.canvas && id == popped_.canvas->id()) return &popped_;
    if (keys_.canvas && id == keys_.canvas->id()) return &keys_;
    for (const auto& h : helpers_) if (h->view.canvas && id == h->view.canvas->id()) return &h->view;
    return nullptr;
}

void App::handle(const SDL_Event& e) {
    if (e.type == events_) {
        const std::unique_ptr<Tell> t(static_cast<Tell*>(e.user.data1));
        const int i = list_.find(t->id);
        switch (e.user.code) {
        case Length: if (Track* k = list_.any(t->id)) { k->seconds = t->seconds; k->trouble.clear(); } break;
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
            if (Track* found = t->files[0].empty() ? nullptr : list_.any(t->id)) {
                Track& k = *found;
                k.title = t->files[0];
                k.artist = t->files[1];
                k.album = t->files[2];
                if (i >= 0 && i == current_) SDL_SetWindowTitle(main_.canvas->window(), (k.label() + " - kWomo").c_str());
            }
            break;
        case Opened: addFiles(t->files, t->id != 0); break;
        case Passed: handed(t->files); break;
        case Found: {
            adder_.join();
            adding_ = false;
            const bool any = !t->list.empty(), instead = t->id && any, had = !list_.empty();
            if (instead) {
                if (finding_) closeFind();
                if (had) keep();
                engine_->stop();
                now_ = {};
                list_.clear();
                selected_ = 0;
                scroll_ = 0;
                playFirst_ = true;
            } else if (any && had) {
                const bool was = remember_;
                keep();
                remember_ = was;
            }
            if (any && (instead || whole_ || (!playFirst_ && !t->play))) remember_ = true;   // one song passed in leaves your list be
            const bool first = list_.empty();
            const int n = list_.add(std::move(t->list));
            listChanged();
            const std::string many = std::to_string(n) + (n == 1 ? " track" : " tracks");
            say(!t->text.empty() ? "Can't find anything to play in " + t->text
                : instead ? "Opened " + many + (had ? ". Ctrl+Z goes back" : "") : "Added " + many);
            if (t->play && n && !instead) playAt(list_.size() - n);
            else if (playFirst_ && first && n) playFirst();
            if (n) playFirst_ = false;
            addNext();
            break;
        }
        case SaveAs: saveTo(t->text); break;
        case Unshown:                            // no file manager answered: the folder will have to do
            if (!SDL_OpenURL(fileUri(fs::u8path(t->text).parent_path().u8string()).c_str())) say("Can't open the folder: " + std::string(SDL_GetError()));
            break;
        }
        dirty_ = true;
        return;
    }
    // The menu's own window. What happens there, happens to the menu; its mouse and keys go the usual way.
    const bool menus = hanging_ && e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST && e.window.windowID == hanging_->id();
    if (menus) {
        if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED || (e.type == SDL_EVENT_WINDOW_FOCUS_LOST && !menu_.stays)) closeMenu();     // you went to another program
        dirty_ = true;
        return;
    }
    if (hanging_ && e.type == SDL_EVENT_WINDOW_FOCUS_LOST && SDL_GetKeyboardFocus() == hanging_->window()) return;      // only as far as the menu
    switch (e.type) {
    case SDL_EVENT_QUIT: quit_ = true; break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (popped_.canvas && e.window.windowID == popped_.canvas->id()) popOut(false);
        else if (keys_.canvas && e.window.windowID == keys_.canvas->id()) closePage();
        else if (e.window.windowID == main_.canvas->id()) quit_ = true;
        else for (const auto& h : helpers_) if (h->view.canvas && e.window.windowID == h->view.canvas->id()) { turnOff(std::string(h->info.id)); break; }
        break;
    case SDL_EVENT_TEXT_INPUT: if (typing_) type(e.text.text); break;
    case SDL_EVENT_KEY_UP: mods_ = e.key.mod; break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        mods_ = SDL_GetModState();
        for (const Skin& k : skins_) if (k.name == skin_ && !k.file.empty()) { wear(skin_); break; }     // you may have been editing it
        break;
    case SDL_EVENT_KEY_DOWN: mods_ = e.key.mod; if (View* v = viewOf(e.key.windowID)) key(*v, e.key); break;
    case SDL_EVENT_MOUSE_MOTION: if (View* v = viewOf(e.motion.windowID)) mouse(*v, e); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: if (View* v = viewOf(e.button.windowID)) mouse(*v, e); break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (menu_.on) {
            menu_.first = std::clamp(menu_.first - static_cast<int>(e.wheel.y), 0, static_cast<int>(menu_.items.size()) - menu_.shown);
            dirty_ = true;
        } else if (View* v = viewOf(e.wheel.windowID)) {
            if (v == &keys_) { keysScroll_ -= e.wheel.y * 60; dirty_ = true; return; }
            for (const auto& h : helpers_) if (&h->view == v) {
                h->scroll -= e.wheel.y * 72;
                h->yours = SDL_GetTicks() + 6000;
                dirty_ = true;
                return;
            }
            if (v->list.h > 0 && v->list.has(v->mx, v->my)) scroll_ -= e.wheel.y * kRow * 3;
            else setVolume(volume_ + e.wheel.y * 0.04f);
            dirty_ = true;
        }
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_RESIZED: if (!menu_.stays) closeMenu(); dirty_ = true; break;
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
    const bool inMenu = hanging_ && (move ? e.motion.windowID : e.button.windowID) == hanging_->id();
    v.mx = inMenu ? menu_.box.x + hanging_->fromWindow(move ? e.motion.x : e.button.x) : v.canvas->fromWindow(move ? e.motion.x : e.button.x);
    v.my = inMenu ? menu_.box.y + hanging_->fromWindow(move ? e.motion.y : e.button.y) : v.canvas->fromWindow(move ? e.motion.y : e.button.y);
    dirty_ = true;
    if (&v == &keys_ && menu_.on != &keys_) {    // for reading, with a button or two
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT)
            for (const Hot& h : v.hot) if (h.box.has(v.mx, v.my)) { const auto press = h.press; press(); break; }
        return;
    }
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) { // some window managers have SDL report one press twice, sooner than any hand could
        const bool echo = e.button.button == pressed_ && e.button.timestamp - pressedAt_ < 45 * SDL_NS_PER_MS;
        pressed_ = e.button.button;
        pressedAt_ = e.button.timestamp;
        if (echo) return;
    }
    if (menu_.on) {
        const int over = menu_.on == &v && (!hanging_ || inMenu) && menu_.box.has(v.mx, v.my)
            ? menu_.first + std::clamp(static_cast<int>((v.my - menu_.box.y - 1) / kItem), 0, menu_.shown - 1) : -1;
        const bool words = over >= 0 && !menu_.items[static_cast<size_t>(over)].live();
        const auto slid = [&] { slideMenu((v.mx - menu_.box.x - 16) / (menu_.box.w - 32)); };
        if (menu_.sliding && menu_.on == &v && move) { slid(); return; }
        if (move) { if (over >= 0 && !words) lightMenu(over); return; }
        if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) { menu_.sliding = false; return; }
        if (over >= 0 && menu_.items[static_cast<size_t>(over)].slide) { lightMenu(over); menu_.sliding = true; slid(); return; }
        if (words) return;
        if (over >= 0) { pick(over); return; }
        closeMenu();                             // pressed somewhere else: that only shuts it
        if (e.button.button != SDL_BUTTON_RIGHT) return;
    }
    if (&v == &keys_) return;
    const auto slideTo = [&](const Hot& h) { h.slide(std::clamp((v.mx - h.box.x - 5) / (h.box.w - 10), 0.0f, 1.0f)); };

    if (move) {
        if (!held_ || heldIn_ != &v) return;
        if (dragRow_ >= 0) {
            if (finding_) return;                // the neighbours aren't really neighbours
            for (const Hot& h : v.hot)
                if (h.kind == Hot::Row && h.row != dragRow_ && h.box.has(v.mx, v.my)) {
                    const std::vector<int> all = chosen();
                    if (std::binary_search(all.begin(), all.end(), h.row)) break;
                    if (!dragged_) keep();
                    dragged_ = true;
                    const unsigned id = list_.at(dragRow_).id;
                    list_.gather(all, h.row, h.row > dragRow_);
                    selected_ = anchor_ = dragRow_ = list_.find(id);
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
    if (e.button.button == SDL_BUTTON_RIGHT && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !held_) {
        for (const Hot& h : v.hot) {
            if (h.kind != Hot::Row || !h.box.has(v.mx, v.my)) continue;
            if (marked_.count(list_.at(h.row).id)) select(h.row);
            else mark(h.row, false, false);
            openMenu(v, v.mx, v.my);
            break;
        }
        if (!menu_.on) openRoot(v, v.mx, v.my); // anywhere but on a song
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
                const int row = h.row;
                const SDL_Keymod with = mods_;
                const bool ctrl = with & (SDL_KMOD_CTRL | SDL_KMOD_GUI), shift = with & SDL_KMOD_SHIFT;
                unmark_ = !ctrl && !shift && marked_.count(list_.at(row).id);     // maybe about to drag them all
                if (unmark_) select(row);
                else mark(row, ctrl, shift);
                dragged_ = false;
                const Uint64 t = SDL_GetTicks();
                if (!ctrl && !shift && clickRow_ == row && t - clickAt_ < 450) { clickRow_ = -1; mark(row, false, false); playAt(row); }
                else { clickRow_ = ctrl || shift ? -1 : row; clickAt_ = t; if (!ctrl && !shift) dragRow_ = row; }
            }
            break;
        }
        return;
    }
    const int was = held_;
    const bool here = heldIn_ == &v;
    held_ = None;
    heldIn_ = nullptr;
    if (dragRow_ >= 0 && unmark_ && !dragged_) mark(dragRow_, false, false);
    dragRow_ = -1;
    unmark_ = false;
    if ((was == Seek || was == Tune) && seekTo_ >= 0) { engine_->seek(static_cast<double>(seekTo_) * now_.length); seekTo_ = -1; }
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

    if (menu_.on) {
        switch (k.key) {
        case SDLK_UP: stepMenu(-1); return;
        case SDLK_DOWN: stepMenu(1); return;
        case SDLK_LEFT: case SDLK_RIGHT:
            if (menu_.lit < 0 || !menu_.items[static_cast<size_t>(menu_.lit)].slide) { closeMenu(); return; }
            slideMenu(menu_.items[static_cast<size_t>(menu_.lit)].at + nudge * 0.1f);
            return;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: if (menu_.lit >= 0) pick(menu_.lit); return;
        case SDLK_LSHIFT: case SDLK_RSHIFT: case SDLK_LCTRL: case SDLK_RCTRL: return;
        default: closeMenu(); return;
        }
    }
    // Ctrl+? is the usual key for shortcuts. Ctrl+/ too, which is the same key on many keyboards, without Shift.
    const SDL_Keycode typed = SDL_GetKeyFromScancode(k.scancode, k.mod & SDL_KMOD_SHIFT, false);
    const bool asksKeys = ctrl && (k.key == SDLK_SLASH || k.key == SDLK_QUESTION || typed == SDLK_QUESTION || typed == SDLK_SLASH || k.key == SDLK_KP_DIVIDE);
    if (k.key == SDLK_F1 || asksKeys) {
        const Page p = asksKeys ? Page::Keys : Page::Help;
        if (k.repeat) return;
        if (keys_.canvas && page_ == p) closePage(); else showPage(p);
        return;
    }
    if (&v == &keys_) {                          // only reading and leaving happen here
        if (k.key == SDLK_ESCAPE || (ctrl && k.key == SDLK_W)) closePage();
        else if (ctrl && k.key == SDLK_Q) quit_ = true;
        else if (k.key == SDLK_UP) keysScroll_ -= 30;
        else if (k.key == SDLK_DOWN) keysScroll_ += 30;
        else if (k.key == SDLK_PAGEUP) keysScroll_ -= 200;
        else if (k.key == SDLK_PAGEDOWN || k.key == SDLK_SPACE) keysScroll_ += 200;
        else if (k.key == SDLK_HOME) keysScroll_ = 0;
        else if (k.key == SDLK_END) keysScroll_ = keysRoom_;
        return;
    }
    const auto go = [&](int row) {
        if (!rows()) return;
        row = std::clamp(row, 0, rows() - 1);
        shift ? mark(trackAt(row), false, true) : selectRow(row);
    };
    const auto menuHere = [&] {
        const int row = rowOf(selected_);
        if (row >= 0 && v.list.h > 0) openMenu(v, v.list.x + 40, std::clamp(v.list.y + static_cast<float>(row + 1) * kRow - scroll_, v.list.y, v.list.y + v.list.h));
    };

    if (typing_ && !ctrl) switch (k.key) {       // letters arrive on their own; these are the keys that aren't letters
    case SDLK_BACKSPACE:
        while (!words_.empty() && (static_cast<unsigned char>(words_.back()) & 0xC0) == 0x80) words_.pop_back();
        if (!words_.empty()) words_.pop_back();
        findAgain();
        return;
    case SDLK_RETURN:
    case SDLK_KP_ENTER: if (!found_.empty()) { playAt(selected_); closeFind(); } return;
    case SDLK_TAB: typing_ = false; v.focus = List; return;
    case SDLK_DELETE: if (marked_.empty()) return; break;
    case SDLK_ESCAPE: case SDLK_APPLICATION: case SDLK_F10:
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
        for (const Hot& h : v.hot) if (h.kind != Hot::Bar && h.name < Number && std::find(names.begin(), names.end(), h.name) == names.end()) names.push_back(h.name);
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
    case SDLK_ESCAPE:                            // one thing at a time
        v.focus = None;
        if (!marked_.empty()) marked_.clear();
        else if (finding_) closeFind();
        return;
    case SDLK_APPLICATION: menuHere(); return;
    case SDLK_F10: if (shift) menuHere(); return;
    case SDLK_LEFT:
    case SDLK_RIGHT:
        if (ctrl) step(static_cast<int>(nudge));
        else if (v.focus == Volume) setVolume(volume_ + nudge * 0.05f);
        else if (now_.id) engine_->seek(std::max(0.0, now_.seconds + static_cast<double>(nudge) * (shift ? 30 : 5)));
        return;
    case SDLK_UP: alt ? moveChosen(-1) : go(rowOf(selected_) - 1); reveal_ = false; return;
    case SDLK_DOWN: alt ? moveChosen(1) : go(rowOf(selected_) + 1); reveal_ = false; return;
    case SDLK_PAGEUP: go(rowOf(selected_) - 10); return;
    case SDLK_PAGEDOWN: go(rowOf(selected_) + 10); return;
    case SDLK_HOME: go(0); return;
    case SDLK_END: go(rows() - 1); return;
    case SDLK_DELETE: removeChosen(); return;
    case SDLK_PLUS: case SDLK_EQUALS: case SDLK_KP_PLUS: setVolume(volume_ + 0.05f); return;
    case SDLK_MINUS: case SDLK_KP_MINUS: setVolume(volume_ - 0.05f); return;
    case SDLK_MEDIA_PLAY_PAUSE: case SDLK_MEDIA_PLAY: case SDLK_MEDIA_PAUSE: playPause(); return;
    case SDLK_MEDIA_NEXT_TRACK: step(1); return;
    case SDLK_MEDIA_PREVIOUS_TRACK: step(-1); return;
    case SDLK_O: if (ctrl) askOpen(!shift); return;
    case SDLK_S: if (ctrl) askSave(); else setShuffle(!shuffle_); return;
    case SDLK_R: if (!ctrl) nextLoop(); return;
    case SDLK_N: if (ctrl) clearList(); return;
    case SDLK_T: if (!ctrl) nextSkin(shift ? -1 : 1); return;
    case SDLK_M: if (!ctrl) openModules(v, kPad, kPad); return;
    case SDLK_Q: if (ctrl) quit_ = true; return;
    case SDLK_F: if (ctrl) openFind(); else if (!popped_.canvas) fold(!folded_); return;
    case SDLK_J: if (!ctrl) openFind(); return;      // Winamp's "jump to file"
    case SDLK_A: if (ctrl) markAll(); return;
    case SDLK_C: if (ctrl && !chosen().empty()) {
            std::string all;
            for (const int i : chosen()) all += (all.empty() ? "" : "\n") + list_.at(i).path;
            const size_t n = chosen().size();
            say(!SDL_SetClipboardText(all.c_str()) ? "Couldn't copy" : n == 1 ? "Copied its path" : "Copied " + std::to_string(n) + " paths");
        }
        return;
    case SDLK_Z:
        if (ctrl && !shift) turnBack(past_, future_, "Undone. Ctrl+Y does it again", "Nothing to undo");
        else if (ctrl) turnBack(future_, past_, "Done again", "Nothing to redo");
        return;
    case SDLK_Y: if (ctrl) turnBack(future_, past_, "Done again", "Nothing to redo"); return;
    default: return;
    }
}

// ---------------------------------------------------------------- doing things

void App::listChanged() {
    if (!marked_.empty()) {                      // forget the ones that have gone
        std::unordered_set<unsigned> left;
        for (const Track& t : list_.tracks()) if (marked_.count(t.id)) left.insert(t.id);
        marked_ = std::move(left);
    }
    closeMenu();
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
    plays_.clear();
    std::unordered_map<unsigned, const Track*> left;
    if (shuffle_ || !upNext_.empty()) for (const Track& t : list_.tracks()) left[t.id] = &t;
    if (!shuffle_) plays_ = list_.ids();
    else {
        std::vector<unsigned> kept;
        for (const unsigned id : order_) if (left.count(id)) kept.push_back(id);
        std::vector<unsigned> added;
        const std::unordered_set<unsigned> known(kept.begin(), kept.end());
        for (const Track& t : list_.tracks()) if (!known.count(t.id)) added.push_back(t.id);
        order_ = std::move(kept);
        if (!added.empty()) {                    // new ones land anywhere among those still to come
            order_.insert(order_.end(), added.begin(), added.end());
            const auto at = std::find(order_.begin(), order_.end(), here());
            std::shuffle(at == order_.end() ? order_.begin() : at + 1, order_.end(), dice_);
        }
        plays_ = order_;
    }
    if (upNext_.empty()) {
        if (!shuffle_) for (const Track& t : list_.tracks()) q.push_back({t.id, t.path});
        else for (const unsigned id : plays_) q.push_back({id, left[id]->path});
    } else {                                     // those asked for go in after where you are, and then it carries on from there
        const unsigned first = upNext_.front();
        upNext_.erase(std::remove_if(upNext_.begin(), upNext_.end(), [&](unsigned id) { return !left.count(id); }), upNext_.end());
        if (upNext_.empty() || upNext_.front() != first) nextOn_ = false;
        const std::unordered_set<unsigned> early(upNext_.begin(), upNext_.end());
        plays_.erase(std::remove_if(plays_.begin(), plays_.end(), [&](unsigned id) { return early.count(id) > 0; }), plays_.end());
        const auto at = std::find(plays_.begin(), plays_.end(), here());
        plays_.insert(at == plays_.end() ? plays_.begin() : at + 1, upNext_.begin(), upNext_.end());
        for (const unsigned id : plays_) q.push_back({id, left[id]->path});
    }
    engine_->setQueue(std::move(q), loop_);
}

void App::setShuffle(bool on) {
    shuffle_ = on;
    order_.clear();
    if (nextOn_) { upNext_.erase(upNext_.begin()); nextOn_ = false; resume_ = now_.id; }
    if (on && now_.id) order_.push_back(now_.id);    // this one first, then the rest in any order
    queueUp();
    say(on ? "Shuffle on" : "Shuffle off");
}

void App::nextLoop() {
    loop_ = loop_ == Engine::Once ? Engine::All : loop_ == Engine::All ? Engine::One : Engine::Once;
    queueUp();
    say(loop_ == Engine::Once ? "Repeat off" : loop_ == Engine::All ? "Repeating the list" : "Repeating this track");
}

// Plays these after the current track, then carries on from where it was. The list you see doesn't move.
void App::playNext() {
    std::vector<unsigned> ids;
    for (const int i : chosen()) if (list_.at(i).id != now_.id) ids.push_back(list_.at(i).id);
    if (ids.empty()) return;
    const std::string what = ids.size() == 1 ? list_.at(list_.find(ids[0])).label() : std::to_string(ids.size()) + " tracks";
    const bool start = !now_.id || now_.state == Now::Stopped;
    if (start) {
        playAt(list_.find(ids[0]));
        ids.erase(ids.begin());
        if (ids.empty()) return;
        resume_ = plays_.empty() ? 0 : list_.at(selected_).id;
    }
    const auto keepFirst = upNext_.begin() + (nextOn_ ? 1 : 0);
    upNext_.erase(std::remove_if(keepFirst, upNext_.end(), [&](unsigned id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }), upNext_.end());
    upNext_.insert(upNext_.end(), ids.begin(), ids.end());
    if (!start) queueUp();
    say(loop_ == Engine::One ? "Next, once Repeat 1 is off: " + what : "Next: " + what);
    dirty_ = true;
}

void App::moved() {
    if (upNext_.empty()) { resume_ = now_.id; return; }
    const auto p = now_.id ? std::find(upNext_.begin(), upNext_.end(), now_.id) : upNext_.end();
    if (p != upNext_.end()) {
        upNext_.erase(upNext_.begin(), p);
        nextOn_ = true;
    } else {
        if (nextOn_) {
            if (shuffle_) {                      // it's been played, so it goes among those that have
                const unsigned done = upNext_.front();
                order_.erase(std::remove(order_.begin(), order_.end(), done), order_.end());
                const auto at = std::find(order_.begin(), order_.end(), resume_);
                order_.insert(at == order_.end() ? order_.begin() : at + 1, done);
            }
            upNext_.erase(upNext_.begin());
            nextOn_ = false;
        }
        if (now_.id) resume_ = now_.id;
    }
    queueUp();
}

int App::rowOf(int track) const {
    if (!finding_) return track;
    const auto at = std::lower_bound(found_.begin(), found_.end(), track);
    return at != found_.end() && *at == track ? static_cast<int>(at - found_.begin()) : -1;
}

void App::selectRow(int row) {
    if (rows()) mark(trackAt(std::clamp(row, 0, rows() - 1)), false, false);
}

std::vector<int> App::chosen() const {
    std::vector<int> out;
    if (!marked_.empty()) {
        for (int i = 0; i < list_.size(); ++i) if (marked_.count(list_.at(i).id)) out.push_back(i);
    } else if (!list_.empty() && rowOf(selected_) >= 0) out.push_back(selected_);
    return out;
}

// Goes to a track: alone, or with Ctrl as well as what's marked, or with Shift and everything between.
void App::mark(int i, bool toggle, bool range) {
    nudging_ = false;
    if (range) {
        const int from = rowOf(std::clamp(anchor_, 0, list_.size() - 1)), to = rowOf(i);
        marked_.clear();
        for (int r = std::max(0, std::min(from, to)); r <= std::max(from, to); ++r) marked_.insert(list_.at(trackAt(r)).id);
    } else if (toggle) {
        const unsigned id = list_.at(i).id;
        if (marked_.empty() && rowOf(selected_) >= 0 && selected_ != i) marked_.insert(list_.at(selected_).id);
        if (!marked_.erase(id)) marked_.insert(id);
    } else marked_.clear();
    if (!range) anchor_ = i;
    select(i);
}

void App::markAll() {
    marked_.clear();
    for (int r = 0; r < rows(); ++r) marked_.insert(list_.at(trackAt(r)).id);
    dirty_ = true;
}

void App::openMenu(View& v, float x, float y) {
    const std::vector<int> all = chosen();
    if (all.empty()) return;
    const std::string n = std::to_string(all.size());
    const bool one = all.size() == 1;
    closeMenu();
    menu_ = {};
    menu_.items.push_back({"Play", [this] { playAt(selected_); }});
    menu_.items.push_back({one ? "Play next" : "Play " + n + " next", [this] { playNext(); }});
    menu_.items.push_back({one ? "Remove" : "Remove " + n, [this] { removeChosen(); }});
    menu_.items.push_back({"Show in file manager", [this] { showInFolder(list_.at(selected_).path); }});
    menu_.items.push_back({one ? "Copy file path" : "Copy " + n + " file paths", [this] {
        SDL_KeyboardEvent k{};
        k.key = SDLK_C;
        k.mod = SDL_KMOD_CTRL;
        key(main_, k);
    }});
    menu_.items.push_back({"Clear playlist", [this] { clearList(); }});
    placeMenu(v, x, y);
}

// What a right-click anywhere but on a song brings up. The rest is a step further in, so it stays short.
void App::openRoot(View& v, float x, float y) {
    closeMenu();
    menu_ = {};
    if (!list_.empty()) menu_.items.push_back({"Clear playlist", [this] { clearList(); }, {}});
    menu_.items.push_back({"About kWomo...", [this, &v, x, y] { openAbout(v, x, y); }, {}});
    menu_.items.push_back({"Settings...", [this, &v, x, y] { openSettings(v, x, y); }, {}});
    menu_.items.push_back({"Skins...", [this, &v, x, y] { openSkins(v, x, y); }, {}});
    menu_.items.push_back({"Help (F1)", [this] { showPage(Page::Help); }, {}});
    menu_.items.push_back({"Keyboard shortcuts (Ctrl+?)", [this] { showPage(Page::Keys); }, {}});
    placeMenu(v, x, y);
}

void App::openSettings(View& v, float x, float y) {
    closeMenu();
    menu_ = {};
    menu_.items.push_back({"Back", [this, &v, x, y] { openRoot(v, x, y); }, {}});
    menu_.items.push_back({"Fading...", [this, &v, x, y] { openFading(v, x, y); }, {}});
    menu_.items.push_back({"Uncle Tallest...", [this, &v, x, y] { openUncle(v, x, y); }});
    menu_.items.push_back({"Modules...", [this, &v, x, y] { openModules(v, x, y); }, {}});
#ifdef _WIN32                                    // Windows only lets you make this choice in its own Settings
    menu_.items.push_back({"Default apps in Windows...", [this] {
        if (!SDL_OpenURL("ms-settings:defaultapps?registeredAppUser=kWomo")) say("Can't open Settings: " + std::string(SDL_GetError()));
    }, {}});
#endif
    if (kMimeApps && defaults::installed()) menu_.items.push_back({"Default player...", [this, &v, x, y] { openDefaults(v, x, y); }, {}});
    if (defaults::oldFiles(home()))              // only while there's something to move
        menu_.items.push_back({"Move settings to standard folders", [this] {
            std::string why;
            say(defaults::moveOldFiles(home(), why) ? "Moved your settings and last list" : "Couldn't move them: " + why);
        }, {}});
    if (look_.gear == Look::Needles || look_.gear == Look::Reels)
        menu_.items.push_back({onBeat_ ? "Needles: use real physics" : "Needles: land on the beat", [this] {
            onBeat_ = !onBeat_;
            say(onBeat_ ? "The needles land on the beat" : "The needles have real weight");
        }, {}});
    placeMenu(v, x, y);
}

void App::openSkins(View& v, float x, float y) {
    closeMenu();
    menu_ = {};
    skins_ = findSkins(home() + "skins");
    menu_.items.push_back({"Back", [this, &v, x, y] { openRoot(v, x, y); }, {}});
    for (const Skin& k : skins_) {
        if (k.name == skin_) menu_.lit = static_cast<int>(menu_.items.size());
        menu_.items.push_back({k.name, [this, n = k.name] { wear(n); }, [this, l = k.look] { look_ = l; }});
    }
    menu_.items.push_back({"Make your own...", [this] { makeSkin(); }, {}});
    placeMenu(v, x, y);
}

void App::openFading(View& v, float x, float y) {
    closeMenu();
    menu_ = {};
    menu_.items.push_back({"Back", [this, &v, x, y] { openSettings(v, x, y); }, {}});
    for (const char* name : {"No fading", "Fade when you skip", "Fade between tracks too"}) {
        const int how = static_cast<int>(menu_.items.size()) - 1;
        menu_.items.push_back({name, [this, how] { setFade(how); }});
    }
    menu_.lit = fade_ + 1;
    placeMenu(v, x, y);
}

void App::setFade(int how) {
    fade_ = how;
    engine_->setFade(how > 0 ? kSkipFade : 0, how > 1 ? kEndFade : 0);
    say(how == 0 ? "No fading" : how == 1 ? "Fading when you skip" : "Fading between tracks too: gapless albums will dip");
}

void App::openAbout(View& v, float x, float y) {
    closeMenu();
    menu_ = {};
    const char* number = SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING);
    const std::string version = number ? number : "";
    if (&v != &keys_) menu_.items.push_back({"Back", [this, &v, x, y] { openRoot(v, x, y); }, {}});
    menu_.items.push_back({"kWomo " + version});
    menu_.items.push_back({"Copy the version number", [this, version] {
        say(SDL_SetClipboardText(version.c_str()) ? "Copied " + version : "Couldn't copy");
    }});
    menu_.items.push_back({"MIT License, (c) Jerry W Jackson."});
    menu_.items.push_back({"The name, icon, and"});
    menu_.items.push_back({"Uncle Tallest's voice are not MIT."});
    menu_.items.push_back({"Open the project page", [this] {
        if (!SDL_OpenURL("https://github.com/utp-products/kwomo")) say("Can't open the page: " + std::string(SDL_GetError()));
    }});
    placeMenu(v, x, y);                          // nothing is lit, so Enter by itself does nothing
}

void App::openDefaults(View& v, float x, float y) {
    closeMenu();
    menu_ = {};
    menu_.items.push_back({"Back", [this, &v, x, y] { openSettings(v, x, y); }, {}});
    for (const auto k : {defaults::Songs, defaults::Playlists}) {
        const bool on = defaults::ours(k);
        const std::string what = k == defaults::Songs ? "songs" : "playlists";
        menu_.items.push_back({on ? "Stop opening " + what + " with kWomo" : "Open " + what + " with kWomo",
                               [this, k, on] { setDefault(k, !on); }, {}});
    }
    menu_.lit = 1;
    placeMenu(v, x, y);
}
void App::setDefault(int kind, bool on) {
    const auto k = static_cast<defaults::Kind>(kind);
    const std::string what = k == defaults::Songs ? "Songs" : "Playlists";
    std::string why;
    if (!defaults::set(k, on, before_, why)) { say("Couldn't change it: " + why); return; }
    say(what + (on ? " set" : " set back"));
    saveSettings();                              // or what to put back is lost if kWomo doesn't quit tidily
}
void App::askDefault() {
    if (!kMimeApps || askedDefault_ || !defaults::installed()) return;
    if (defaults::ours(defaults::Songs) && defaults::ours(defaults::Playlists)) return;
    closeMenu();
    menu_ = {};
    menu_.stays = true;
    menuWords(main_, "Open songs and playlists with kWomo when you double-click them?");
    menu_.items.push_back({"Yes", [this] { askedDefault_ = true; setDefault(defaults::Songs, true); setDefault(defaults::Playlists, true); saveSettings(); }, {}});
    menu_.items.push_back({"Not now", [this] { askedDefault_ = true; saveSettings(); }, {}});
    menuWords(main_, "You can change this under Settings.");
    placeMenu(main_, kPad, kPad);                // nothing is lit, so Enter by itself doesn't say yes
}
void App::menuWords(View& v, const std::string& s) {
    const float room = std::min(340.0f, v.canvas->width() - 40);
    std::istringstream in(s);
    std::string row;
    for (std::string w; in >> w;) {
        const std::string more = row.empty() ? w : row + ' ' + w;
        if (!row.empty() && v.canvas->textWidth(more, 14, Face::Sans) > room) { menu_.items.push_back({row, {}, {}}); row = w; }
        else row = more;
    }
    menu_.items.push_back({row, {}, {}});
}
void App::placeMenu(View& v, float x, float y) {
    float w = 0;
    for (const auto& i : menu_.items) w = std::max(w, v.canvas->textWidth(i.label, 14, Face::Sans) + 24);
    const int n = static_cast<int>(menu_.items.size());
    const auto fit = [&](float wide, float tall) {
        menu_.shown = std::clamp(static_cast<int>((tall - 4) / kItem), 1, n);
        const float mw = std::min(w + (menu_.shown < n ? kMore : 0), wide - 4), mh = static_cast<float>(menu_.shown) * kItem + 2;
        menu_.box = {x, y, mw, mh};
    };
    SDL_Rect screen{};                           // a window of its own can stick out of this one, up to the size of the screen
    if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(v.canvas->window()), &screen) && screen.h > 0) {
        fit(v.canvas->fromWindow(static_cast<float>(screen.w)), v.canvas->fromWindow(static_cast<float>(screen.h)));
        hanging_ = std::make_unique<Canvas>(*v.canvas, menu_.box);
        if (hanging_->ok() && SDL_ShowWindow(hanging_->window())) hanging_->begin(look_.panel);
        else hanging_.reset();
    }
    if (!hanging_) {
        fit(v.canvas->width(), v.canvas->height());
        menu_.box.x = std::max(0.0f, std::min(x, v.canvas->width() - menu_.box.w - 2));
        menu_.box.y = std::max(0.0f, std::min(y, v.canvas->height() - menu_.box.h - 2));
    }
    menu_.on = &v;
    if (menu_.lit >= 0) lightMenu(menu_.lit);
    dirty_ = true;
}

void App::lightMenu(int item) {
    menu_.lit = std::clamp(item, 0, static_cast<int>(menu_.items.size()) - 1);
    menu_.first = std::clamp(menu_.first, menu_.lit - menu_.shown + 1, menu_.lit);
    if (const auto& light = menu_.items[static_cast<size_t>(menu_.lit)].light) light();
    dirty_ = true;
}

void App::stepMenu(int by) {
    const int n = static_cast<int>(menu_.items.size());
    int at = menu_.lit < 0 && by < 0 ? 0 : menu_.lit;
    for (int i = 0; i < n; ++i) {
        at = (at + by + n) % n;
        if (menu_.items[static_cast<size_t>(at)].live()) { lightMenu(at); return; }
    }
}

void App::slideMenu(float to) {
    Menu::Item& it = menu_.items[static_cast<size_t>(menu_.lit)];
    it.at = to < 0.04f ? 0 : std::min(to, 1.0f);                 // the end is easy to find
    it.slide(it.at);
    dirty_ = true;
}

bool App::lucky(float oneIn) { return std::uniform_real_distribution<float>(0, 1)(dice_) < uncle_ / oneIn; }

bool App::speak(const unsigned char* clip, unsigned size) {
    if (!sound_ || volume_ <= 0) return false;
    std::vector<float> words = decodeClip(clip, size, engine_->rate());
    if (words.empty()) return false;
    engine_->speak(std::move(words));
    now_.spoken = true;
    if (silent_) { SDL_ResumeAudioStreamDevice(sound_); silent_ = false; }
    quietSince_ = 0;
    return true;
}

void App::openUncle(View& v, float x, float y) {
    closeMenu();
    menu_ = {};
    const auto often = [](float at) -> std::string {
        if (at <= 0) return "Never, unless you wake him";
        return "About 1 start in " + std::to_string(std::lround(kWelcomeOneIn / at)) + ", and 1 skip in " + std::to_string(std::lround(kSkipOneIn / at));
    };
    menu_.items.push_back({"Back", [this, &v, x, y] { openSettings(v, x, y); }, {}});
    menu_.items.push_back({"Wake Uncle Tallest", [this] {
        if (!speak(kWelcome, kWelcomeSize)) say(sound_ ? "Turn the volume up first" : "There's no sound device to play on");
    }});
    menu_.items.push_back({"How often he speaks up by himself:"});
    Menu::Item s;
    s.at = uncle_;
    s.slide = [this, often](float at) { uncle_ = at; menu_.items.back().label = often(at); };
    menu_.items.push_back(std::move(s));
    menu_.items.push_back({often(0.1f)});        // about as long as it gets, for the width
    placeMenu(v, x, y);
    menu_.items.back().label = often(uncle_);
}

void App::closeMenu() {
    if (!menu_.on) return;
    menu_.on = nullptr;
    hanging_.reset();
    for (const Skin& k : skins_) if (k.name == skin_) look_ = k.look;     // back from any that was only being tried
    dirty_ = true;
}

void App::pick(int item) {
    const auto press = menu_.items[static_cast<size_t>(std::clamp(item, 0, static_cast<int>(menu_.items.size()) - 1))].press;
    closeMenu();
    press();
}

void App::wear(std::string skin) {
    skins_ = findSkins(home() + "skins");
    auto k = std::find_if(skins_.begin(), skins_.end(), [&](const Skin& s) { return s.name == skin; });
    if (k == skins_.end()) k = skins_.begin();
    skin_ = k->name;
    look_ = k->look;
    if (!k->trouble.empty()) say(k->name + ": " + k->trouble);
    if (main_.canvas) fit();
    dirty_ = true;
}

void App::nextSkin(int by) {
    if (skins_.empty()) return;
    const int n = static_cast<int>(skins_.size());
    const auto k = std::find_if(skins_.begin(), skins_.end(), [&](const Skin& s) { return s.name == skin_; });
    wear(skins_[static_cast<size_t>((static_cast<int>(k - skins_.begin()) + by + n) % n)].name);
    if (note_.compare(0, skin_.size(), skin_) != 0) say("Skin: " + skin_);
}

// A copy of the one you're wearing, in a file of its own, shown to you so you can edit it.
void App::openModules(View& v, float x, float y) {
    closeMenu();
    menu_ = {};
    menu_.items.push_back({"Back", [this, &v, x, y] { openSettings(v, x, y); }, {}});
    for (const ProgramInfo& p : findPrograms()) {
        const bool on = std::any_of(helpers_.begin(), helpers_.end(), [&](const auto& h) { return h->info.id == p.id; });
        menu_.items.push_back({(on ? "Turn off " : "Turn on ") + p.name, [this, on, p, &v, x, y] {
            const auto yes = agreed_.find(p.id);
            if (on) turnOff(p.id);
            else if (p.told().empty() || (yes != agreed_.end() && yes->second == p.told())) turnOn(p.id);
            else askFirst(v, x, y, p);
        }, {}});
    }
    menu_.items.push_back({"Make your own...", [this] {
        if (!SDL_OpenURL("https://github.com/utp-products/kwomo/tree/main/modules")) say("Can't open the page: " + std::string(SDL_GetError()));
    }, {}});
    menu_.lit = 1;
    placeMenu(v, x, y);
}

// Before a module that says it goes online is turned on for the first time, or once what it says has changed.
void App::askFirst(View& v, float x, float y, const ProgramInfo& p) {
    closeMenu();
    menu_ = {};
    const auto words = [&](const std::string& s) { menuWords(v, s); };
    const auto before = agreed_.find(p.id);
    words(p.name + (before == agreed_.end() || before->second.empty() ? " goes online. It says it sends " : " has changed what it says it sends. Now it's ") + (p.sends.empty() ? "something, but not what" : p.sends) + (p.reaches.empty() ? "." : ", to " + p.reaches + "."));
    if (!p.limited) words("That's its own word. kWomo can't check it.");
    else if (p.reaches.empty()) words("It hasn't named a site, so kWomo won't let it reach any.");
    else words("kWomo won't let it reach anywhere else, but can't check what it sends.");
    menu_.items.push_back({"Turn on", [this, id = p.id, told = p.told()] { agreed_[id] = told; turnOn(id); }, {}});
    menu_.items.push_back({"Not now", [] {}, {}});
    placeMenu(v, x, y);                          // nothing is lit, so Enter by itself doesn't say yes
}

void App::turnOn(const std::string& id, int wide, int tall) {
    for (const ProgramInfo& p : findPrograms()) {
        if (p.id != id) continue;
        auto h = std::make_unique<Helper>();
        h->info = p;
        if (wide > 0 && tall > 0) { h->wide = std::clamp(wide, kLeast, 4000); h->tall = std::clamp(tall, 120, 4000); }
        const std::string own = home() + "module-files/" + p.id; // apart from the module itself, so replacing that loses nothing
        std::error_code ec;
        fs::create_directories(fs::u8path(own), ec);
        std::string why;
        if (!h->program.start(p, why)) { say("Can't start " + p.name + ": " + why); return; }
        const char* version = SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING);
        h->program.send("{\"event\":\"hello\",\"kwomo\":" + quoted(version ? version : "") + ",\"api\":1,\"can\":[\"list\"],\"files\":" + quoted(own) + "}");
        helpers_.push_back(std::move(h));
        toldTrack_.clear();                      // says it all again, which does the others no harm
        lively_ = SDL_GetTicks() + 5000;
        return;
    }
    say("The module " + id + " isn't there any more");
}

// Closes its window, minding what else was looking at it.
void App::shut(Helper& h) {
    if (!h.view.canvas) return;
    if (menu_.on == &h.view) closeMenu();
    if (heldIn_ == &h.view) { held_ = None; heldIn_ = nullptr; }
    h.wide = static_cast<int>(h.view.canvas->width());
    h.tall = static_cast<int>(h.view.canvas->height());
    h.view = {};
}

void App::turnOff(const std::string& id, const std::string& why) {
    const auto h = std::find_if(helpers_.begin(), helpers_.end(), [&](const auto& k) { return k->info.id == id; });
    if (h == helpers_.end()) return;
    say((*h)->info.name + (why.empty() ? " is off" : " is off: " + why));
    shut(**h);
    helpers_.erase(h);
}

void App::tell(const std::string& line) {
    for (const auto& h : helpers_) h->program.send(line);
    lively_ = std::max(lively_, SDL_GetTicks() + 2000);
}

std::string App::trackLine() const {
    if (current_ < 0) return "{\"event\":\"track\"}";
    const Track& t = list_.at(current_);
    return "{\"event\":\"track\"," + aboutSong(t, now_.length > 0 ? now_.length : t.seconds) + '}';
}

void App::helpersHear() {
    if (helpers_.empty()) return;
    const bool fresh = toldTrack_.empty();
    char at[32];
    std::snprintf(at, sizeof at, "%.3f}", now_.seconds);
    if (now_.id && current_ < 0 && !fresh) {}    // taken off the list while it plays: nothing new to say about it
    else if (const std::string track = trackLine(); track != toldTrack_) {
        if (current_ >= 0) tell(track);
        toldTrack_ = track;
    }
    if (fresh || now_.state != toldState_) {
        toldState_ = now_.state;
        tell(now_.state == Now::Stopped ? "{\"event\":\"stopped\"}" : std::string("{\"event\":\"") + (now_.state == Now::Playing ? "playing" : "paused") + "\",\"at\":" + at);
        told_ = static_cast<long>(now_.seconds);
    }
    if (const long s = static_cast<long>(now_.seconds); now_.id && s != told_) {
        told_ = s;
        for (const auto& h : helpers_) h->program.send(std::string("{\"event\":\"time\",\"at\":") + at);
    }
}

bool App::helpersSpeak() {
    bool turned = false;
    for (size_t i = 0; i < helpers_.size();) {
        Helper& h = *helpers_[i];
        if (!h.program.listen([&](const std::string& line) { obey(h, line); })) { turnOff(std::string(h.info.id), std::string(h.program.why())); continue; }
        if (h.view.canvas) turned |= h.gliding || h.lit != litLine(h);
        ++i;
    }
    return turned;
}

void App::obey(Helper& h, const std::string& line) {
    lively_ = std::max(lively_, SDL_GetTicks() + 2000);
    Json j;
    if (!readJson(line, j) || j.kind != Json::Object) { SDL_Log("%s: %s", h.info.name.c_str(), line.c_str()); return; }      // most likely someone finding a bug
    const std::string what = j.textOf("do");
    const auto number = [&](const char* k, double& v) { const Json* n = j.get(k); if (!n || n->kind != Json::Number) return false; v = n->number; return true; };
    double v = 0;
    if (what == "show") show(h, j);
    else if (what == "hide") shut(h);
    else if (what == "list") { if (!number("from", v)) v = 0; h.program.send(listLine(list_, v)); }
    else if (what == "say") say(h.info.name + ": " + j.textOf("text"));
    else if (what == "play") { if (now_.state != Now::Playing && !list_.empty()) playPause(); }
    else if (what == "pause") { if (now_.state == Now::Playing) playPause(); }
    else if (what == "next") step(1, false);
    else if (what == "previous") step(-1, false);
    else if (what == "seek" && number("at", v)) { if (now_.id) engine_->seek(std::clamp(v, 0.0, std::max(0.0, now_.length))); }
    else if (what == "volume" && number("to", v)) setVolume(static_cast<float>(std::clamp(v, 0.0, 1.0)));
    if (what == "play" || what == "pause" || what == "next" || what == "previous") now_ = engine_->now();
}

void App::show(Helper& h, const Json& j) {
    h.title = j.textOf("title");
    h.lines.clear();
    h.timed = false;
    if (const Json* lines = j.get("lines")) for (const Json& l : lines->list) {
        const Json* at = l.get("at");
        const bool timed = at && at->kind == Json::Number;
        std::string text = l.kind == Json::Text ? l.text : l.textOf("text");
        for (char& c : text) if (static_cast<unsigned char>(c) < 32) c = ' ';
        h.lines.push_back({timed ? std::max(0.0, at->number) : -1, std::move(text)});
        h.timed |= timed;
        if (h.lines.size() >= 20000) break;
    }
    h.width = 0;
    h.scroll = 0;
    h.lit = -1;
    h.yours = 0;
    h.gliding = false;
    if (!h.view.canvas) {
        auto c = std::make_unique<Canvas>((h.info.name + " - kWomo").c_str(), h.wide, h.tall);
        if (!c->ok()) { say("Can't open another window"); return; }
        SDL_SetWindowMinimumSize(c->window(), c->toWindow(kLeast), c->toWindow(120));
        h.view.canvas = std::move(c);
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");      // the player keeps the keyboard
        SDL_ShowWindow(h.view.canvas->window());
        SDL_ResetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN);
    }
    dirty_ = true;
}

// The one being sung, or -1.
int App::litLine(const Helper& h) const {
    int lit = -1;
    double best = -1;
    const double t = heard() + 0.05;
    if (h.timed && now_.id) for (size_t i = 0; i < h.lines.size(); ++i)
        if (h.lines[i].at >= 0 && h.lines[i].at <= t && h.lines[i].at >= best) { best = h.lines[i].at; lit = static_cast<int>(i); }
    return lit;
}

void App::drawHelper(Helper& h) {
    constexpr float kSize = 17, kLine = 25, kSide = 18;
    Canvas& c = *h.view.canvas;
    View& v = h.view;
    v.hot.clear();
    c.begin(look_.back);
    const Box b{kPad, kPad, c.width() - 2 * kPad, c.height() - 2 * kPad};
    c.fill(b, look_.glass);
    c.frame(b, look_.line);
    const float room = b.w - 2 * kSide;
    if (h.width != room) {                       // fold the long ones
        h.width = room;
        h.rows.clear();
        for (size_t i = 0; i < h.lines.size(); ++i) {
            std::istringstream words(h.lines[i].text);
            std::string row;
            for (std::string w; words >> w;) {
                const std::string more = row.empty() ? w : row + ' ' + w;
                if (!row.empty() && c.textWidth(more, kSize) > room) { h.rows.push_back({static_cast<int>(i), row}); row = w; }
                else row = more;
            }
            h.rows.push_back({static_cast<int>(i), row});
        }
    }
    const auto mixed = [&](float much) {
        const auto one = [&](Uint8 x, Uint8 y) { return static_cast<Uint8>(static_cast<float>(x) * much + static_cast<float>(y) * (1 - much)); };
        return SDL_Color{one(look_.lit.r, look_.glass.r), one(look_.lit.g, look_.glass.g), one(look_.lit.b, look_.glass.b), 255};
    };
    float top = b.y + 10;
    if (!h.title.empty()) {
        c.text(h.title, {b.x + kSide, top, room, 22}, 14, look_.warm);
        top += 30;
    }
    const Box page{b.x + 1, top, b.w - 2, std::max(0.0f, b.y + b.h - top - 6)};
    const float tall = static_cast<float>(h.rows.size()) * kLine, last = std::max(0.0f, tall - page.h);
    const Uint64 t = SDL_GetTicks();
    const int before = h.lit;
    h.lit = litLine(h);
    h.gliding = false;
    if (h.timed && t >= h.yours) {               // keep the one being sung near the middle
        const auto r = std::find_if(h.rows.begin(), h.rows.end(), [&](const Helper::Row& k) { return k.line == h.lit; });
        const float to = r == h.rows.end() ? 0 : std::clamp((static_cast<float>(r - h.rows.begin()) + 0.5f) * kLine - page.h * 0.42f, 0.0f, last);
        const float dt = static_cast<float>(std::min<Uint64>(t - h.drawn, 50));
        if (before < 0 || std::abs(to - h.scroll) < 0.5f) h.scroll = to;
        else { h.scroll += (to - h.scroll) * std::min(1.0f, dt / 110); h.gliding = true; }
    }
    h.drawn = t;
    h.scroll = std::clamp(h.scroll, 0.0f, last);
    c.clip(page);
    for (int i = std::max(0, static_cast<int>(h.scroll / kLine)); i < static_cast<int>(h.rows.size()); ++i) {
        const Box r{b.x + kSide, page.y + static_cast<float>(i) * kLine - h.scroll, room, kLine};
        if (r.y >= page.y + page.h) break;
        const Helper::Row& k = h.rows[static_cast<size_t>(i)];
        const double at = h.lines[static_cast<size_t>(k.line)].at;
        const bool lit = k.line == h.lit;
        if (lit && !k.text.empty()) c.fill({b.x + 7, r.y + 4, 3, kLine - 8}, look_.warm);        // so it isn't only a matter of color
        const Box touch{b.x, std::max(r.y, page.y), b.w, std::min(r.y + kLine, page.y + page.h) - std::max(r.y, page.y)};
        const bool over = at >= 0 && touch.has(v.mx, v.my);
        c.text(k.text, r, kSize, !h.timed || lit || over ? look_.lit : mixed(0.72f));
        if (at >= 0) v.hot.push_back({Hot::Button, touch, Number + k.line, [this, &h, at] {
            const Uint64 click = SDL_GetTicks();
            if (h.wanted < 0 || click - h.clicked > 450) { h.wanted = at; h.clicked = click; return; }
            if (now_.id) engine_->seek(std::min(h.wanted, std::max(0.0, now_.length)));      // the one first clicked, even if the lines have moved on
            h.wanted = -1;
            h.yours = 0;
        }, {}, -1});
    }
    c.unclip();
    if (last > 0) {
        const float s = std::max(24.0f, page.h * page.h / tall);
        c.fill({b.x + b.w - 5, page.y + (page.h - s) * h.scroll / last, 3, s}, mixed(0.5f));
    }
    if (menu_.on == &v && !hanging_) drawMenu(c, menu_.box);
    c.end();
}

void App::makeSkin() {
    const auto k = std::find_if(skins_.begin(), skins_.end(), [&](const Skin& s) { return s.name == skin_; });
    if (k == skins_.end() || home().empty()) return;
    const auto taken = [&](const std::string& n) {
        return std::any_of(skins_.begin(), skins_.end(), [&](const Skin& s) { return s.name == n; });
    };
    std::string name = "My skin";
    for (int i = 2; taken(name); ++i) name = "My skin " + std::to_string(i);
    std::istringstream in(k->text);
    std::string out, line;
    while (std::getline(in, line)) if (line.compare(0, 4, "name") != 0) out += line + '\n'; else out += "name = " + name + '\n';
    std::error_code ec;
    const fs::path folder = fs::u8path(home() + "skins"), file = folder / fs::u8path(name + ".txt");
    fs::create_directories(folder, ec);
    if (!fs::exists(file, ec)) std::ofstream(file, std::ios::binary) << out;
    if (!fs::exists(file, ec)) { say("Couldn't make " + file.u8string()); return; }
    wear(name);
    say("Edit " + name + ".txt, then click back here");
    showInFolder(file.u8string());
}

// Most Linux and BSD file managers will open the folder with the file picked out, if asked this way.
void App::showInFolder(const std::string& path) {
    if (shower_.joinable()) shower_.join();
    shower_ = std::thread([this, path] {
        bool shown = false;
#if defined(SDL_PLATFORM_UNIX) && !defined(SDL_PLATFORM_APPLE)
        std::string uri = "array:string:";
        for (const char c : fileUri(path)) c == ',' ? uri += "%2C" : uri += c;     // dbus-send would split it there
        const char* ask[] = {"dbus-send", "--session", "--print-reply", "--reply-timeout=5000", "--dest=org.freedesktop.FileManager1",
                             "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1.ShowItems", uri.c_str(), "string:", nullptr};
        const SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, ask);
        SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
        SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
        if (SDL_Process* asked = SDL_CreateProcessWithProperties(p)) {
            int code = 1;
            shown = SDL_WaitProcess(asked, true, &code) && code == 0;
            SDL_DestroyProcess(asked);
        }
        SDL_DestroyProperties(p);
#elif defined(SDL_PLATFORM_WINDOWS)
        // Explorer reads its own command line, and wants the name in quotes but not the rest. No Windows file name has a quote in it.
        const std::string line = "explorer.exe /select,\"" + fs::u8path(path).make_preferred().u8string() + '"';
        const SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetStringProperty(p, SDL_PROP_PROCESS_CREATE_CMDLINE_STRING, line.c_str());
        if (SDL_Process* asked = SDL_CreateProcessWithProperties(p)) { shown = true; SDL_DestroyProcess(asked); }
        SDL_DestroyProperties(p);
#endif
        if (shown) return;
        SDL_Event e{};
        e.type = events_;
        e.user.code = Unshown;
        auto* t = new Tell;
        t->text = path;
        e.user.data1 = t;
        if (!SDL_PushEvent(&e)) delete t;
    });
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
    marked_.clear();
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
    keep();
    engine_->stop();
    now_ = {};
    list_.clear();
    listChanged();
    say("Cleared. Ctrl+Z puts it back");
}

App::Past App::present() const {
    return {list_.ids(), list_.name(), selected_ < list_.size() ? list_.at(selected_).id : 0};
}

void App::keep(bool nudging) {
    remember_ = true;                            // you're working on it now, so it's yours
    if (nudging && nudging_) return;
    nudging_ = nudging;
    future_.clear();
    past_.push_back(present());
    if (past_.size() <= 100) return;
    past_.erase(past_.begin(), past_.begin() + 50);
    std::unordered_set<unsigned> wanted;
    for (const Past& p : past_) wanted.insert(p.ids.begin(), p.ids.end());
    list_.forget(wanted);
}

void App::turnBack(std::vector<Past>& from, std::vector<Past>& to, const std::string& done, const std::string& none) {
    if (from.empty()) { say(none); return; }
    to.push_back(present());
    const Past p = std::move(from.back());
    from.pop_back();
    list_.restore(p.ids, p.name);
    if (now_.id && list_.find(now_.id) < 0) { engine_->stop(); now_ = {}; }     // it belonged to the list that just left
    marked_.clear();
    nudging_ = false;
    remember_ = true;
    listChanged();
    if (const int i = list_.find(p.on); i >= 0 && rowOf(i) >= 0) { select(i); anchor_ = i; }
    say(done);
}

void App::clearRepeats() {
    if (!repeats_) { say("No song is listed twice in a row"); return; }
    keep();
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
    adder_ = std::thread([this, paths = std::move(toAdd_), instead = instead_, play = playNew_] {
        auto* t = new Tell;
        t->id = instead;
        t->play = play;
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
    playNew_ = false;
}

void App::playAt(int i) {
    if (shuffle_ && i >= 0 && i < list_.size()) {    // slip it in next, so nothing still to come is passed over
        const unsigned id = list_.at(i).id;
        if (id != now_.id) {
            order_.erase(std::remove(order_.begin(), order_.end(), id), order_.end());
            const auto at = std::find(order_.begin(), order_.end(), here());
            order_.insert(at == order_.end() ? order_.begin() : at + 1, id);
            queueUp();
        }
    }
    if (!upNext_.empty() && i >= 0 && i < list_.size()) {        // chosen now, so it isn't waiting any more
        const auto waiting = std::find(upNext_.begin() + (nextOn_ ? 1 : 0), upNext_.end(), list_.at(i).id);
        if (waiting != upNext_.end()) { upNext_.erase(waiting); queueUp(); }
    }
    sound(i);
}

void App::listen(Instance& instance) {
    instance.listen([type = events_](std::vector<std::string> files) {
        auto* t = new Tell;
        t->files = std::move(files);
        SDL_Event e{};
        e.type = type;
        e.user.code = Passed;
        e.user.data1 = t;
        if (!SDL_PushEvent(&e)) delete t;
    });
}
void App::handed(const std::vector<std::string>& files) {
    SDL_RestoreWindow(main_.canvas->window());
    SDL_RaiseWindow(main_.canvas->window());        // Wayland may only mark it as wanting you
    SDL_FlashWindow(main_.canvas->window(), SDL_FLASH_BRIEFLY);
    if (files.empty()) return;
    closeMenu();
    if (isWhole(files)) { addFiles(files, true); return; }
    if (files.size() == 1)                          // already in the list: just play it
        for (int i = 0; i < list_.size(); ++i)
            if (list_.at(i).path == files[0]) {
                if (finding_) closeFind();
                playAt(i);
                return;
            }
    playNew_ = true;
    addFiles(files);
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

void App::step(int by, bool byHand) {
    if (current_ < 0) { select(selected_ + by); return; }
    const int at = static_cast<int>(std::find(plays_.begin(), plays_.end(), now_.id) - plays_.begin());
    int to = at + by;
    if (loop_ == Engine::All) to = (to + list_.size()) % list_.size();
    if (by < 0 && (now_.seconds > 3 || to < 0)) { engine_->seek(0); return; }
    if (to >= list_.size()) return;
    const bool paused = now_.state == Now::Paused;
    sound(list_.find(plays_[static_cast<size_t>(to)]));
    if (paused) engine_->pause(true);
    else if (by > 0 && byHand && !stirred_ && lucky(kSkipOneIn)) stirred_ = speak(kSkip, kSkipSize);      // "'m up." The next song waits for him
}

void App::select(int i) {
    selected_ = std::clamp(i, 0, std::max(0, list_.size() - 1));
    const View& v = popped_.canvas ? popped_ : main_;
    const float t = static_cast<float>(std::max(0, rowOf(selected_))) * kRow, h = v.list.h - 2;
    if (t < scroll_) scroll_ = t;
    else if (h > 0 && t + kRow > scroll_ + h) scroll_ = t + kRow - h;
    if (!list_.empty() && !list_.at(selected_).trouble.empty()) say("Won't play: " + list_.at(selected_).trouble);
}

void App::removeChosen() {
    const std::vector<int> all = chosen();
    if (all.empty()) return;
    keep();
    const auto going = [&](unsigned id) { return std::binary_search(all.begin(), all.end(), list_.find(id)); };
    const bool was = current_ >= 0 && going(now_.id), playing = was && now_.state == Now::Playing;
    const int row = rowOf(all.front());
    unsigned next = 0;
    if (playing) for (auto p = std::find(plays_.begin(), plays_.end(), now_.id); p != plays_.end(); ++p) if (!going(*p)) { next = *p; break; }
    if (!upNext_.empty() && resume_ && going(resume_)) {         // carry on from the one before it instead
        auto p = std::find(plays_.begin(), plays_.end(), resume_);
        while (p != plays_.begin() && (p == plays_.end() || going(*p))) --p;
        resume_ = p == plays_.end() || going(*p) ? 0 : *p;
    }
    list_.remove(all);
    marked_.clear();
    if (was) { engine_->stop(); now_ = {}; }
    listChanged();
    if (next) sound(list_.find(next));
    if (rows()) selectRow(row);
    if (all.size() > 1) say("Removed " + std::to_string(all.size()) + ". Ctrl+Z puts them back");
}

void App::moveChosen(int by) {
    const std::vector<int> all = chosen();
    if (finding_ || all.empty()) return;
    const int to = by < 0 ? all.front() - 1 : all.back() + 1;
    if (to < 0 || to >= list_.size()) return;
    keep(true);
    const unsigned id = list_.at(selected_).id;
    list_.gather(all, to, by > 0);
    listChanged();
    select(list_.find(id));
    anchor_ = selected_;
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
    const std::string file = settingsFile();
    if (file.empty()) return;
    std::ifstream in(fs::u8path(file));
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
        if (k == "left") { left_ = static_cast<int>(v); placed_ = true; }
        if (k == "top") top_ = static_cast<int>(v);
        if (k == "track") selected_ = static_cast<int>(v);
        if (k == "module") {                     // its window's size, then its name
            std::istringstream m(line.substr(eq + 1));
            Wanted w;
            if (m >> w.wide >> w.tall && std::getline(m >> std::ws, w.id)) wanted_.push_back(w);
        }
        if (k == "agreed")                       // to what a module said it sends
            if (const size_t tab = line.find('\t', eq); tab != std::string::npos) agreed_[line.substr(eq + 1, tab - eq - 1)] = line.substr(tab + 1);
        if (k == "skin") skin_ = line.substr(eq + 1);
        if (k == "beat") onBeat_ = v != 0;
        if (k == "fade") fade_ = static_cast<int>(std::clamp(v, 0.0, 2.0));
        if (k == "uncle") uncle_ = static_cast<float>(std::clamp(v, 0.0, 1.0));
        if (k == "welcomed") welcomed_ = static_cast<int>(v);
        if (k == "answered_default") askedDefault_ = v != 0;
        if (k == "before")                       // what opened a kind of file before kWomo
            if (const size_t tab = line.find('\t', eq); tab != std::string::npos) before_[line.substr(eq + 1, tab - eq - 1)] = line.substr(tab + 1);
        if (k == "shuffle") shuffle_ = v != 0;
        if (k == "repeat") loop_ = v == 1 ? Engine::All : v == 2 ? Engine::One : Engine::Once;
    }
}

void App::saveSettings() {
    const std::string file = settingsFile();
    if (file.empty()) return;
    const bool alone = folded_ || popped_.canvas;
    makeRoom(file);
    std::ofstream out(fs::u8path(file));
    out << "volume=" << volume_ << "\nwidth=" << static_cast<int>(main_.canvas ? main_.canvas->width() : 420)
        << "\nheight=" << (alone || !main_.canvas ? tall_ : static_cast<int>(main_.canvas->height())) << "\nfolded=" << (folded_ ? 1 : 0)
        << "\ntrack=" << (!remember_ ? lastTrack_ : current_ >= 0 ? current_ : selected_)
        << "\nshuffle=" << (shuffle_ ? 1 : 0) << "\nrepeat=" << static_cast<int>(loop_) << "\nskin=" << skin_
        << "\nbeat=" << onBeat_ << "\nfade=" << fade_ << "\nuncle=" << uncle_ << "\nwelcomed=" << welcomed_ << "\nanswered_default=" << askedDefault_ << '\n';
    for (const auto& b : before_) out << "before=" << b.first << '\t' << b.second << '\n';
    for (const auto& h : helpers_)
        out << "module=" << (h->view.canvas ? static_cast<int>(h->view.canvas->width()) : h->wide) << ' '
            << (h->view.canvas ? static_cast<int>(h->view.canvas->height()) : h->tall) << ' ' << h->info.id << '\n';
    for (const auto& a : agreed_) if (!a.second.empty()) out << "agreed=" << a.first << '\t' << a.second << '\n';
    int x = 0, y = 0;                            // Wayland keeps windows' places to itself
    const char* driver = SDL_GetCurrentVideoDriver();
    if (main_.canvas && driver && std::string(driver) != "wayland" && SDL_GetWindowPosition(main_.canvas->window(), &x, &y)
        && !(SDL_GetWindowFlags(main_.canvas->window()) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN)))
        out << "left=" << x << "\ntop=" << y << '\n';
    if (remember_) {
        const std::string last = lastFile("last.xspf");
        makeRoom(last);
        list_.save(last);
    }
}

} // namespace kwomo
