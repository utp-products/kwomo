#pragma once
// The player you see: one small window that shows less the smaller it gets, and a playlist that folds away or pops out.

#include "Canvas.h"
#include "Engine.h"
#include "Playlist.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace kwomo {

struct Look {                                    // what a skin's text file will set
    SDL_Color back{0x14, 0x10, 0x0c, 255}, panel{0x1f, 0x19, 0x13, 255}, line{0x4a, 0x3b, 0x2b, 255};
    SDL_Color text{0xff, 0xde, 0xad, 255}, soft{0xc4, 0xaa, 0x85, 255}, accent{0xd4, 0x99, 0x5a, 255}, onAccent{0x14, 0x10, 0x0c, 255};
    SDL_Color glass{0x04, 0x10, 0x0f, 255}, lit{0x8f, 0xf5, 0xdc, 255}, warm{0xff, 0xb3, 0x5c, 255}, unlit{0x2c, 0x5a, 0x51, 255}, dark{0x12, 0x34, 0x30, 255};
};

class App {
public:
    App();
    ~App();
    bool start(const std::vector<std::string>& files, std::string& why);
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
    enum Name { None, Seek, Prev, PlayPause, Next, Volume, FoldIt, Add, Save, Pop, List, Find, Words, Repeats, Shuffle, Loop, Open, Clear, Scroll };

    void draw();
    void drawMain();
    void drawDisplay(Canvas& c, Box b);
    void drawList(View& v, Box b);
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
    void queueUp();
    void setShuffle(bool on);
    void nextLoop();
    void playPause();
    void step(int by);
    void removeSelected();
    void clearRepeats();
    void clearList();
    void keepForUndo();
    void undo();
    void openFind();
    void closeFind();
    void findAgain();
    void type(const std::string& s);
    void listen();
    int rows() const { return finding_ ? static_cast<int>(found_.size()) : list_.size(); }
    int trackAt(int row) const { return finding_ ? found_[static_cast<size_t>(row)] : row; }
    int rowOf(int track) const;
    void selectRow(int row);
    void moveSelected(int by);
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

    Look look_;
    Playlist list_;
    View main_, popped_;
    Now now_;
    int current_ = -1, selected_ = 0;
    int repeats_ = 0;
    bool shuffle_ = false;
    Engine::Loop loop_ = Engine::Once;
    std::vector<unsigned> order_;                // ids, in the order they'll play while shuffling
    std::mt19937 dice_{std::random_device{}()};
    bool finding_ = false, typing_ = false;      // looking for something; the keyboard writes in the box
    std::string words_;
    int from_ = 0;                               // where you were, in case nothing turns up
    std::vector<int> found_;                     // which tracks the list is showing, while finding
    Playlist before_;                            // the list as it was, for one step back
    bool canUndo_ = false;
    float scroll_ = 0;
    float grip_ = 0;                             // where on the scrollbar the mouse took hold
    float volume_ = 0.8f, seekTo_ = -1;
    bool folded_ = false, quit_ = false, dirty_ = true, remember_ = false, reveal_ = false;
    bool whole_ = false;                         // named a whole list or folder to start with
    int tall_ = 0, wide_ = 0;                    // window size to go back to when unfolded
    int held_ = 0, dragRow_ = -1;                // what the mouse is holding
    View* heldIn_ = nullptr;
    Uint64 clickAt_ = 0;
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
