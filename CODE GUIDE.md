# CS:GO Project installer: code guide

A Windows program in plain C++ with nothing to install beside it. It installs, updates, repairs and removes the game. `installer_integration/native/src/app.cpp` has the steps, `installer_integration/native/src/ui.cpp` draws the window, and the engine_ files do the work.

Every file also says at the top what it does, and the bigger functions have a note above them. Three words in capitals have a fixed meaning in the code:

- **UNFINISHED** - not done. The code is commented out, and the note says what is missing.
- **NOT CONNECTED** - it works, but nothing in this release uses it. Most of it was called by our staff screens, which are not in here.
- **NOT USED** - old code that was replaced, kept because a test or another file still mentions it.

Dates in the notes are the day something was made or changed. "Review" means a second person read the change.

Some notes mention a file that is not in this release: our own plans (names in capitals that end in .md) and the scripts for our own servers. You don't need them.

## How an update works

1. It fetches the list of files of the newest release, made by the manifest builder.
2. It compares that list with what is on the PC.
3. It downloads only what is different, checks the fingerprint of each file, and swaps it in.
4. Files that are exactly Valve's never come from your server. They are copied from the player's own CS:GO on Steam.

## Where to change common things

| You want to | Go to |
| --- | --- |
| The words, in every language | `installer_integration/native/i18n/installer_strings.json` |
| The address of your downloads | `installer_integration/native/src/engine_addresses.cpp`. Then look for example.com in the other files of that folder |
| The colours and the look | `installer_integration/native/src/ui.cpp` |
| Which files are never touched | `installer_integration/native/src/engine_patch.cpp` |
| What counts as Valve's | `installer_integration/native/src/valve_files.cpp` |
| How a problem is explained to the player | `installer_integration/native/src/engine_failures.cpp` |

## Every file

Pictures, fonts, other people's code and generated word lists are left out.

### The top folder

| File | What it does |
| --- | --- |
| BUILD INSTALLER.bat | CS:GO Project - build the installer (version 2, the native one). |

### installer_integration/native

| File | What it does |
| --- | --- |
| build_native_installer.bat | CS:GO Project Installer (native, version 2) - build. |
| CMakeLists.txt | How the installer is built. |
| show_installer_checksum.bat | Prints the SHA-256 checksum of the built installer, for the "installer_sha256" line in release_config.json (see the READ ME, "HOW TO PUBLISH A NEWER INSTALLER"). |

### installer_integration/native/i18n

| File | What it does |
| --- | --- |
| installer_strings.json | Every word of the installer, in every language. |

### installer_integration/native/src

| File | What it does |
| --- | --- |
| app.cpp | What the installer does, step by step: install, update, repair, move and uninstall. The window (ui.cpp) starts these steps and shows how far they are. |
| app.hpp | The installer's state: what the window shows, what each button does, and the background work. |
| app.manifest | Tells Windows that the installer needs administrator rights and can draw sharp on big screens. |
| app_csgo_from_steam.cpp | The first install, step by step: CS:GO from the player's Steam, then our files. |
| app_other_way.cpp | The Controller's half of other_way.hpp, and how the background work asks the player anything at all. |
| app_steam_removal.cpp | "Steam can take its CS:GO away again": the Controller's part of what happens once everything is in our folder and checked. |
| app_valve_files.cpp | Valve's files that are missing or wrong, put right from the player's own PC. |
| csgo_from_steam.cpp | The code behind csgo_from_steam.hpp. |
| csgo_from_steam.hpp | CS:GO from the player's own Steam. |
| engine.cpp | The shared start of the install engine: folders, settings and the pieces the other engine files use. |
| engine.hpp | The installer's work, with no window: what to download and from where, the update baseline, shortcuts, uninstalling, reports and the details file written when something fails. |
| engine_addresses.cpp | Where things are downloaded from: the addresses, the mirrors, the order they are tried in, and the release config. |
| engine_download.cpp | Downloading the full game: finding it, fetching it, checking it, carrying on a stopped download. |
| engine_failures.cpp | Turning a failure into plain words for the player. |
| engine_help_info.cpp | The help links and messages shown to players. |
| engine_internal.hpp | Constants and small helpers shared by engine.cpp and the files in src. |
| engine_leftovers.cpp | Clearing what an update leaves behind. |
| engine_patch.cpp | Updating file by file: the manifest, comparing files, replacing what changed, deleting what went, never touching the player's own files. |
| engine_problem_report.cpp | Install reports, the "send a problem" report and the debug log. |
| engine_programs.cpp | Finding and closing the game and launcher while files are replaced. |
| engine_registry.cpp | What Windows is told about the install, and the installer's saved settings. |
| engine_self_update.cpp | Getting a newer installer. |
| engine_shortcuts.cpp | The desktop and Start menu shortcuts. |
| engine_uninstall.cpp | Uninstalling, and the installer deleting itself. |
| engine_unpack.cpp | Unpacking the game with 7-Zip, with progress and checks. |
| engine_windows_parts.cpp | The Windows parts the game needs (Visual C++, WebView2, DirectX) and installing them. |
| file_check_cache.cpp | See file_check_cache.hpp. |
| file_check_cache.hpp | Checksums the installer has already worked out, so a check that follows soon after does not read those files again: the check against the newest release at the end of an install (the files were checked while they were being ... |
| game_rewrites.cpp | The code behind game_rewrites.hpp. |
| game_rewrites.hpp | Files of ours that the game itself writes again while it is played. |
| i18n.cpp | The words of the installer in every language, and which language to start in. |
| i18n.hpp | The installer's words in the player's language: the ten the launcher speaks. |
| inflate.cpp | Unpacks the .gz update files. Windows has no built-in gzip reader, so this is a small, complete inflate (RFC 1951) in the style of zlib's own reference decoder "puff" by Mark Adler: stored, fixed and dynamic Huffman blocks. |
| inflate.hpp | Unpacks gzip data in memory, used for the update list. |
| json.cpp | Reads and writes JSON, the text format of the update list and the settings. |
| json.hpp | A small JSON reader for the release files (release_config.json, manifest.json, the chunk resume record) and an escaper for writing. |
| main.cpp | CS:GO Project Installer: start-up checks, then the window. |
| net.cpp | Winsock2 has to come before anything that pulls in windows.h. |
| net.hpp | Downloads, through Windows' own HTTP stack (WinHTTP). |
| other_way.hpp | When CS:GO doesn't come from Steam. |
| resource_ids.h | Resource numbers shared by resources.rc and the code. |
| resources.rc.in | Template: CMake (and the test build) fill in @ROOT@ with the folder this file's project is in, so the resource compiler finds the files wherever it runs from. |
| steam_check_rules.hpp | Waiting while Steam checks its copy of CS:GO. |
| steam_client.cpp | The code behind steam_client.hpp. |
| steam_client.hpp | The player's Steam program itself: is it open, is somebody signed in, and what do its logs say about CS:GO. |
| steam_game_rules.hpp | Reading what Steam writes down about its games. |
| steam_log_rules.hpp | Reading what Steam writes in its own logs about CS:GO. |
| steam_settings_copy.cpp | The code behind steam_settings_copy.hpp. |
| steam_settings_copy.hpp | Keeps the player's settings safe while Steam works on CS:GO. |
| steam_settings_rules.hpp | When the kept settings may go back. |
| steam_wait_rules.hpp | Waiting for CS:GO in Steam: what to show and what to do next. |
| ui.cpp | The installer window, drawn by hand so it looks like the launcher: its colours, its font (Fraunces Soft, carried inside the installer), a darkened backdrop with the brand and the four steps down the left, and rounded panels ... |
| ui.hpp | What the installer's window offers to the rest of the program. The window itself is in ui.cpp. |
| util.cpp | Small helpers the whole installer uses: text, file paths, sizes, fingerprints of files, dates and the log. |
| util.hpp | Small helpers shared by the whole installer: text conversion, paths, files, disk space, SHA-256 and the running log. |
| valve_files.cpp | The code behind valve_files.hpp. |
| valve_files.hpp | Valve's own files, which never come from us. |

### installer_integration/native/tests

| File | What it does |
| --- | --- |
| fake_servers.py | Pretend download servers for the tests: good, slow, broken off, wrong size and not there at all. |
| run_whole_installer_tests.py | The whole installer, without its window, against a made-up Steam, made-up servers and a made-up game: python run_whole_installer_tests.py <folder with the built checks> [part of a name] Every check compares the whole game ... |
| steam_check_tests.cpp | Paused, offline, cut off: the real test's own log lines, played again second by second: steam_check_tests <the folder steam_log_lines>. |
| steam_copy_tests.cpp | Taking files out of a made-up Steam folder: Steam's own files must be the same afterwards, whatever an earlier try left behind. steam_copy_tests <an empty folder on an NTFS drive>. |
| steam_game_tests.cpp | Checks for reading Steam's own notes about its games. |
| steam_settings_tests.cpp | The player's settings while Steam works on CS:GO, in a made-up Steam folder: steam_settings_tests <an empty folder>. |
| steam_wait_tests.cpp | The wait for CS:GO in Steam, in a made-up Steam folder and with a made-up clock. |
| tests.cmake | How the tests are built. |
| whole_installer_tests.cpp | The whole installer without its window: run_whole_installer_tests.py starts this and plays the player, Steam and the servers. whole_installer_tests <install/update/repair/repair,button> <game folder> <work folder> [answers, ... |
