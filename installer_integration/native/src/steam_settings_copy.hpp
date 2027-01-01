// Keeps the player's settings safe while Steam works on CS:GO (28 Dec 2026).
//
// Our game runs under CS:GO's number in Steam, so its settings (config.cfg,
// video.txt, autoexec.cfg...) sit in Steam's folder, userdata\<account>\4465480.
// Before this installer asks Steam to install, check or remove that number, the
// settings of every account are copied to
//   %APPDATA%\CsgoProject\Steam settings copy\<date and time>\userdata\<account>\4465480
// and afterwards what went missing is put back, and what Steam changed too, but
// only when it is certain that nobody played since (steam_settings_rules.hpp). What is written over is kept too, in
// "replaced" next to the copy. Nothing in there is ever deleted.
//
// One copy covers the whole install: a break in the middle keeps the FIRST
// copy, and a later request makes a new one only when the player has played or
// changed something. It is over when Steam's copy of the game is gone, or when
// the player lets Steam keep it.
#pragma once

#include <functional>
#include <string>

namespace csi {
namespace steam_settings {

using Say = std::function<void(const std::string&)>;

// ---- With folders given, for the checks ----
struct Places {
    std::string steam;   // Steam's own folder
    std::string copies;  // where the copies go
};
bool keep(const Places& places, bool game_running, const Say& log);
struct Result {
    int put_back = 0;
    int failed = 0;   // in use, say: tried again at the next look
    int damaged = 0;  // of those: our copy itself is no good any more
    int left = 0;     // different from the copy, but perhaps the player's newest
};
Result put_back(const Places& places, bool game_running, const Say& log);
bool is_open(const Places& places);
void finish(const Places& places);
void removal_was_asked(const Places& places, long long now);
struct Steam {
    bool there = false;          // Steam is on this PC
    bool has_it = false;         // with a copy of CS:GO, finished or not
    bool install_going = false;  // this installer asked for it lately
};
// Puts back what is due. True: the copy has done its work.
bool look_again(const Places& places, bool game_running, const Steam& steam, long long now, const Say& log);

// ---- For the installer, on this PC ----
// Before asking Steam anything. False: they could not all be copied, so Steam
// must not be asked.
bool keep_before_asking(const Say& log);
void put_back_now(const Say& log);
// When the installer opens: what happened after it was closed?
void look_at_start(const Say& log);
// After asking Steam to remove its copy, for as long as this window is open.
void watch_removal(const Say& log);

}  // namespace steam_settings
}  // namespace csi
