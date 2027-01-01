// What the installer's window offers to the rest of the program. The window
// itself is in ui.cpp.

#pragma once

#include "app.hpp"

#include <windows.h>

namespace csi {

// Shows the installer window until it closes. Returns the exit code.
// options: how the installer was started (--uninstall from Apps and features,
// --update and --then-play from the launcher).
int run_window(HINSTANCE instance, Controller& controller, const StartOptions& options);

}  // namespace csi
