// ---------------------------------------------------------------------------
// Clearing what an update leaves behind.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

void remove_stray_parts(Context& ctx, const std::string& install_dir, const std::vector<FileEntry>& entries)
{
    // Only ever a name made of a game file's own name plus one of the endings
    // this installer uses, and never a name the release itself has.
    std::set<std::string> real;
    for (const FileEntry& entry : entries) {
        real.insert(path_key(entry.path));
    }
    int removed = 0;
    for (const FileEntry& entry : entries) {
        if (ctx.cancelled()) {
            return;
        }
        if (safe_join(install_dir, entry.path).empty()) {
            continue;
        }
        for (const char* ending : {".part", ".part.gz", ".part.gz.download", ".part.gz.parts.json"}) {
            const std::string relative = entry.path + ending;
            if (real.count(path_key(relative)) || is_player_owned(relative)) {
                continue;
            }
            const std::string stray = safe_join(install_dir, relative);
            if (!stray.empty() && file_exists(stray) && remove_file(stray)) {
                ++removed;
            }
        }
    }
    if (removed > 0) {
        ctx.log("Removed " + with_commas(removed) + " half-finished update file(s) left by an earlier run.");
    }
}

}  // namespace csi
