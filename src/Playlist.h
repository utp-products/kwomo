#pragma once
// A list of files, and the XSPF and M3U files that hold one. Nothing here knows about sound or windows.

#include <algorithm>
#include <atomic>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kwomo {

struct Track {
    std::string path;
    std::string title;         // from its tags, or the list it came in, or its file name
    std::string artist, album;
    double seconds = 0;        // 0 until known
    int number = 0;            // its place on the album, and where its cover is: kept from the list, for the next player
    std::string image;
    std::string trouble;       // why it wouldn't play, if it wouldn't
    unsigned id = 0;           // stays the same when the list is reordered

    std::string label() const { return artist.empty() ? title : artist + " - " + title; }
};

class Playlist {
public:
    const std::vector<Track>& tracks() const { return tracks_; }
    int size() const { return static_cast<int>(tracks_.size()); }
    bool empty() const { return tracks_.empty(); }
    Track& at(int i) { return tracks_[static_cast<size_t>(i)]; }
    const Track& at(int i) const { return tracks_[static_cast<size_t>(i)]; }
    int find(unsigned id) const;                 // -1 if it's gone

    // A file, a folder (everything in it, in order), or a playlist. Returns how many tracks were added.
    int add(const std::string& path);
    int add(Playlist&& other);                   // everything in it, which keeps nothing
    void stopWhen(const std::atomic<bool>* flag) { stop_ = flag; }   // gives up adding once this is true
    void remove(int i) { remove(std::vector<int>{i}); }
    void remove(const std::vector<int>& which);  // in order, lowest first; so for gather
    void gather(const std::vector<int>& which, int to, bool after);     // brings them together, just before or after this one
    // A repeat is the same file twice running. One that comes back later in the list was put there on purpose.
    int repeats() const;
    int clearRepeats(unsigned keep = 0);         // of each run, keeps this track if it's there, else the first
    void clear();
    // For undo. A track that leaves the list is kept aside, so the order it had is all there is to remember.
    std::vector<unsigned> ids() const;
    void restore(const std::vector<unsigned>& ids, const std::string& name);
    void forget(const std::unordered_set<unsigned>& except);    // drops what was kept aside, but for these
    Track* any(unsigned id);                     // in the list or kept aside; null if neither
    const std::string& name() const { return name_; }   // what the list calls itself, if it does
    double seconds() const;

    // XSPF if the name ends in .xspf, otherwise M3U8. Files beside the list are named relative to it, so both can move.
    bool save(const std::string& path) const;

private:
    int addM3u(const std::string& path, int depth);
    int addXspf(const std::string& path);
    int addFile(const std::string& path);
    std::vector<Track> tracks_;
    std::unordered_map<unsigned, Track> aside_;
    std::string name_;
    unsigned next_ = 1;
    mutable int near_ = 0;                       // where find() last looked: it is usually asked for the next one
    const std::atomic<bool>* stop_ = nullptr;
    bool stopped() const { return stop_ && *stop_; }
};

std::string fileUri(const std::string& path);    // file:///...

} // namespace kwomo
