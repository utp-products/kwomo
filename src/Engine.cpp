#include "Engine.h"

#include <SDL3/SDL_audio.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace kwomo {

Engine::Engine(int rate, double ahead)
    : rate_(rate), room_(static_cast<uint64_t>(rate * ahead)), ring_(room_ * 2), thread_([this] { run(); }) {}

Engine::~Engine() {
    { std::lock_guard<std::mutex> l(m_); quit_ = true; ++turn_; }
    wake_.notify_all();
    thread_.join();
}

// Skipping through thousands of missing files asks for one after the next, so look there first.
size_t Engine::place(unsigned id) const {
    for (size_t i = near_; i < queue_.size() && i < near_ + 2; ++i) if (queue_[i].id == id) return near_ = i;
    for (size_t i = 0; i < queue_.size(); ++i) if (queue_[i].id == id) return near_ = i;
    return queue_.size();
}

unsigned Engine::after(unsigned id) const {
    const size_t i = place(id);
    if (loop_ == One && i < queue_.size()) return id;
    if (loop_ == All && i + 1 == queue_.size()) return queue_.front().id;
    return i + 1 < queue_.size() ? queue_[i + 1].id : 0;
}

unsigned Engine::following(unsigned id, bool gave) {
    barren_ = gave ? 0 : barren_ + 1;
    return loop_ != Once && barren_ >= (loop_ == One ? 1 : queue_.size()) ? 0 : after(id);
}

double Engine::heardAt() const {
    if (marks_.empty()) return 0;
    return marks_.front().from + static_cast<double>(played_ - std::min(played_, marks_.front().at)) / rate_;
}

void Engine::fadeOut() {
    if (gain_ > 0 && held() > 0) {               // let what was playing fade out over 25 ms
        const size_t n = static_cast<size_t>(std::min<uint64_t>(held(), static_cast<uint64_t>(rate_) / 40));
        std::vector<float> t(n * 2);
        for (size_t i = 0; i < n; ++i)
            for (size_t c = 0; c < 2; ++c)
                t[i * 2 + c] = ring_[((played_ + i) % room_) * 2 + c] * gain_ * (1 - static_cast<float>(i) / static_cast<float>(n));
        tail_ = std::move(t);
        tailAt_ = 0;
        last_ = {};
    }
}

void Engine::leave() {
    if (!leaving_.empty() || !playing_ || gain_ <= 0 || skipFade_ <= 0) return;      // one already dying away carries on
    uint64_t n = std::min<uint64_t>(held(), static_cast<uint64_t>(skipFade_ * rate_));
    if (marks_.size() > 1 && marks_[1].at > played_) n = std::min(n, marks_[1].at - played_);       // not into the track after
    leaving_.resize(static_cast<size_t>(n) * 2);
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < 2; ++c) leaving_[i * 2 + c] = ring_[((played_ + i) % room_) * 2 + c];
    leavingAt_ = 0;
    leavingGain_ = gain_;
    if (n) gain_ = 0;                            // so fadeOut() has nothing to add
}

void Engine::cutLeaving() {
    if (leaving_.empty()) return;
    const size_t left = leaving_.size() / 2 - leavingAt_, n = std::min(left, static_cast<size_t>(rate_) / 40);
    const float whole = static_cast<float>(leaving_.size() / 2);
    tail_.assign(n * 2, 0);
    for (size_t i = 0; i < n; ++i) {
        const float down = 1 - static_cast<float>(leavingAt_ + i) / whole;
        const float g = leavingGain_ * down * down * (1 - static_cast<float>(i) / static_cast<float>(n));
        for (size_t c = 0; c < 2; ++c) tail_[i * 2 + c] = leaving_[(leavingAt_ + i) * 2 + c] * g;
    }
    tailAt_ = 0;
    last_ = {};
    leaving_.clear();
}

void Engine::restart(unsigned id, double from) {
    barren_ = 0;
    ++turn_;
    fadeOut();
    hush_ = true;
    written_ = played_;
    marks_.clear();
    rates_.clear();
    want_ = id;
    wantFrom_ = std::max(0.0, from);
    reading_ = id;
    active_ = id != 0;
    ended_ = id == 0;
    primed_ = false;
    gain_ = 0;                                   // fade in, so a jump doesn't click
    wake_.notify_all();
}

void Engine::setQueue(std::vector<Item> queue, Loop loop) {
    std::lock_guard<std::mutex> l(m_);
    queue_ = std::move(queue);
    loop_ = loop;
    barren_ = 0;
    if (!active_ || marks_.empty()) return;
    // The next track may already be read ahead. If it isn't next any more, drop it and read the right one.
    bool stale = false;
    size_t keep = 1;
    for (; keep < marks_.size(); ++keep)
        if (marks_[keep].id != after(marks_[keep - 1].id)) { stale = true; break; }
    const unsigned heard = marks_[keep - 1].id;
    const bool gone = std::none_of(queue_.begin(), queue_.end(), [&](const Item& i) { return i.id == heard; });
    if (stale) {
        written_ = marks_[keep].at;
        marks_.resize(keep);
        while (!rates_.empty() && rates_.back().at >= written_) rates_.pop_back();
    } else if (!(ended_ && reading_ == heard && !gone)) {
        return;
    }
    want_ = gone ? 0 : after(heard);
    wantFrom_ = 0;
    if (stale || want_) {
        ++turn_;
        ended_ = want_ == 0;
        if (want_) reading_ = want_;
        wake_.notify_all();
    }
}

void Engine::play(unsigned id, double from) {
    std::lock_guard<std::mutex> l(m_);
    leave();
    playing_ = true;
    restart(id, from);
}

void Engine::pause(bool on) {
    std::lock_guard<std::mutex> l(m_);
    playing_ = !on;
    hush_ = true;
}

void Engine::speak(std::vector<float> words) {
    std::lock_guard<std::mutex> l(m_);
    fadeOut();
    gain_ = 0;                                   // and the music fades back in after
    voice_ = std::move(words);
    voiceAt_ = 0;
    voiceGain_ = volume_;
    hush_ = false;
}

void Engine::stop() {
    std::lock_guard<std::mutex> l(m_);
    cutLeaving();
    playing_ = false;
    restart(0, 0);
}

void Engine::seek(double seconds) {
    std::lock_guard<std::mutex> l(m_);
    if (!active_) return;
    const unsigned id = marks_.empty() ? reading_ : marks_.front().id;
    if (!id) return;
    cutLeaving();
    restart(id, seconds);
}

void Engine::setVolume(float v) {
    std::lock_guard<std::mutex> l(m_);
    v = std::clamp(v, 0.0f, 1.0f);
    volume_ = v * v;
}

void Engine::setFade(double skip, double end) {
    std::lock_guard<std::mutex> l(m_);
    skipFade_ = std::max(0.0, skip);
    endFade_ = std::max(0.0, end);
}

void Engine::setZero(float db) {
    std::lock_guard<std::mutex> l(m_);
    zero_ = std::pow(10.0f, std::clamp(db, -30.0f, 0.0f) / 20) * 0.63662f;     // a sine averages 2/pi of its peak
}

void Engine::setOnBeat(bool on) {
    std::lock_guard<std::mutex> l(m_);
    early_ = on ? static_cast<uint64_t>(rate_) * 12 / 100 : 0;                    // how far behind the spring below runs: 2 * kDamping / kSpring
}

uint64_t Engine::gaps() { std::lock_guard<std::mutex> l(m_); return gaps_; }

Now Engine::now() {
    std::lock_guard<std::mutex> l(m_);
    Now n;
    n.needle = needle_;
    n.spoken = !voice_.empty();
    if (n.spoken) { n.peak = peak_; n.level = level_; }     // the meters follow them too
    if (!active_) return n;
    n.state = playing_ ? Now::Playing : Now::Paused;
    n.peak = peak_;
    n.level = level_;
    for (size_t c = 0; c < 2; ++c) n.clipped[c] = clip_[c] > 0.5f;
    if (marks_.empty()) { n.id = reading_; n.seconds = wantFrom_; return n; }
    const Mark& m = marks_.front();
    n.id = m.id;
    n.format = m.format;
    n.length = m.format.rate ? static_cast<double>(m.format.frames) / m.format.rate : 0;
    n.seconds = n.length > 0 ? std::min(heardAt(), n.length) : heardAt();
    if (!rates_.empty()) n.kbps = rates_.front().kbps;
    return n;
}

void Engine::pull(float* out, int frames) {
    bool finished = false;
    {
        std::lock_guard<std::mutex> l(m_);
        const float target = playing_ ? volume_ : 0.0f;
        const float step = 1.0f / (0.012f * static_cast<float>(rate_));          // 12 ms, end to end
        std::array<float, 2> top{};
        // A VU needle is a weight on a spring, pulled by the average level: 99% of the way in 300 ms, then 1 to 1.5% too far.
        constexpr float kSpring = 13.51f, kDamping = 0.813f;
        const float dt = 1.0f / static_cast<float>(rate_);
        const float quick = 1 - std::exp(-dt / 0.03f);                           // the bars average over about 30 ms
        std::array<float, 2> loud{};
        const auto swing = [&](int c, float in, float pull) {                    // pull: what moves the needle
            power_[c] += quick * (in * in - power_[c]);
            loud[c] = std::max(loud[c], power_[c]);
            speed_[c] += dt * kSpring * (kSpring * (std::fabs(pull) / zero_ - needle_[c]) - 2 * kDamping * speed_[c]);
            needle_[c] += dt * speed_[c];
            if (needle_[c] < 0 || needle_[c] > 1.5f) { needle_[c] = std::clamp(needle_[c], 0.0f, 1.5f); speed_[c] = 0; }    // against the pin
        };
        float* const start = out;
        const bool spoken = !voice_.empty();
        for (int i = 0; i < frames; ++i, out += 2) {
            if (!leaving_.empty()) {                                             // the old song first, then anything else
                leavingGain_ += std::clamp(target - leavingGain_, -step, step);
                const float whole = static_cast<float>(leaving_.size() / 2);
                const float down = 1 - static_cast<float>(leavingAt_) / whole;
                for (int c = 0; c < 2; ++c) {
                    const float in = leaving_[leavingAt_ * 2 + c] * down * down;
                    out[c] = last_[c] = in * leavingGain_;
                    top[c] = std::max(top[c], std::fabs(in));
                    swing(c, playing_ ? in : 0, playing_ ? in : 0);
                }
                if ((playing_ || leavingGain_ > 0) && ++leavingAt_ == leaving_.size() / 2) leaving_.clear();    // paused, it waits
                continue;
            }
            if (!voice_.empty()) {
                voiceGain_ += std::clamp((hush_ ? 0 : volume_) - voiceGain_, -step, step);
                const float in = voice_[voiceAt_];
                for (int c = 0; c < 2; ++c) {
                    out[c] = last_[c] = in * voiceGain_;
                    top[c] = std::max(top[c], std::fabs(in));
                    swing(c, in, voiceAt_ + early_ < voice_.size() ? voice_[voiceAt_ + early_] : 0);
                }
                if (++voiceAt_ == voice_.size() || (hush_ && voiceGain_ <= 0)) voice_.clear();
                continue;
            }
            const bool sounding = active_ && held() > 0 && (playing_ || gain_ > 0);
            if (!sounding) {
                // Let the last sample die away instead of dropping to zero, which would click.
                for (int c = 0; c < 2; ++c) { out[c] = last_[c] *= 0.98f; swing(c, 0, 0); }
                if (active_ && playing_ && !ended_ && primed_) { ++gaps_; primed_ = false; }
                continue;
            }
            primed_ = true;
            gain_ += std::clamp(target - gain_, -step, step);
            const float* in = &ring_[(played_ % room_) * 2];
            // If it hasn't been read yet, what's playing now will do. If there's no more to come, nothing.
            const float* next = early_ < held() ? &ring_[((played_ + early_) % room_) * 2] : ended_ ? nullptr : in;
            for (int c = 0; c < 2; ++c) {
                out[c] = last_[c] = in[c] * gain_;
                top[c] = std::max(top[c], std::fabs(in[c]));
                flat_[c] = std::fabs(in[c]) >= 0.999f ? flat_[c] + 1 : 0;
                if (flat_[c] == 3) clip_[c] = 1;                                // one or two can be honest music
                swing(c, playing_ ? in[c] : 0, playing_ && next ? next[c] : 0);
            }
            ++played_;
            while (marks_.size() > 1 && marks_[1].at <= played_) marks_.pop_front();
            while (rates_.size() > 1 && rates_[1].at <= played_) rates_.pop_front();
        }
        for (float* o = start; tailAt_ < tail_.size() && o < out; ++o, ++tailAt_) *o += tail_[tailAt_];
        const float fall = std::exp(-static_cast<float>(frames) / (0.25f * static_cast<float>(rate_)));
        for (int c = 0; c < 2; ++c) {
            peak_[c] = std::max(playing_ || spoken ? top[c] : 0.0f, peak_[c] * fall);
            level_[c] = std::max(playing_ || spoken ? std::sqrt(2 * loud[c]) : 0.0f, level_[c] * fall);
            clip_[c] *= fall;
        }
        if (active_ && playing_ && ended_ && held() == 0 && leaving_.empty()) {
            finished = true;
            playing_ = active_ = false;
            marks_.clear();
            rates_.clear();
        }
    }
    wake_.notify_all();
    if (finished && onEnd) onEnd();
}

void Engine::run() {
    std::unique_ptr<Decoder> decoder, before;     // before: the one a jump interrupted, still open, in case it only moves within the file
    std::string its;                             // whose file that is
    SDL_AudioStream* convert = nullptr;          // to our rate and stereo; kept across files so the joins are seamless
    std::vector<float> in, ready;
    uint64_t turn = 0;
    const size_t chunk = 4096;

    std::unique_lock<std::mutex> l(m_);
    for (;;) {
        wake_.wait(l, [&] { return quit_ || turn != turn_ || (!ended_ && held() + chunk * 2 < room_); });
        if (quit_) break;
        if (turn != turn_) {
            turn = turn_;
            if (decoder) before = std::move(decoder);
            if (ended_) before.reset();          // stopped, so let go of the file
            SDL_DestroyAudioStream(convert);
            convert = nullptr;
        }
        if (ended_) continue;

        if (!decoder) {
            const unsigned id = want_;
            const double from = wantFrom_;
            std::string path, why;
            if (const size_t at = place(id); at < queue_.size()) path = queue_[at].path;
            l.unlock();
            // Opening again can be slow: over a network, or where something scans every file that's opened. And an MP3 has to be
            // read right through to jump about in it.
            auto d = before && its == path ? std::move(before) : nullptr;
            before.reset();
            if (d && from <= 0 && !d->seek(0)) d.reset();
            if (!d) d = openDecoder(path, why);
            its = path;
            if (d && from > 0) {
                const uint64_t frame = static_cast<uint64_t>(from * d->format().rate);
                const uint64_t last = d->format().frames;
                if (!d->seek(last ? std::min(frame, last) : frame)) { d.reset(); why = "can't move around in this file"; }
            }
            if (d) {
                const SDL_AudioSpec have{SDL_AUDIO_F32, d->format().channels, d->format().rate}, ours{SDL_AUDIO_F32, 2, rate_};
                if (convert ? !SDL_SetAudioStreamFormat(convert, &have, nullptr) : !(convert = SDL_CreateAudioStream(&have, &ours))) {
                    d.reset();
                    why = "its sound format isn't supported";
                }
            }
            if (d && d->format().frames && onLength) onLength(id, static_cast<double>(d->format().frames) / d->format().rate);
            if (!d && onTrouble) onTrouble(id, why);
            l.lock();
            if (turn != turn_) continue;
            if (d) {
                decoder = std::move(d);
                reading_ = id;
                gave_ = false;
                marks_.push_back({written_, id, from, decoder->format()});
            } else {                             // skip over it
                want_ = following(id, false);
                wantFrom_ = 0;
                if (!want_) { ended_ = true; if (marks_.empty()) active_ = playing_ = false; }
            }
            if (d || ended_) continue;
            if (!decoder) continue;
        }

        l.unlock();
        const int channels = decoder->format().channels;
        in.resize(chunk * static_cast<size_t>(channels));
        const uint64_t got = decoder->read(in.data(), chunk);
        const int kbps = decoder->kbps();
        if (got) SDL_PutAudioStreamData(convert, in.data(), static_cast<int>(got * static_cast<size_t>(channels) * sizeof(float)));
        l.lock();
        if (turn != turn_) continue;
        gave_ = gave_ || got;
        bool last = false;
        if (!got) {
            decoder.reset();
            want_ = following(reading_, gave_);
            wantFrom_ = 0;
            last = want_ == 0;
            if (last || endFade_ > 0) SDL_FlushAudioStream(convert);     // all of it, or the fade misses the last of it
        }
        // Move whatever is converted into the buffer, never more than it has room for.
        for (;;) {
            const uint64_t space = room_ - held();
            const int have = SDL_GetAudioStreamAvailable(convert) / static_cast<int>(2 * sizeof(float));
            const size_t n = static_cast<size_t>(std::min<uint64_t>(space, static_cast<uint64_t>(std::max(0, have))));
            if (n) {
                ready.resize(n * 2);
                const int bytes = SDL_GetAudioStreamData(convert, ready.data(), static_cast<int>(n * 2 * sizeof(float)));
                const size_t frames = bytes > 0 ? static_cast<size_t>(bytes) / (2 * sizeof(float)) : 0;
                const size_t at = static_cast<size_t>(written_ % room_), first = std::min(frames, static_cast<size_t>(room_) - at);
                std::memcpy(&ring_[at * 2], ready.data(), first * 2 * sizeof(float));
                std::memcpy(ring_.data(), ready.data() + first * 2, (frames - first) * 2 * sizeof(float));
                if (kbps && (rates_.empty() || rates_.back().kbps != kbps)) rates_.push_back({written_, kbps});
                written_ += frames;
                if (!frames) break;
            }
            if (SDL_GetAudioStreamAvailable(convert) <= 0) break;
            wake_.wait(l, [&] { return quit_ || turn != turn_ || held() < room_ / 2; });
            if (quit_ || turn != turn_) break;
        }
        if (turn == turn_ && !got && gave_ && endFade_ > 0) {                     // the whole track is in the buffer now
            uint64_t from = played_;
            if (!marks_.empty()) from = std::max(from, marks_.back().at);
            // A short track gives up no more than a tenth of itself.
            double fade = endFade_;
            if (!marks_.empty() && marks_.back().format.frames && marks_.back().format.rate)
                fade = std::min(fade, 0.1 * static_cast<double>(marks_.back().format.frames) / marks_.back().format.rate);
            from = std::max(from, written_ - std::min<uint64_t>(written_, static_cast<uint64_t>(fade * rate_)));
            for (uint64_t at = from; at < written_; ++at) {
                const float down = static_cast<float>(written_ - 1 - at) / static_cast<float>(written_ - from);
                for (size_t c = 0; c < 2; ++c) ring_[(at % room_) * 2 + c] *= down * down;
            }
        }
        if (turn == turn_ && last) { ended_ = true; reading_ = marks_.empty() ? 0 : marks_.back().id; }
    }
    l.unlock();
    SDL_DestroyAudioStream(convert);
}

} // namespace kwomo
