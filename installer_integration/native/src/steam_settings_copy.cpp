// The working code of steam_settings_copy.hpp (28 Dec 2026).

#include "steam_settings_copy.hpp"

#include "csgo_from_steam.hpp"
#include "engine_internal.hpp"
#include "steam_client.hpp"
#include "steam_settings_rules.hpp"

#include <tlhelp32.h>

namespace csi {
namespace steam_settings {

namespace {

constexpr const char* kOpenNote = "open.txt";            // the name of the copy in use
constexpr const char* kListName = "list.txt";            // written last: without it a copy is not whole
constexpr const char* kSeenName = "game was open.txt";
constexpr const char* kAwayName = "asked to remove.txt";  // when Steam was asked to uninstall its copy
constexpr const char* kHalfWritten = ".cs_put_back";

std::mutex g_lock;  // the start, the install and the watch run side by side

struct OneFile {
    std::string account;
    std::string path;  // below userdata\<account>\4465480
    std::string sha256;
};

struct Copy {
    std::string folder;
    long long made = 0;                       // when it was begun
    std::map<std::string, long long> played;  // every account, and when it last played
    std::vector<OneFile> files;
};

DWORD attributes(const std::string& path) { return GetFileAttributesW(widen(path).c_str()); }

bool is_link(const std::string& path)
{
    const DWORD a = attributes(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Everything in a folder. False when a part of it cannot be read. Links to
// other places are left out: nothing outside the folder is ever touched.
bool list_all(const std::string& top, const std::string& below, std::vector<std::string>& files, std::vector<std::string>* folders = nullptr)
{
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(widen(join_path(below.empty() ? top : join_path(top, below), "*")).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return false;
    }
    bool ok = true;
    do {
        const std::string name = narrow(data.cFileName);
        if (name == "." || name == ".." || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            continue;
        }
        const std::string child = below.empty() ? name : below + "\\" + name;
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            if (!ends_with(name, kHalfWritten)) {
                files.push_back(child);
            }
        } else if (folders) {
            folders->push_back(child);
        } else {
            ok = list_all(top, child, files) && ok;
        }
    } while (FindNextFileW(find, &data));
    ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(find);
    return ok;
}

std::string settings_folder(const std::string& steam, const std::string& account)
{
    return join_path(join_path(join_path(steam, "userdata"), account), steam_game::kCsgo);
}

bool all_accounts(const std::string& steam, std::vector<std::string>& out)
{
    const std::string top = join_path(steam, "userdata");
    if (!dir_exists(top)) {
        return true;  // nobody has signed in to this Steam yet
    }
    std::vector<std::string> files, folders;
    const bool ok = list_all(top, "", files, &folders);
    for (const std::string& name : folders) {
        if (name.find_first_not_of("0123456789") == std::string::npos) {
            out.push_back(name);
        }
    }
    return ok;
}

long long played_now(const std::string& steam, const std::string& account)
{
    const std::string path = join_path(join_path(join_path(steam, "userdata"), account), "config\\localconfig.vdf");
    std::string text;
    for (int i = 0; i < 5 && file_exists(path); ++i) {
        if (read_file(path, text)) {
            return last_played(text);
        }
        Sleep(100);  // Steam is writing it
    }
    return 0;
}

std::string time_name()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    char text[64];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d.%02d.%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return text;
}

std::string free_name(const std::string& folder, const std::string& name)
{
    std::string out = join_path(folder, name);
    for (int i = 2; attributes(out) != INVALID_FILE_ATTRIBUTES; ++i) {
        out = join_path(folder, name + " (" + std::to_string(i) + ")");
    }
    return out;
}

std::string print_of(const std::string& path) { return sha256_file(path, nullptr, nullptr); }

// A copy that is certainly the same, or none. The game may be writing it: a few tries.
std::string copy_checked(const std::string& from, const std::string& to)
{
    make_dirs(parent_path(to));
    for (int i = 0; i < 3; ++i) {
        remove_file(to);
        if (CopyFileW(widen(from).c_str(), widen(to).c_str(), TRUE)) {
            const std::string made = print_of(to);
            if (!made.empty() && made == print_of(from)) {
                return made;
            }
        }
        Sleep(200);
    }
    remove_file(to);
    return std::string();
}

// Reads the kept copy of the player's Steam settings.
bool read_copy(const Places& places, Copy& out)
{
    std::string name, text;
    if (!read_file(join_path(places.copies, kOpenNote), name)) {
        return false;
    }
    name = trim(name);
    if (name.empty() || name.find_first_of("/\\:") != std::string::npos || name.find("..") != std::string::npos) {
        return false;
    }
    out.folder = join_path(places.copies, name);
    if (!read_file(join_path(out.folder, kListName), text)) {
        return false;
    }
    bool whole = false;
    for (std::string line : split(text, '\n')) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::vector<std::string> part = split(line, '\t');
        const bool account = part.size() > 1 && !part[1].empty() && part[1].find_first_not_of("0123456789") == std::string::npos;
        if (part.size() == 3 && part[0] == "account" && account) {
            out.played[part[1]] = std::strtoll(part[2].c_str(), nullptr, 10);
        } else if (part.size() == 4 && part[0] == "file" && account && is_sha256(part[2]) && !safe_join(places.copies, part[3]).empty()) {
            out.files.push_back({part[1], part[3], part[2]});
        } else if (part.size() == 2 && part[0] == "made") {
            out.made = std::strtoll(part[1].c_str(), nullptr, 10);
        } else if (line == "end") {
            whole = true;
        }
    }
    return whole;
}

// True when nothing changed since the copy was made.
bool nothing_new(const Places& places, const Copy& copy)
{
    std::vector<std::string> accounts;
    size_t count = 0;
    if (!all_accounts(places.steam, accounts)) {
        return false;
    }
    for (const std::string& account : accounts) {
        const auto known = copy.played.find(account);
        if (known == copy.played.end() || known->second != played_now(places.steam, account)) {
            return false;
        }
        const std::string folder = settings_folder(places.steam, account);
        std::vector<std::string> files;
        if (dir_exists(folder) && !list_all(folder, "", files)) {
            return false;
        }
        count += files.size();
    }
    if (count != copy.files.size()) {
        return false;
    }
    for (const OneFile& file : copy.files) {
        if (print_of(join_path(settings_folder(places.steam, file.account), file.path)) != file.sha256 ||
            print_of(join_path(settings_folder(copy.folder, file.account), file.path)) != file.sha256) {
            return false;
        }
    }
    return true;
}

// No link anywhere between the account's folder and the file: this installer
// runs as administrator and must not be led to another place.
bool straight_way(const std::string& steam, const OneFile& file)
{
    std::string path = join_path(join_path(steam, "userdata"), file.account);
    if (is_link(path) || is_link(path = join_path(path, steam_game::kCsgo))) {
        return false;
    }
    std::string rest = file.path;
    std::replace(rest.begin(), rest.end(), '/', '\\');
    for (const std::string& part : split(rest, '\\')) {
        path = join_path(path, part);
        if (is_link(path)) {
            return false;
        }
    }
    return true;
}

bool same_size_and_time(const std::string& a, const std::string& b)
{
    WIN32_FILE_ATTRIBUTE_DATA x{}, y{};
    return GetFileAttributesExW(widen(a).c_str(), GetFileExInfoStandard, &x) &&
           GetFileAttributesExW(widen(b).c_str(), GetFileExInfoStandard, &y) && x.nFileSizeLow == y.nFileSizeLow &&
           x.nFileSizeHigh == y.nFileSizeHigh && CompareFileTime(&x.ftLastWriteTime, &y.ftLastWriteTime) == 0;
}

// The last change of any kind. Unlike the time Explorer shows, it cannot be
// an old one that came along with a copied file. 0: this drive has none.
long long changed_at(const std::string& path)
{
    HANDLE file = CreateFileW(widen(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return 0;
    }
    FILE_BASIC_INFO info{};
    const bool ok = GetFileInformationByHandleEx(file, FileBasicInfo, &info, sizeof(info)) != 0;
    CloseHandle(file);
    return ok && info.ChangeTime.QuadPart > 0 ? info.ChangeTime.QuadPart / 10000000 - 11644473600LL : 0;
}

long long removal_asked(const Copy& copy)
{
    std::string text;
    return read_file(join_path(copy.folder, kAwayName), text) ? std::strtoll(text.c_str(), nullptr, 10) : 0;
}

// `only_missing`: whatever is there now is the player's.
Result put_back_locked(const Places& places, bool game_running, const Say& log, bool only_missing = false)
{
    Result result;
    Copy copy;
    if (!read_copy(places, copy)) {
        return result;
    }
    const std::string seen_note = join_path(copy.folder, kSeenName);
    if (game_running) {
        if (!file_exists(seen_note)) {
            write_file(seen_note, "The game was open while Steam worked on CS:GO.\r\n");
        }
        for (const OneFile& file : copy.files) {
            result.failed += attributes(join_path(settings_folder(places.steam, file.account), file.path)) == INVALID_FILE_ATTRIBUTES ? 1 : 0;
        }
        return result;  // it writes its settings itself, and again when it closes
    }
    const steam_client::Logs logs = steam_client::logs(places.steam);
    std::map<std::string, Seen> seen;
    for (const auto& item : copy.played) {
        Seen& one = seen[item.first];
        one.kept = item.second;
        one.now = played_now(places.steam, item.first);
        one.now_is_install = steam_log::played_note_is_an_install(one.now, logs.work);
        one.no_run = logs.runs.none_since(copy.made) && logs.work.unsure < copy.made;
        one.game_seen = file_exists(seen_note);
    }
    std::string replaced;
    for (const OneFile& file : copy.files) {
        Seen& one = seen[file.account];
        const PutBack what = what_to_put_back(one);
        const std::string kept = join_path(settings_folder(copy.folder, file.account), file.path);
        const std::string there = join_path(settings_folder(places.steam, file.account), file.path);
        const bool missing = attributes(there) == INVALID_FILE_ATTRIBUTES;
        if ((!missing && same_size_and_time(kept, there)) || !straight_way(places.steam, file)) {
            continue;
        }
        if (!missing && (only_missing || what != PutBack::All || !steam_log::changed_by_steam(changed_at(there), logs.work))) {
            result.left += print_of(there) == file.sha256 ? 0 : 1;
            continue;
        }
        if (print_of(kept) != file.sha256) {
            ++result.failed;  // the copy itself was damaged
            ++result.damaged;
            continue;
        }
        if (!missing) {
            const std::string now = print_of(there);
            if (now == file.sha256) {
                continue;
            }
            // What is written over is kept as well.
            if (replaced.empty()) {
                replaced = free_name(copy.folder, "replaced " + time_name());
            }
            if (now.empty() || copy_checked(there, join_path(settings_folder(replaced, file.account), file.path)).empty()) {
                ++result.failed;
                continue;
            }
        }
        const std::string half = there + kHalfWritten;
        if (copy_checked(kept, half) != file.sha256 || !replace_file(half, there)) {
            remove_file(half);
            ++result.failed;
            continue;
        }
        ++result.put_back;
    }
    if (result.put_back > 0 && log) {
        log("Put back " + std::to_string(result.put_back) + " of the game's settings files that changed or went missing in Steam's folder.");
    }
    return result;
}

bool game_is_running()
{
    bool found = false;
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) {
        return false;
    }
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(all, &entry); more && !found; more = Process32NextW(all, &entry)) {
        found = lstrcmpiW(entry.szExeFile, L"csgo.exe") == 0 || lstrcmpiW(entry.szExeFile, L"CSGO Project.exe") == 0;
    }
    CloseHandle(all);
    return found;
}

std::string copies_folder()
{
    const std::string base = appdata_dir();
    return base.empty() ? std::string() : join_path(base, "CsgoProject\\Steam settings copy");
}

Places on_this_pc()
{
    return {csgo_from_steam::look().steam_folder, copies_folder()};
}

}  // namespace

// Keeps a copy of the player's settings before Steam's CS:GO is touched.
bool keep(const Places& places, bool game_running, const Say& log)
{
    std::lock_guard<std::mutex> guard(g_lock);
    if (places.steam.empty()) {
        return true;  // no Steam, no settings
    }
    if (places.copies.empty()) {
        return false;
    }
    // The first copy of this install stays the one that counts. When something
    // could not go back, what is there now may be spoilt: it must not become
    // the new copy, so Steam is not asked anything until it worked.
    const Result back = put_back_locked(places, game_running, log);
    if (back.failed > back.damaged) {
        if (log) {
            log("Some of the game's settings could not be put back yet (in use?), so the copy made before stays the one that counts.");
        }
        return false;
    }
    Copy old;
    if (read_copy(places, old)) {
        remove_file(join_path(old.folder, kAwayName));  // Steam gets a new request
        if (nothing_new(places, old)) {
            return true;
        }
        if (back.left > 0 && log) {
            log("Some of the game's settings are newer than the copy and were left alone. The older ones stay in " + old.folder);
        }
    }
    std::vector<std::string> accounts;
    if (!all_accounts(places.steam, accounts)) {
        return false;
    }
    const std::string folder = free_name(places.copies, time_name());
    std::string list = "made\t" + std::to_string(unix_now()) + "\r\n";
    int count = 0;
    for (const std::string& account : accounts) {
        // The time first: played while copying then reads as played since.
        list += "account\t" + account + "\t" + std::to_string(played_now(places.steam, account)) + "\r\n";
        const std::string from = settings_folder(places.steam, account);
        std::vector<std::string> files;
        if (dir_exists(from) && !list_all(from, "", files)) {
            return false;
        }
        for (const std::string& path : files) {
            const std::string print = copy_checked(join_path(from, path), join_path(settings_folder(folder, account), path));
            if (print.empty()) {
                if (log) {
                    log("A settings file in Steam's folder could not be copied: " + path);
                }
                return false;
            }
            list += "file\t" + account + "\t" + print + "\t" + path + "\r\n";
            ++count;
        }
    }
    make_dirs(folder);
    if ((game_running && !write_file(join_path(folder, kSeenName), "The game was open when this copy was made.\r\n")) ||
        !write_file_atomic(join_path(folder, kListName), list + "end\r\n") ||
        !write_file_atomic(join_path(places.copies, kOpenNote), file_name(folder))) {
        return false;
    }
    Copy made;
    if (!read_copy(places, made) || static_cast<int>(made.files.size()) != count) {
        return false;
    }
    if (log) {
        log("Copied " + std::to_string(count) + " of the game's settings files out of Steam's folder first: " + folder);
    }
    return true;
}

Result put_back(const Places& places, bool game_running, const Say& log)
{
    std::lock_guard<std::mutex> guard(g_lock);
    return put_back_locked(places, game_running, log);
}

bool is_open(const Places& places)
{
    return !places.copies.empty() && file_exists(join_path(places.copies, kOpenNote));
}

void finish(const Places& places)
{
    std::lock_guard<std::mutex> guard(g_lock);
    remove_file(join_path(places.copies, kOpenNote));  // only the note: the copies stay
}

void removal_was_asked(const Places& places, long long now)
{
    std::lock_guard<std::mutex> guard(g_lock);
    Copy copy;
    if (read_copy(places, copy)) {
        write_file(join_path(copy.folder, kAwayName), std::to_string(now));
    }
}

// Puts back what is due. True: the copy has done its work.
bool look_again(const Places& places, bool game_running, const Steam& steam, long long now, const Say& log)
{
    std::lock_guard<std::mutex> guard(g_lock);
    Copy copy;
    Ending at;
    at.steam_has_it = steam.has_it;
    at.install_going = steam.install_going;
    at.now = now;
    if (read_copy(places, copy)) {
        at.made = copy.made;
        at.asked_away = removal_asked(copy);
    }
    const bool kept = steam_keeps_it(at);
    const Result result = put_back_locked(places, game_running, log, kept);
    const bool gone = steam.there && !steam.has_it && !steam.install_going;
    // A damaged copy will not get better, so it is no reason to go on.
    return (kept || gone) && !game_running && result.failed == result.damaged;
}

// Before asking Steam anything. False: they could not all be copied, so Steam
// must not be asked.
bool keep_before_asking(const Say& log)
{
    for (int i = 0; i < 5; ++i) {  // a file in use is often free a moment later
        try {
            if (keep(on_this_pc(), game_is_running(), i == 0 ? log : Say())) {
                return true;
            }
        } catch (const std::exception&) {
        }
        Sleep(1000);
    }
    if (log) {
        log("The game's settings in Steam's folder could not be copied or put back, so Steam is not asked.");
    }
    return false;
}

void put_back_now(const Say& log)
{
    try {
        if (is_open({std::string(), copies_folder()})) {
            put_back(on_this_pc(), game_is_running(), log);
        }
    } catch (const std::exception&) {
    }
}

// When the installer opens: what happened after it was closed?
void look_at_start(const Say& log)
{
    try {
        if (!is_open({std::string(), copies_folder()})) {
            return;
        }
        const csgo_from_steam::Found found = csgo_from_steam::look();
        const Places places{found.steam_folder, copies_folder()};
        if (look_again(places, game_is_running(), {found.steam, found.state.known, csgo_from_steam::asked_lately()}, unix_now(), log)) {
            finish(places);
        }
    } catch (const std::exception&) {
    }
}

// After asking Steam to remove its copy, for as long as this window is open.
void watch_removal(const Say& log)
{
    static std::atomic<bool> watching{false};
    try {
        removal_was_asked(on_this_pc(), unix_now());
    } catch (const std::exception&) {
    }
    if (watching.exchange(true)) {
        return;
    }
    std::thread([log]() {
        int over = 0;
        while (is_open({std::string(), copies_folder()})) {
            Sleep(5000);
            try {
                const csgo_from_steam::Found found = csgo_from_steam::look();
                const Places places{found.steam_folder, copies_folder()};
                const bool done = look_again(places, game_is_running(), {found.steam, found.state.known, csgo_from_steam::asked_lately()},
                                             unix_now(), log);
                over = done ? over + 1 : 0;
                if (over >= 12) {  // a minute after Steam's copy went, or after a No
                    finish(places);
                }
            } catch (const std::exception&) {
            }
        }
        watching = false;
    }).detach();
}

}  // namespace steam_settings
}  // namespace csi
