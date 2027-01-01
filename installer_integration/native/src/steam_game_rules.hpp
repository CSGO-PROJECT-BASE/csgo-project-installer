// Reading what Steam writes down about its games (28 Dec 2026). No files and
// no network here, so it can be checked on its own.
#pragma once

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace csi {
namespace steam_game {

// CS:GO as Valve gives it out for free since CS2: "csgo legacy". The same
// files are the csgo_legacy branch of app 730.
constexpr const char* kCsgo = "4465480";
constexpr const char* kCs2 = "730";
constexpr const char* kLegacyBranch = "csgo_legacy";

using Values = std::vector<std::pair<std::string, std::string>>;

inline std::string small_letters(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

// Valve's text format, flat: "libraryfolders/0/path" -> "D:\Steam". Names in
// small letters. Broken text gives what could be read, never a fault.
inline Values read_values(const std::string& text)
{
    Values out;
    std::vector<std::string> where;
    std::string name;
    bool have_name = false;
    size_t at = 0;
    while (at < text.size()) {
        const char c = text[at];
        if (c == '"') {
            std::string word;
            for (++at; at < text.size() && text[at] != '"'; ++at) {
                if (text[at] == '\\' && at + 1 < text.size()) {
                    ++at;
                }
                word.push_back(text[at]);
            }
            ++at;
            if (!have_name) {
                name = small_letters(word);
                have_name = true;
                continue;
            }
            std::string path;
            for (const std::string& part : where) {
                path += part + "/";
            }
            out.emplace_back(path + name, word);
            have_name = false;
        } else if (c == '{') {
            if (where.size() > 50) {
                return out;
            }
            where.push_back(have_name ? name : std::string());
            have_name = false;
            ++at;
        } else if (c == '}') {
            if (!where.empty()) {
                where.pop_back();
            }
            have_name = false;
            ++at;
        } else if (c == '/' && at + 1 < text.size() && text[at + 1] == '/') {
            while (at < text.size() && text[at] != '\n') {
                ++at;
            }
        } else {
            ++at;
        }
    }
    return out;
}

inline std::string value(const Values& values, const std::string& path)
{
    for (const auto& item : values) {
        if (item.first == path) {
            return item.second;
        }
    }
    return std::string();
}

// Every Steam library on the PC, from libraryfolders.vdf (new and old shape).
inline std::vector<std::string> libraries(const std::string& text)
{
    std::vector<std::string> out;
    for (const auto& item : read_values(text)) {
        const std::string start = "libraryfolders/";
        if (item.first.rfind(start, 0) != 0) {
            continue;
        }
        const std::string rest = item.first.substr(start.size());
        const bool newer = rest.size() > 5 && rest.compare(rest.size() - 5, 5, "/path") == 0;
        const bool older = !rest.empty() && rest.find_first_not_of("0123456789") == std::string::npos;
        if ((newer || older) && !item.second.empty()) {
            out.push_back(item.second);
        }
    }
    return out;
}

struct Progress {
    bool known = false;   // Steam has it, finished or not
    bool ready = false;   // all there, and Steam is not working on it now
    bool working = false; // Steam is checking, making room or putting files in place
    bool paused = false;  // stopped half way: the player has to press Resume in Steam
    std::string folder;   // the name under steamapps\common
    long long done = 0;
    long long total = 0;
};

// What an appmanifest file says. `app` is the number it should be about.
inline Progress read_game(const std::string& text, const std::string& app)
{
    Progress out;
    const Values values = read_values(text);
    if (value(values, "appstate/appid") != app) {
        return out;
    }
    if (app == kCs2 && small_letters(value(values, "appstate/userconfig/betakey")) != kLegacyBranch &&
        small_letters(value(values, "appstate/mountedconfig/betakey")) != kLegacyBranch) {
        return out;  // CS2 itself: not the game we need
    }
    out.folder = value(values, "appstate/installdir");
    if (out.folder.empty() || out.folder == "." || out.folder.find("..") != std::string::npos ||
        out.folder.find_first_of("/\\:") != std::string::npos) {
        return out;
    }
    out.known = true;
    const long flags = std::strtol(value(values, "appstate/stateflags").c_str(), nullptr, 10);
    // 4: installed. Files missing or damaged, or an update, check or removal
    // going on: wait until Steam is done.
    const long busy = 0x20 | 0x80 | 0x100 | 0x200 | 0x400 | 0x800 | 0x8000 | 0x10000 | 0x20000 | 0x40000 | 0x80000 | 0x100000 | 0x200000 | 0x400000;
    out.ready = (flags & 4) != 0 && (flags & busy) == 0;
    // Running, and not only waiting or paused.
    out.working = (flags & (0x100 | 0x20000 | 0x40000 | 0x80000 | 0x100000 | 0x200000 | 0x400000)) != 0 && (flags & 0x200) == 0;
    out.paused = !out.ready && (flags & 0x200) != 0;
    out.done = std::strtoll(value(values, "appstate/bytesdownloaded").c_str(), nullptr, 10);
    out.total = std::strtoll(value(values, "appstate/bytestodownload").c_str(), nullptr, 10);
    return out;
}

// ---- Room on the drives, before Steam starts ------------------------------
constexpr long long kSteamSize = 35LL * 1000 * 1000 * 1000;  // CS:GO on the drive, from Steam
constexpr long long kSteamDownload = 14800LL * 1000 * 1000;  // what Steam loads for it
constexpr long long kOurPart = 9LL * 1000 * 1000 * 1000;
constexpr long long kWholeGame = 42LL * 1000 * 1000 * 1000;  // our finished folder
constexpr long long kSpare = 1024LL * 1024 * 1024;
// Files from this size on may share their place on the drive with Steam's copy.
// Small ones, which people edit by hand, are always real copies.
constexpr long long kShareFrom = 1024LL * 1024;

// A program or a library is always a real copy: those are what an anti-virus
// or a repair writes into.
inline bool may_be_shared(const std::string& path, long long size)
{
    const std::string end = path.size() < 4 ? std::string() : small_letters(path.substr(path.size() - 4));
    return size >= kShareFrom && end != ".exe" && end != ".dll";
}

// Steam has the game in hand, though it may name no size: while it checks its
// copy (`checking`: this installer asked for that) or makes room, there is
// nothing for the player to press. No install window, no other way offered.
inline bool steam_is_at_it(const Progress& state, bool checking)
{
    return state.known && (state.total > 0 || state.working || state.paused || checking);
}

// When to open Steam's install window: not on one unreadable look, as Steam
// rewrites its notes while it downloads. A look is made every two seconds.
class AskSteam {
public:
    bool look(bool known, bool at_it)
    {
        if (known && at_it) {
            unknown_ = no_size_ = 0;
            return false;
        }
        unknown_ = known ? 0 : unknown_ + 1;
        no_size_ = known ? no_size_ + 1 : 0;
        return unknown_ >= 3 || no_size_ >= 15;
    }

private:
    int unknown_ = 0;
    int no_size_ = 0;
};

struct Need {
    long long to_write = 0;     // everything still missing in our folder
    long long shareable = 0;    // the part of it that need not take room twice
    bool can_share = false;     // our drive can do it (NTFS)
    bool steam_ready = false;   // Steam has the game already
    bool ours = false;          // because this installer asked Steam for it
    bool same_drive = false;    // Steam's finished copy is on our drive
    long long free_here = 0;    // on our drive
    long long free_other = -1;  // the most on another drive with a Steam library, -1: none
};

struct Room {
    bool enough = false;
    bool one_drive = false;     // Steam should put it on our drive
    long long here_one = 0;     // needed on our drive when Steam uses it too
    long long here_two = 0;     // needed on our drive when Steam uses another
};

inline Room room(const Need& need)
{
    Room out;
    const long long sharing = need.can_share ? need.to_write - need.shareable : need.to_write;
    if (need.steam_ready) {
        out.here_two = (need.ours && need.same_drive ? sharing : need.to_write) + kSpare;
        out.here_one = out.here_two;
        out.enough = need.free_here >= out.here_two;
        return out;
    }
    out.here_one = kSteamSize + sharing + kSpare;
    out.here_two = need.to_write + kSpare;
    out.one_drive = need.free_here >= out.here_one;
    out.enough = out.one_drive || (need.free_here >= out.here_two && need.free_other >= kSteamSize + kSpare);
    return out;
}

// Whether this installer had Steam fetch the game: only from its own note of
// when it asked, at most three days old. Anything else counts as the player's.
inline bool asked_by_us(long long noted, long long now)
{
    return noted > 0 && now >= noted && now - noted < 3 * 24 * 60 * 60;
}

}  // namespace steam_game
}  // namespace csi
