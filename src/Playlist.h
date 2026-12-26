#pragma once
// A list of files, and the M3U files that hold one. Nothing here knows about sound or windows.

#include <string>
#include <vector>

namespace kwomo {

struct Track {
    std::string path;
    std::string title;
    double seconds = 0;        // 0 until known
    std::string trouble;       // why it wouldn't play, if it wouldn't
    unsigned id = 0;           // stays the same when the list is reordered
};

class Playlist {
public:
    const std::vector<Track>& tracks() const { return tracks_; }
    int size() const { return static_cast<int>(tracks_.size()); }
    bool empty() const { return tracks_.empty(); }
    Track& at(int i) { return tracks_[static_cast<size_t>(i)]; }
    const Track& at(int i) const { return tracks_[static_cast<size_t>(i)]; }
    int find(unsigned id) const;                 // -1 if it's gone

    // A file, a folder (everything in it, in order), or an M3U list. Returns how many tracks were added.
    int add(const std::string& path);
    void remove(int i);
    void move(int from, int to);
    void clear() { tracks_.clear(); }
    double seconds() const;

    bool save(const std::string& path) const;    // M3U8, with paths relative to the list where they can be

private:
    int addList(const std::string& path, int depth);
    int addFile(const std::string& path);
    std::vector<Track> tracks_;
    unsigned next_ = 1;
};

} // namespace kwomo
