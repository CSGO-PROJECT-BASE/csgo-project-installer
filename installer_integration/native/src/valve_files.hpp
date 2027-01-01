// Valve's own files, which never come from us (28 Dec 2026).
//
// The update list marks what is exactly Valve's (manifest builder,
// valve_stays_out.py). FileEntry.valve holds that mark, by content: a file with
// the same fingerprint as a marked one counts too. apply_file() in
// engine_patch.cpp refuses such a file, and that is the one stop for the
// install, updates and Repair alike.
//
// Where they come from instead: whole files from CS:GO in the player's Steam
// (csgo_from_steam.cpp). Small files that are only a piece of a Valve file, such
// as the launcher's map pictures, are cut out of that file here, first out of our
// own folder, which mostly has it. Every result is checked by its fingerprint.
// The window's half, with the questions to the player: app_valve_files.cpp.
#pragma once

#include "engine.hpp"

namespace csi {
namespace valve_files {

struct Split {
    std::vector<FileEntry> ours;
    std::vector<FileEntry> valve;
};
Split split(const std::vector<FileEntry>& entries);

long long bytes(const std::vector<FileEntry>& entries);

// Makes those that are a piece of a file in `folder` (our own install, or
// CS:GO in Steam, which is only read). Gives back the rest.
std::vector<FileEntry> cut_out(Context& ctx, const std::string& folder, const std::vector<FileEntry>& entries,
                               const std::string& install_dir, FileCheckCache& known);

// The Valve files here that are one and the same file as Steam's (see the top
// of csgo_from_steam.hpp). Steam may write into those when it checks its copy.
std::vector<FileEntry> shared_with_steam(const std::string& install_dir, const std::vector<FileEntry>& entries);

// "a.vpk, b.vpk and 3 more", for the player and for the details.
std::string names(const std::vector<FileEntry>& entries, size_t most);

}  // namespace valve_files
}  // namespace csi
