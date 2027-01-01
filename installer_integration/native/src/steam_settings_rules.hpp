// When the kept settings may go back (28 Dec 2026). No files here, so it can be
// checked on its own. See steam_settings_copy.hpp.
#pragma once

#include "steam_log_rules.hpp"

namespace csi {
namespace steam_settings {

// When Steam last saw this account play our number, from its localconfig.vdf.
// 0: Steam has it nowhere, or the file cannot be read.
inline long long last_played(const std::string& localconfig)
{
    const std::string start = "userlocalconfigstore/software/valve/steam/apps/";
    return std::strtoll(steam_game::value(steam_game::read_values(localconfig), start + steam_game::kCsgo + "/lastplayed").c_str(),
                        nullptr, 10);
}

enum class PutBack {
    Missing,  // played since, or not sure: only what is gone, nothing is written over
    All,      // certainly not played: also what Steam changed
};

struct Seen {
    long long kept = 0;            // last played, when the copy was made
    long long now = 0;             // and now
    bool now_is_install = false;   // Steam noted its own install as "played" (real test, 28 Dec 2026)
    bool no_run = false;           // Steam's log is certain: nothing ran under this number since the copy
    bool game_seen = false;        // CS:GO or our game was running at some moment since
};

// Never an old setting over a newer one: every "All" needs proof, anything
// that cannot be read or fits badly gives "Missing". A file is only written
// over when Steam was busy with the game at the moment it changed, too
// (steam_log::changed_by_steam).
inline PutBack what_to_put_back(const Seen& seen)
{
    if (seen.now <= 0 || (seen.now != seen.kept && !seen.now_is_install)) {
        return PutBack::Missing;
    }
    // "Another account played" is no proof: this one may have too, and Steam
    // can be late with its note.
    return seen.no_run && !seen.game_seen ? PutBack::All : PutBack::Missing;
}

// When the copy has done its work.
struct Ending {
    bool steam_has_it = false;     // Steam still has its copy of the game
    bool install_going = false;    // this installer asked for it lately
    long long made = 0;            // when the copy was made
    long long asked_away = 0;      // when Steam was asked to remove its copy, 0: not yet
    long long now = 0;
};
constexpr long long kAnswerWithin = 10 * 60;            // Steam's question whether to uninstall
constexpr long long kLongestInstall = 3 * 24 * 60 * 60;

// The player said No to the uninstall, or never went on: Steam keeps the game
// and is done with it. From here on every change is the player's own.
inline bool steam_keeps_it(const Ending& at)
{
    if (!at.steam_has_it || at.install_going) {
        return false;
    }
    return at.asked_away > 0 ? at.now - at.asked_away > kAnswerWithin : at.now - at.made > kLongestInstall;
}

}  // namespace steam_settings
}  // namespace csi
