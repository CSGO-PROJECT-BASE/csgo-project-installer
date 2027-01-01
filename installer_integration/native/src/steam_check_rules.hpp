// Waiting while Steam checks its copy of CS:GO (28 Dec 2026). No files, no
// windows, so all of it can be checked with made-up looks. wait_for_steam_check()
// in app_csgo_from_steam.cpp takes a look every two seconds and does what this says.
//
// Steam's log is the proof (steam_log_rules.hpp). A check that really runs may
// take as long as it likes: 72 seconds on a fast drive, far more on an old one.
// One that doesn't begin is given a minute: a Steam that is offline or signed
// out puts it in its queue, and nothing more ever comes (real test of that day).
#pragma once

#include "steam_log_rules.hpp"

namespace csi {
namespace steam_check {

enum class End {
    NotYet,
    Done,        // it ended, and Steam says without an error
    Offline,     // never began: Steam is offline or signed out
    NotChecked,  // never began, and we can't say why
    Unfinished,  // it began and was cut off: Steam closed, or lost its connection
};
enum class Shown { Checking, Queued, Paused, Opening };

struct Look {
    double now = 0;  // seconds, from any start
    steam_log::Check check = steam_log::Check::NotSeen;
    steam_log::Line line = steam_log::Line::Unknown;
    long long steam_start = 0;  // steam_log::Work::steam_start
    bool running = false;
    bool opening = false;       // opening() below
};

struct Next {
    End end = End::NotYet;
    Shown show = Shown::Checking;
};

constexpr double kBeginsWithin = 60;            // it begins in the same second when Steam is online
constexpr double kOpensWithin = 10 * 60;        // Steam on an old drive, or updating itself: 156 seconds seen
constexpr double kQueueWithin = 10 * 60;        // online, but Steam does something else first
constexpr double kPausedWithin = 45 * 60;       // the window says to press Resume all that time
constexpr double kLongestCheck = 3 * 60 * 60;   // 35 GB from the slowest drive take under an hour
constexpr int kClosedLooks = 3;
constexpr int kStandingLooks = 3;               // Steam queues everything for a moment, and "pauses" when it closes

// Steam's program is there, but hasn't written that it's ready since. `opened`:
// when that program started (0: not known), `ready`: steam_log::Work::steam_start.
inline bool opening(bool running, long long opened, long long ready, long long now)
{
    return running && opened > 0 && ready < opened && now - opened < static_cast<long long>(kOpensWithin);
}

class Waiting {
public:
    Next look(const Look& at)
    {
        using steam_log::Check;
        Next out;
        if (began_ < 0) {
            began_ = still_ = at.now;
            start_ = at.steam_start;
        }
        if (at.check == Check::Over || at.check == Check::Stopped) {
            out.end = at.check == Check::Over ? End::Done : End::Unfinished;
            return out;
        }
        if (at.opening) {
            still_ = at.now;  // its minute begins when it's ready
            closed_ = standing_ = 0;
            out.show = Shown::Opening;
            return out;
        }
        started_ = started_ || at.check == Check::Going || at.check == Check::Paused;
        closed_ = at.running ? 0 : closed_ + 1;
        if (closed_ >= kClosedLooks && at.check != Check::NotSeen) {
            out.end = started_ ? End::Unfinished : End::NotChecked;
            return out;
        }
        if (at.check == Check::Going) {
            still_ = at.now;
            standing_ = 0;
            if (at.now - began_ > kLongestCheck) {
                out.end = End::Unfinished;
            }
            return out;
        }
        if (at.steam_start != start_) {
            start_ = at.steam_start;  // Steam was only just opened: its minute begins now
            still_ = at.now;
        }
        const double still = at.now - still_;
        ++standing_;
        if (standing_ >= kStandingLooks && at.line != steam_log::Line::Offline) {
            out.show = at.check == Check::Paused ? Shown::Paused : at.check == Check::Waiting ? Shown::Queued : Shown::Checking;
        }
        if (still < kBeginsWithin) {
            return out;
        }
        if (at.line == steam_log::Line::Offline && at.running) {
            out.end = End::Offline;
        } else if (at.check == Check::Paused) {
            out.end = still < kPausedWithin ? End::NotYet : End::Unfinished;
        } else if (at.check == Check::NotSeen || at.line == steam_log::Line::Unknown || still >= kQueueWithin) {
            out.end = started_ ? End::Unfinished : End::NotChecked;
        }
        return out;
    }

private:
    double began_ = -1;
    double still_ = 0;  // since when nothing moves
    long long start_ = 0;
    int closed_ = 0;
    int standing_ = 0;
    bool started_ = false;
};

// A check that Steam has in hand already is waited for, not asked for again:
// one it kept in its queue while offline begins by itself once it's online.
// One from before Steam was opened anew is dead, whatever the log says.
inline bool in_hand(const steam_log::Work& work, bool running, long long now, long long opened = 0)
{
    using steam_log::Check;
    return running && work.check_asked >= opened && now - work.check_asked < static_cast<long long>(kLongestCheck) &&
           (work.check == Check::Waiting || work.check == Check::Going || work.check == Check::Paused);
}

// Asked for at `asked`, and Steam only gets to it once it's open: not asked for
// a second time when the player presses again meanwhile.
inline bool asked_already(long long asked, const steam_log::Work& work, bool running, long long opened, long long now)
{
    if (asked <= 0 || asked > now || now - asked >= static_cast<long long>(kOpensWithin) || work.check_asked + 2 >= asked) {
        return false;
    }
    if (!running) {
        return now - asked < 20;  // its program isn't even there yet
    }
    return opening(running, opened, work.steam_start, now) || (work.steam_start >= asked && now - work.steam_start < static_cast<long long>(kBeginsWithin));
}

}  // namespace steam_check
}  // namespace csi
