// When CS:GO doesn't come from Steam (28 Dec 2026).
//
// There is no other place to get it: Valve's files never come from us. So this is
// a plain question with ways on: open Steam again, keep waiting, or get help.
// The wait for Steam goes on behind it, and closing the installer is always safe,
// as the next start goes on from there. The words are in app_other_way.cpp, when
// it is asked is in steam_wait_rules.hpp.
#pragma once

namespace csi {
namespace other_way {

// The buttons. Closing the question means Wait.
enum Choice { Wait = 201, SteamAgain = 202, GetHelp = 203 };

}  // namespace other_way
}  // namespace csi
