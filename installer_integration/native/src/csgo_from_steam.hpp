// CS:GO from the player's own Steam (28 Dec 2026).
//
// Valve's files only ever come from CS:GO in Steam, ours from us: about 2.4 GB in
// small files. Every file is checked against the release's fingerprint on the way.
//
// CS:GO WAS THERE BEFORE: copied. The player's own copy is only read.
//
// THIS INSTALLER HAD STEAM FETCH IT, on the same drive: the big files are not
// written a second time. Our folder gets a second name for the same file (an
// NTFS hard link), and at the end Steam's own uninstall takes its name away.
// The result is a move, but at every moment both folders are whole: a power
// cut or a "no" to uninstalling breaks nothing, and nothing is deleted behind
// Steam's back. The one limit: until Steam's copy is uninstalled, a program
// that writes INTO a shared file changes it for both (Steam might, when it
// repairs or updates its copy). Our own updates always put a new file in
// place, so they never touch Steam's, and Repair puts ours right. Taking the files out of Steam's
// folder would leave it broken half way, and Steam might fetch them again.
// Files under 1 MB are real copies, so editing a settings file in Steam's
// folder never changes ours. On another drive everything is copied.
#pragma once

#include "engine.hpp"
#include "steam_game_rules.hpp"

namespace csi {
namespace csgo_from_steam {

struct Found {
    bool steam = false;     // Steam is on this PC
    std::string steam_folder;
    std::string app;        // which one: 4465480, or 730 on its CS:GO branch
    std::string folder;     // the whole path
    std::vector<std::string> places;  // every Steam library
    bool traces = false;    // a CS:GO folder is there, whatever Steam says about it
    steam_game::Progress state;
};
// A finished copy first, else one that Steam is working on.
Found look();

// Opens Steam on its install window, as the player.
bool ask_steam_to_install();
// Written down just before asking, and only when no CS:GO was there at all.
void note_asked(const Found& before);
bool fetched_by_us(const Found& found);
bool asked_lately();
void forget_asked();
// Its page in the Steam window (not in the browser), when the install window does not come.
bool show_in_steam();
// Steam's own uninstall window.
bool ask_steam_to_remove();
// Asks Steam to check its own copy.
bool ask_steam_to_check(const std::string& app);
// When that was last asked for, as unix time. 0: never.
long long check_asked_at();

// Takes every entry that Steam's copy has with the right fingerprint. Gives
// back the ones it does not have. `share`: big files get
// a second name instead of a copy where the drive can do it (see the top).
std::vector<FileEntry> copy_files(Context& ctx, const std::string& steam_folder, const std::vector<FileEntry>& entries,
                                  const std::string& install_dir, bool share,
                                  const std::function<void(long long, long long)>& progress, FileCheckCache& known);

}  // namespace csgo_from_steam
}  // namespace csi
