#pragma once
// The player you see: one small window that shows less the smaller it gets, and a playlist that folds away or pops out.

#include "Canvas.h"
#include "Engine.h"
#include "Instance.h"
#include "Playlist.h"
#include "Programs.h"
#include "Skin.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace kwomo {

class App {
public:
    App();
    ~App();
    bool start(const std::vector<std::string>& files, std::string& why);
    void listen(Instance& instance);            // later launches hand their files to this one
    void run();

private:
    // A thing you can press. Built afresh each time a window is drawn.
    struct Hot {
        enum Kind { Button, Slider, Row, Bar } kind;
        Box box;
        int name;                                // which control it is, so focus survives a redraw
        std::function<void()> press;
        std::function<void(float)> slide;        // 0 to 1
        int row = -1;
    };
    struct View {
        std::unique_ptr<Canvas> canvas;
        std::vector<Hot> hot;
        Box list;
        int focus = 0;                           // the control's name, or 0
        float mx = -1, my = -1;
    };
    struct Menu {                                // the one that opens where you right-click
        struct Item {
            std::string label;
            std::function<void()> press = {}, light = {};      // light: when the mouse or keys come to it
            std::function<void(float)> slide = {};             // it's a slider, 0 to 1. With neither this nor press, it's only words
            float at = 0;
            bool live() const { return press || slide; }
        };
        View* on = nullptr;                      // null while it's shut
        Box box;
        std::vector<Item> items;
        int lit = -1;
        int first = 0, shown = 0;                // a long one scrolls
        bool sliding = false;                    // the mouse has hold of the lit one
        bool settled = false;                    // no button has been down since it opened, at some point
        bool stays = false;                      // a question kWomo asked by itself: a mouse somewhere else doesn't shut it
    };
    struct Helper {                              // a module that's a program, running, and the window it has if it wants one
        struct Line { double at; std::string text; };           // at: less than 0 if it has no time
        struct Row { int line; std::string text; };             // a line, or part of one too long for the window
        ProgramInfo info;
        Program program;
        View view;
        std::string title;
        std::vector<Line> lines;
        std::vector<Row> rows;                   // for this width
        float width = 0, scroll = 0;
        int lit = -1, wide = 380, tall = 460;
        bool timed = false, gliding = false;
        Uint64 yours = 0;                        // until then, it stays where you scrolled to
        Uint64 drawn = 0;
        double wanted = -1;                      // the time of a line clicked once. A second click goes there
        Uint64 clicked = 0;
    };
    struct Past { std::vector<unsigned> ids; std::string name; unsigned on = 0; };     // a list as it was

    enum Name { None, Seek, Prev, PlayPause, Next, Volume, FoldIt, Add, Save, Pop, List, Find, Words, Repeats, Shuffle, Loop, Open, Clear, Scroll, Tune, Number = 100 };    // Number and up: the tracks on a CD player

    void draw();
    void drawMain();
    void drawDisplay(Canvas& c, Box b, int step);
    void drawDial(Canvas& c, Box b, int channel);
    void drawTuner(Canvas& c, Box b);
    void drawCassette(Canvas& c, Box b);
    void drawHubs(Canvas& c, Box window, SDL_Color wheel);
    void drawReels(Canvas& c, Box b);
    void drawBoombox(Canvas& c, Box b);
    void drawDisc(Canvas& c, Box b);
    void drawPocket(Canvas& c, Box b);
    double heard() const;                        // where the song is, or where you are dragging it to
    float decibels(int channel) const;
    void ladder(Canvas& c, Box b, int channel);
    float displayHeight(int step) const;
    float headHeight(int step) const;
    int stepFor(float w, float h) const;
    int stepWanted(float w) const;
    void drawList(View& v, Box b);
    enum class Page { Help, Keys };
    void showPage(Page p);
    void closePage();
    void drawPage();
    float drawHelp(Canvas& c);                   // both say how tall it all is
    float drawKeys(Canvas& c);
    void drawMenu(Canvas& c, Box b);
    void button(View& v, Name n, Box b, const std::string& label, std::function<void()> press, bool strong = false);
    void iconButton(View& v, Name n, Box b, Icon i, std::function<void()> press, bool strong = false);
    void slider(View& v, Name n, Box b, float at, std::function<void(float)> slide);

    void handle(const SDL_Event& e);
    void key(View& v, const SDL_KeyboardEvent& k);
    void mouse(View& v, const SDL_Event& e);
    View* viewOf(SDL_WindowID id);

    void listChanged();
    void look();
    void addNext();
    void addFiles(const std::vector<std::string>& paths, bool instead = false);
    void playAt(int i);                          // someone chose this one
    void sound(int i);
    void playFirst();
    void openModules(View& v, float x, float y);
    void turnOn(const std::string& id, int wide = 0, int tall = 0);
    void askFirst(View& v, float x, float y, const ProgramInfo& p);
    void turnOff(const std::string& id, const std::string& why = "");
    void shut(Helper& h);
    void helpersHear();                          // tells them what has changed
    bool helpersSpeak();                         // does what they ask. True if one of their windows has to be drawn again
    void obey(Helper& h, const std::string& line);
    void show(Helper& h, const struct Json& j);
    void tell(const std::string& line);
    std::string trackLine() const;
    int litLine(const Helper& h) const;
    void drawHelper(Helper& h);
    void queueUp();
    void setShuffle(bool on);
    void nextLoop();
    void playPause();
    void step(int by, bool byHand = true);
    void removeChosen();
    void clearRepeats();
    void clearList();
    void keep(bool nudging = false);             // before changing the list, so it can be put back
    Past present() const;
    void turnBack(std::vector<Past>& from, std::vector<Past>& to, const std::string& done, const std::string& none);
    std::vector<int> chosen() const;             // what's marked, or the one you're on
    void mark(int row, bool toggle, bool range);
    void markAll();
    void openMenu(View& v, float x, float y);
    void openRoot(View& v, float x, float y);
    void openSettings(View& v, float x, float y);
    void openSkins(View& v, float x, float y);
    void openAbout(View& v, float x, float y);
    void openFading(View& v, float x, float y);
    void openDefaults(View& v, float x, float y);
    void setDefault(int kind, bool on);
    void askDefault();
    void menuWords(View& v, const std::string& s);      // words in the menu, folded to fit
    void handed(const std::vector<std::string>& files); // from a later launch
    void setFade(int how);
    void placeMenu(View& v, float x, float y);
    void lightMenu(int item);
    void stepMenu(int by);
    void slideMenu(float to);                    // the lit one
    void openUncle(View& v, float x, float y);
    bool lucky(float oneIn);                     // whether he feels like it, this time
    bool speak(const unsigned char* clip, unsigned size);
    void closeMenu();
    void wear(std::string skin);                 // a copy: finding the skins again throws the old names away
    void nextSkin(int by);
    void makeSkin();
    void pick(int item);
    void showInFolder(const std::string& path);
    void playNext();
    void moved();                                // another track is playing
    unsigned here() const { return nextOn_ ? resume_ : now_.id; }
    void openFind();
    void closeFind();
    void findAgain();
    void type(const std::string& s);
    void listen();
    int rows() const { return finding_ ? static_cast<int>(found_.size()) : list_.size(); }
    int trackAt(int row) const { return finding_ ? found_[static_cast<size_t>(row)] : row; }
    int rowOf(int track) const;
    void selectRow(int row);
    void moveChosen(int by);
    void select(int i);
    void fold(bool on);
    void popOut(bool on);
    void askOpen(bool instead);
    void askSave();
    void saveTo(const std::string& path);
    void setVolume(float v);
    void say(const std::string& s);
    void fit();
    void loadSettings();
    void saveSettings();

    std::unique_ptr<Engine> engine_;
    SDL_AudioStream* sound_ = nullptr;
    bool silent_ = false;                        // the sound card is resting
    Uint64 quietSince_ = 0;

    Look look_;                                  // on show: the skin you chose, or one being tried from the menu
    std::string skin_ = "Receiver";
    std::vector<Skin> skins_;
    Playlist list_;
    View main_, popped_, keys_;                  // keys_: the window for help or the keyboard shortcuts
    float keysScroll_ = 0, keysRoom_ = 0;        // how far down it, and how far it can go
    Page page_ = Page::Help;                     // which of the two it shows
    Now now_;
    std::vector<std::unique_ptr<Helper>> helpers_;
    struct Wanted { int wide = 0, tall = 0; std::string id; };
    std::vector<Wanted> wanted_;                 // those that were on last time
    Uint64 lively_ = 0;                          // until then, one of them may well have something to say
    long told_ = -1;                             // the second they were last told
    std::string toldTrack_;
    Now::State toldState_ = Now::Stopped;
    int current_ = -1, selected_ = 0;
    int repeats_ = 0;
    bool shuffle_ = false;
    Engine::Loop loop_ = Engine::Once;
    std::vector<unsigned> plays_;                // ids, in the order the engine has them
    std::vector<unsigned> upNext_;               // asked to play next. The first is on already if nextOn_
    bool nextOn_ = false;
    unsigned resume_ = 0;                        // where to carry on from after those
    std::vector<unsigned> order_;                // ids, in the order they'll play while shuffling
    std::mt19937 dice_{std::random_device{}()};
    bool onBeat_ = false;                        // needles that land on the beat, not trailing it as real ones do
    int fade_ = 1;                               // 0: no fading. 1: when you skip. 2: between tracks too
    float uncle_ = 1;                            // how often Uncle Tallest speaks up: 0 is never, 1 is as often as he does by himself
    int welcomed_ = 0;                           // the last edition of the welcome he has said here
    bool stirred_ = false;                       // he has woken at a skip, since kWomo was opened
    bool finding_ = false, typing_ = false;      // looking for something; the keyboard writes in the box
    std::string words_;
    int from_ = 0;                               // where you were, in case nothing turns up
    std::vector<int> found_;                     // which tracks the list is showing, while finding
    std::vector<Past> past_, future_;            // for undo and redo
    bool nudging_ = false;                       // the last change was a move by keyboard: more of the same is one step
    std::unordered_set<unsigned> marked_;        // ids picked out with Shift, Ctrl or Ctrl+A
    int anchor_ = 0;                             // where a Shift selection starts
    Menu menu_;
    std::unique_ptr<Canvas> hanging_;            // the menu's own window, where the system lets it have one
    std::map<std::string, std::string> agreed_;  // modules by id, and what each said it sends when you said yes
    std::map<std::string, std::string> before_;  // what opened each kind of file before kWomo did
    bool askedDefault_ = false;
    bool playNew_ = false;                       // play the first of what's being added
    std::thread shower_;                         // asks the file manager to show a file
    float scroll_ = 0;
    float grip_ = 0;                             // where on the scrollbar the mouse took hold
    float volume_ = 0.8f, seekTo_ = -1;
    bool folded_ = false, quit_ = false, dirty_ = true, remember_ = false, reveal_ = false;
    bool whole_ = false;                         // named a whole list or folder to start with
    bool placed_ = false;                        // knows where the window was
    int left_ = 0, top_ = 0;
    int tall_ = 0, wide_ = 0;                    // window size to go back to when unfolded
    int held_ = 0, dragRow_ = -1;                // what the mouse is holding
    bool dragged_ = false, unmark_ = false;      // it moved something; letting go without moving leaves only this one marked
    View* heldIn_ = nullptr;
    Uint64 clickAt_ = 0, pressedAt_ = 0;
    Uint8 pressed_ = 0;
    SDL_Keymod mods_ = SDL_KMOD_NONE;            // as they were when the event being handled happened
    int clickRow_ = -1;
    std::string note_;
    Uint64 noteUntil_ = 0;
    Uint32 events_ = 0;
    std::thread measurer_;                       // finds out how long the unplayed tracks are
    unsigned measured_ = 0;
    std::mutex soonLock_;                        // the track being played, whose tags can't wait their turn
    unsigned soon_ = 0;
    std::string soonPath_;
    std::thread adder_;                          // looks through folders, which can take a while on a slow drive
    std::vector<std::string> toAdd_;
    bool adding_ = false, playFirst_ = false, instead_ = false;
    int lastTrack_ = 0;                          // where the remembered list was
    std::atomic<bool> measuring_{false}, enough_{false};
};

} // namespace kwomo
