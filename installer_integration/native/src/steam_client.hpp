// The player's Steam program itself (28 Dec 2026): is it open, is somebody
// signed in, and what do its logs say about CS:GO. Only ever reads, and opens
// Steam as the player. Nothing in Steam is pressed or closed for the player.
#pragma once

#include "steam_log_rules.hpp"

#include <string>

namespace csi {
namespace steam_client {

bool running();
// When the Steam that runs now was started, as unix time. 0: not running, or not known.
long long opened();
// Also true when this PC does not say, so nobody waits for nothing.
bool signed_in();
bool open(const std::string& steam_folder);
// Before a window of Steam's is asked for: Windows lets it come in front of ours.
void let_it_come_in_front();

struct Logs {
    steam_log::Runs runs;
    steam_log::Work work;
};
// The logs are read again only when they grew.
Logs logs(const std::string& steam_folder);

// Online, or offline (or signed out), from Steam's own log. Only read while a check doesn't begin.
steam_log::Line line(const std::string& steam_folder);

// Changes when the signed-in account gets something new in its library. The
// note itself is locked by Steam, so WHICH games are in it cannot be read. 0: not known.
long long library_stamp(const std::string& steam_folder);

}  // namespace steam_client
}  // namespace csi
