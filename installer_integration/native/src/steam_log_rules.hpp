// Reading what Steam writes in its own logs about CS:GO (28 Dec 2026). No
// files here, so it can be checked on its own. The lines are the ones seen in
// the real test of that day. A line Steam words differently one day is simply
// not found, and then nothing here claims anything.
//
//   logs\content_log.txt      installing, checking, removing, Steam starting
//   logs\gameprocess_log.txt  every time a game ran under its number
//   logs\connection_log.txt   signed in and online, or not
#pragma once

#include "steam_game_rules.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace csi {
namespace steam_log {

// "[2026-12-28 16:53:02] ..." in this PC's own time. 0: no time in front.
inline long long line_time(const std::string& line)
{
    std::tm t = {};
    if (line.size() < 21 || line[0] != '[' ||
        std::sscanf(line.c_str(), "[%4d-%2d-%2d %2d:%2d:%2d]", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) {
        return 0;
    }
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    t.tm_isdst = -1;
    const long long out = static_cast<long long>(std::mktime(&t));
    return out > 0 ? out : 0;
}

template <typename Each>
void each_line(const std::string& text, const Each& each)
{
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        end = end == std::string::npos ? text.size() : end;
        each(text.substr(at, end - at));
        at = end + 1;
    }
}

inline bool has(const std::string& line, const std::string& words)
{
    return line.find(words) != std::string::npos;
}

// Later than any moment: a line about our game that has no time we can read.
constexpr long long kNever = 1LL << 60;

// ---- gameprocess_log.txt ----
struct Runs {
    long long from = 0;  // how far back the log goes, 0: it says nothing
    long long last = 0;  // the last time CS:GO or our game started or ended
    long long named = 0; // the last line about its number at all, whatever it says
    // Certain that nothing ran since `when`? Steam may word a line in another
    // way one day, so ANY line about the number since then means "not sure".
    bool none_since(long long when) const { return when > 0 && from > 0 && from <= when && last < when && named < when; }
};

// Reads from Steam's log when the game was started and closed.
inline Runs read_runs(const std::string& text)
{
    Runs out;
    const std::string app = std::string("AppID ") + steam_game::kCsgo + " ";
    each_line(text, [&](const std::string& line) {
        const bool ours = has(line, steam_game::kCsgo);
        const long long when = out.from == 0 || ours ? line_time(line) : 0;
        if (ours) {
            out.named = when == 0 ? kNever : std::max(out.named, when);
        }
        if (when == 0) {
            return;
        }
        if (out.from == 0) {
            out.from = when;
        }
        if (has(line, app + "adding PID") || has(line, app + "no longer tracking PID")) {
            out.last = std::max(out.last, when);
        }
    });
    return out;
}

// ---- connection_log.txt ----
// "[2026-12-28 19:54:21] [Logged Off, 0, 0] [U:1:...] ...": the last such state
// counts. Only the state is read, never the account behind it.
enum class Line { Unknown, Online, Offline };

inline Line read_line(const std::string& text)
{
    Line out = Line::Unknown;
    each_line(text, [&](const std::string& line) {
        const auto state = [&](const char* words) { return line.compare(21, std::string(words).size(), words) == 0; };
        if (line.size() < 32 || line[0] != '[' || line[20] != ']') {
            return;
        }
        if (state(" [Logged On,")) {
            out = Line::Online;
        } else if (state(" [Logged Off,") || state(" [Logging Off,") || state(" [Connecting,") || state(" [Connected,") || state(" [Logging On,")) {
            out = Line::Offline;
        }
    });
    return out;
}

// ---- content_log.txt ----
// NotSeen: Steam took no note of it. Waiting: in its queue, not begun, which is
// all that ever comes while Steam is offline. Over: ended without an error.
// Stopped: cut off, by closing Steam say, so it proves nothing about the files.
enum class Check { NotSeen, Waiting, Going, Paused, Over, Stopped };

struct Work {
    std::vector<long long> lines;     // whenever Steam did something with CS:GO
    std::vector<long long> installs;  // when it began to install it
    long long steam_start = 0;        // the last time Steam itself started
    long long removed = 0;            // the last time CS:GO was uninstalled
    long long check_asked = 0;        // the last check of its copy
    Check check = Check::NotSeen;     // how far that one is
    long long unsure = 0;             // the last line about it that we don't know, or that says it ran
    bool queued = false;              // waiting its turn behind other downloads
    bool paused = false;              // the player paused it, or a game was started
    double speed = 0;                 // Steam's download speed in megabits a second, about once a minute
    long long speed_at = 0;
};

// What Steam says about CS:GO here, as far as we have seen it. "App Running",
// say, is not among it: that is no work of Steam's on the files.
inline bool known_work(const std::string& line)
{
    const std::string app = std::string("AppID ") + steam_game::kCsgo + " ";
    const size_t state = line.find(app + "state changed : ");
    if (state != std::string::npos) {
        std::string rest = line.substr(line.find(" : ", state) + 3);
        rest = rest.substr(0, rest.find('('));
        size_t at = 0;
        while (at < rest.size()) {
            const size_t end = std::min(rest.find(',', at), rest.size());
            std::string word = rest.substr(at, end - at);
            word.erase(0, word.find_first_not_of(" \r"));
            word.erase(word.find_last_not_of(" \r") + 1);
            bool known = word.empty();
            for (const char* one : {"Uninstalled", "Update Required", "Fully Installed", "Update Queued", "Update Running", "Update Started",
                                    "Update Paused", "Files Corrupt", "Files Missing", "Uninstalling"}) {
                known = known || word == one;
            }
            if (!known) {
                return false;
            }
            at = end + 1;
        }
        return true;
    }
    for (const char* words : {"App update changed", "scheduler update", "scheduler finished", "update started", "update canceled", "preallocated",
                              "starting commit", "finished update", "finished uninstall"}) {
        if (has(line, app + words)) {
            return true;
        }
    }
    return has(line, std::string("Start validating appID ") + steam_game::kCsgo) || has(line, "] Dependency added: ") || has(line, "] Dependency removed: ");
}

// `opened`: when the Steam that runs now was started, 0: not known. Its first
// "Loaded ... apps" line is Steam being ready; one after that is no new start.
inline Work read_work(const std::string& text, long long opened = 0)
{
    Work out;
    bool ready = false;
    const std::string app = steam_game::kCsgo;
    each_line(text, [&](const std::string& line) {
        if (has(line, "Loaded ") && has(line, " apps from install folder")) {
            const long long loaded = line_time(line);
            if (opened > 0 && loaded >= opened) {
                if (ready) {
                    return;
                }
                ready = true;
            }
            out.steam_start = std::max(out.steam_start, loaded);
            if (out.check != Check::NotSeen && out.check != Check::Over) {
                out.check = Check::Stopped;  // a Steam that was closed checks nothing any more
            }
            out.queued = out.paused = false;
            return;
        }
        const size_t speed = line.find("Current download rate: ");
        if (speed != std::string::npos) {
            out.speed = std::strtod(line.c_str() + speed + 23, nullptr);
            out.speed_at = line_time(line);
            return;
        }
        if (!has(line, app)) {
            return;
        }
        const long long when = line_time(line);
        if (when == 0 || !known_work(line)) {
            out.unsure = when == 0 ? kNever : std::max(out.unsure, when);
            return;
        }
        if (has(line, " state changed : ")) {
            const bool running = has(line, "Update Running");
            out.queued = has(line, "Update Queued") && !running && !has(line, "Update Paused");
            out.paused = out.paused && has(line, "Update Queued") && !running;
            if (running && (out.check == Check::Waiting || out.check == Check::Paused)) {
                out.check = Check::Going;
            }
        }
        // The one line that tells the two apart. By hand, or because any game
        // was started: "update canceled : Disabled (Suspended)", and Resume or
        // closing that game brings it back. Another download goes first:
        // "update canceled : Priority (Suspended)". Both states then read "Update Queued ... (Suspended)".
        if (has(line, "AppID " + app + " update canceled : ")) {
            out.paused = has(line, "update canceled : Disabled");
        }
        if (out.lines.empty() || out.lines.back() != when) {
            out.lines.push_back(when);
        }
        // Exactly this state: later ones have more words behind it.
        const std::string fresh = "AppID " + app + " state changed : Update Required,";
        const size_t at = line.find(fresh);
        if (at != std::string::npos && line.find_first_not_of(" \r", at + fresh.size()) == std::string::npos) {
            out.installs.push_back(when);
        }
        if (has(line, "AppID " + app + " state changed : Uninstalled")) {
            out.removed = when;
        } else if (has(line, "Start validating appID " + app)) {
            out.check_asked = when;
            out.check = Check::Waiting;
        } else if (has(line, "AppID " + app + " scheduler finished") && out.check != Check::NotSeen && out.check != Check::Over) {
            // "staying in schedule (result No Error" comes too, with work still to follow.
            out.check = has(line, "staying in schedule") ? (out.paused ? Check::Paused : Check::Waiting)
                        : has(line, "removed from schedule (result No Error") ? Check::Over : Check::Stopped;
        }
    });
    return out;
}

// How far the check is that was asked for at `asked`.
inline Check check_since(const Work& work, long long asked)
{
    if (work.check_asked == 0 || work.check_asked + 2 < asked) {
        return Check::NotSeen;
    }
    return work.check;
}

// After our game (or CS:GO without Steam's copy) has run, Steam shows Play for
// it and answers no install request until Steam itself is started again.
inline bool counts_as_installed(const Runs& runs, const Work& work)
{
    return work.steam_start > 0 && runs.last >= work.steam_start && runs.last > work.removed;
}

// Steam notes an install as "last played" too: 3 seconds after its start in
// the real test.
inline bool played_note_is_an_install(long long noted, const Work& work)
{
    return std::any_of(work.installs.begin(), work.installs.end(),
                       [&](long long began) { return noted >= began - 2 && noted <= began + 15; });
}

// Was a file changed while Steam was busy with CS:GO? Anything else is taken
// for the player's own change.
inline bool changed_by_steam(long long changed, const Work& work)
{
    return changed > 0 && std::any_of(work.lines.begin(), work.lines.end(),
                                      [&](long long when) { return changed >= when - 5 && changed <= when + 60; });
}

}  // namespace steam_log
}  // namespace csi
