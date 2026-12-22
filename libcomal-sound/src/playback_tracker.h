#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>

namespace comal::sound {

/// Keeps track of work that uses a sound object from other threads (playback
/// threads, callbacks queued on the Qt event loop), so the object is not
/// deleted while that work still runs.
///
/// Work calls enter() first and keeps the returned Ticket while it runs.
/// close() waits for all tickets and refuses new ones, so the owner can
/// delete itself safely afterwards. Hold the tracker by shared_ptr in work
/// that may start after the owner is gone, such as a queued callback.
///
/// Waits use pause(), which returns early when cancel() (PLAY "STOP") or
/// close() is called, so neither has to wait for a melody to end.
class PlaybackTracker {
public:
    class Ticket {
    public:
        explicit Ticket(PlaybackTracker* tracker) : tracker_(tracker) {}
        Ticket(Ticket&& other) noexcept : tracker_(other.tracker_) { other.tracker_ = nullptr; }
        Ticket(const Ticket&) = delete;
        Ticket& operator=(const Ticket&) = delete;
        Ticket& operator=(Ticket&&) = delete;
        ~Ticket() { if (tracker_) tracker_->leave(); }
    private:
        PlaybackTracker* tracker_;
    };

    /// A ticket, or nothing once close() has been called.
    std::optional<Ticket> enter() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_) return std::nullopt;
        ++active_;
        return std::optional<Ticket>(std::in_place, this);
    }

    /// Changes when cancel() is called; work started before then stops.
    std::uint64_t generation() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return generation_;
    }

    /// Whether work of @p generation should stop.
    bool stopped(std::uint64_t generation) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_ || generation != generation_;
    }

    /// Sleep for @p duration; false when woken early because work of
    /// @p generation should stop.
    template <class Rep, class Period>
    bool pause(std::chrono::duration<Rep, Period> duration, std::uint64_t generation) {
        std::unique_lock<std::mutex> lock(mutex_);
        return !wake_.wait_for(lock, duration, [&] { return closed_ || generation != generation_; });
    }

    /// Stop the work started so far; later work runs normally.
    void cancel() {
        std::lock_guard<std::mutex> lock(mutex_);
        ++generation_;
        wake_.notify_all();
    }

    /// Stop all work, wait until it has finished, and refuse new work.
    void close() {
        std::unique_lock<std::mutex> lock(mutex_);
        closed_ = true;
        wake_.notify_all();
        wake_.wait(lock, [this] { return active_ == 0; });
    }

private:
    void leave() {
        // Notify under the lock: once it is released, close() may return
        // and the owner may be deleted.
        std::lock_guard<std::mutex> lock(mutex_);
        --active_;
        wake_.notify_all();
    }

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    int active_ = 0;
    bool closed_ = false;
    std::uint64_t generation_ = 0;
};

} // namespace comal::sound
