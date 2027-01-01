// Files of ours that the game itself writes again while it is played (28 Dec 2026).
//
// "Check files" saw them as wrong and fetched them again every time. Now such a
// file is left alone when all of this is true:
//   * it is on the list below, by its exact name. In the real test it was the
//     only one of all 4,875 files, and in a long played install too
//   * the release on this PC and the newest one hold the same version of it, so
//     an update of ours always arrives
//   * it can be read from its first to its last byte the way the game writes it,
//     and it isn't much smaller than ours: missing, empty, cut short or damaged
//     is still put right
#pragma once

#include "engine.hpp"

namespace csi {
namespace game_rewrites {

// Is this a whole and sound modelsounds.cache?
bool good_model_sounds(const std::string& data);

// `stale` without those the game only wrote again. `here`: the record of what is installed.
std::vector<FileEntry> without_rewritten(Context& ctx, const std::string& install_dir, const std::vector<FileEntry>& stale,
                                         const Manifest& here);

}  // namespace game_rewrites
}  // namespace csi
