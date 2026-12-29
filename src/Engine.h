#pragma once
// Plays a queue of files as one unbroken stream. A thread reads and decodes ahead into a buffer; the sound card
// only ever takes from that buffer, so a slow disk has seconds to recover before anyone hears it.
//
// The engine knows nothing about windows or sound cards. Something calls pull() whenever it needs more sound.

#include "Decoder.h"

#include <array>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct SDL_AudioStream;

namespace kwomo {

struct Item {
    unsigned id = 0;
    std::string path;
};

struct Now {
    enum State { Stopped, Paused, Playing } state = Stopped;
    unsigned id = 0;                             // what is being heard, not what is being read ahead
    double seconds = 0;
    double length = 0;
    int kbps = 0;
    Format format;
    std::array<float, 2> peak{};                 // left and right, 0 to 1
    std::array<float, 2> level{};                // how loud it sounds: an average, where the loudest steady tone is 1
    std::array<bool, 2> clipped{};               // the recording itself is cut off flat at the top
    bool spoken = false;                         // someone is speaking, whatever the music is doing
    std::array<float, 2> needle{};               // where a VU meter's would be: 1 is 0 VU
};

class Engine {
public:
    explicit Engine(int rate, double ahead = 5.0);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Called from the engine's thread, never while it holds its lock.
    std::function<void(unsigned id, double seconds)> onLength;
    std::function<void(unsigned id, const std::string& why)> onTrouble;
    std::function<void()> onEnd;

    enum Loop { Once, All, One };                // at the end: stop, start again, or play this track for ever
    void setQueue(std::vector<Item> queue, Loop loop = Once);
    void play(unsigned id, double from = 0);
    void pause(bool on);
    void stop();
    void seek(double seconds);
    void setVolume(float v);                     // 0 to 1, as the ear hears it
    // Seconds; 0 is none. skip: play() lets what was on die away before the next begins. end: each track dies away as it finishes.
    void setFade(double skip, double end);
    void setZero(float db);                      // how loud a steady tone puts the needles on 0 VU, in dB below the loudest there is
    // Someone speaks: one channel, at rate(). Whatever is playing waits, and carries on from the same place. Anything you do
    // to the music in the meantime hushes them.
    void speak(std::vector<float> words);

    // A real needle has weight, so it trails the music. This moves it just as it would, but starts it early enough to land on
    // the beat: the sound it needs is already waiting in the buffer.
    void setOnBeat(bool on);

    Now now();
    int rate() const { return rate_; }
    uint64_t gaps();                             // times the buffer ran dry while playing; should stay 0

    // Fills `frames` stereo frames, with silence if there's nothing to play.
    void pull(float* out, int frames);

private:
    struct Mark {                                // from this point in the stream, this is what's heard
        uint64_t at;
        unsigned id;
        double from;
        Format format;
    };
    struct Rate { uint64_t at; int kbps; };

    void run();
    void restart(unsigned id, double from);      // needs the lock
    void fadeOut();                              // needs the lock
    void leave();                                // needs the lock; keeps what's playing, to fade it before what's next
    void cutLeaving();                           // needs the lock; ends that fade at once, without a click
    unsigned after(unsigned id) const;
    unsigned following(unsigned id, bool gave);  // after(), for the reader: gives up on a loop with no sound in it
    size_t place(unsigned id) const;             // in queue_, or its size
    mutable size_t near_ = 0;           // needs the lock; 0 at the end
    double heardAt() const;                      // needs the lock
    uint64_t held() const { return written_ - played_; }

    const int rate_;
    const uint64_t room_;                        // frames the buffer holds
    std::vector<float> ring_;
    uint64_t written_ = 0, played_ = 0;          // frames since the engine started

    std::mutex m_;
    std::condition_variable wake_;
    std::vector<Item> queue_;
    Loop loop_ = Once;
    size_t barren_ = 0;                          // tracks in a row that gave nothing
    bool gave_ = false;                          // whether this one has given something
    std::deque<Mark> marks_;
    std::deque<Rate> rates_;
    bool playing_ = false, active_ = false, ended_ = true, quit_ = false;
    unsigned want_ = 0;                          // what the reader should open next
    double wantFrom_ = 0;
    unsigned reading_ = 0;
    uint64_t turn_ = 0;                          // goes up when anything already read ahead is stale
    uint64_t gaps_ = 0;
    bool primed_ = false;

    float volume_ = 1, gain_ = 0;
    std::array<float, 2> last_{}, peak_{}, needle_{}, speed_{}, power_{}, level_{}, clip_{};
    std::array<int, 2> flat_{};                  // samples in a row at the very top
    uint64_t early_ = 0;                         // frames the needles are ahead of what's heard
    float zero_ = 0.5f * 0.63662f;               // a tone at -6 dB, averaged
    std::vector<float> tail_;                    // the last moment of what was playing before a jump, fading out
    size_t tailAt_ = 0;
    double skipFade_ = 0, endFade_ = 0;
    std::vector<float> leaving_;                 // the song that was skipped, while it fades. The next one waits
    size_t leavingAt_ = 0;
    float leavingGain_ = 0;
    std::vector<float> voice_;
    size_t voiceAt_ = 0;
    float voiceGain_ = 0;
    bool hush_ = false;
    std::thread thread_;
};

} // namespace kwomo
