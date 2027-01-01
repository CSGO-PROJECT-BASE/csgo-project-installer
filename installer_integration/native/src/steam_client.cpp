// The working code of steam_client.hpp (28 Dec 2026).

#include "steam_client.hpp"

#include "engine_internal.hpp"

namespace csi {
namespace steam_client {

namespace {

constexpr long long kMostRead = 16LL * 1024 * 1024;  // the newest part of a very long log

// Steam has its logs open for writing all the time.
bool read_end(const std::string& path, std::string& out, long long most = kMostRead)
{
    out.clear();
    HANDLE file = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER size{}, from{};
    bool ok = GetFileSizeEx(file, &size) != 0;
    if (ok && size.QuadPart > most) {
        from.QuadPart = size.QuadPart - most;
        ok = SetFilePointerEx(file, from, nullptr, FILE_BEGIN) != 0;
    }
    std::vector<char> buffer(1024 * 1024);
    DWORD got = 0;
    while (ok && static_cast<long long>(out.size()) < most && (ok = ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) != 0) &&
           got > 0) {
        out.append(buffer.data(), got);
    }
    CloseHandle(file);
    return ok;
}

// By opening it: the folder's own list shows the size of an open file late.
long long size_now(const std::string& path)
{
    HANDLE file = CreateFileW(widen(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    LARGE_INTEGER size{};
    const bool ok = file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &size);
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
    }
    return ok ? size.QuadPart : -1;
}

DWORD active_user(bool& known)
{
    DWORD user = 0;
    known = registry_dword(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", 0, L"ActiveUser", user);
    return user;
}

// Steam's program among all that run. False: that cannot be seen. Two for a
// moment, when a link of ours is handed to a Steam that is open already.
bool find_steam(std::vector<DWORD>& ids)
{
    ids.clear();
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) {
        return false;
    }
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(all, &entry); more; more = Process32NextW(all, &entry)) {
        if (lstrcmpiW(entry.szExeFile, L"steam.exe") == 0) {
            ids.push_back(entry.th32ProcessID);
        }
    }
    CloseHandle(all);
    return true;
}

}  // namespace

bool running()
{
    if (test_mode()) {
        return env("CS_TEST_STEAM_CLOSED").empty();
    }
    std::vector<DWORD> ids;
    return !find_steam(ids) || !ids.empty();  // cannot be seen: carry on as if it is open
}

// When the Steam that runs now was started, as unix time. 0: not running, or not
// known.
long long opened()
{
    if (test_mode()) {
        return std::strtoll(env("CS_TEST_STEAM_OPENED").c_str(), nullptr, 10);
    }
    std::vector<DWORD> ids;
    find_steam(ids);
    long long first = 0;
    for (const DWORD id : ids) {
        HANDLE steam = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
        FILETIME began{}, ended{}, kernel{}, user{};
        if (steam != nullptr && GetProcessTimes(steam, &began, &ended, &kernel, &user)) {
            const long long ticks = static_cast<long long>((static_cast<unsigned long long>(began.dwHighDateTime) << 32) | began.dwLowDateTime);
            const long long when = ticks / 10000000 - 11644473600LL;
            first = first == 0 ? when : std::min(first, when);
        }
        if (steam != nullptr) {
            CloseHandle(steam);
        }
    }
    return first;
}

bool signed_in()
{
    bool known = false;
    const DWORD user = test_mode() ? 1 : active_user(known);
    return !known || user != 0;
}

bool open(const std::string& steam_folder)
{
    if (test_mode()) {
        return true;
    }
    const std::string program = join_path(steam_folder, "steam.exe");
    wchar_t windows[MAX_PATH] = {0};
    const UINT length = GetWindowsDirectoryW(windows, MAX_PATH);
    if (!file_exists(program) || length == 0 || length >= MAX_PATH) {
        return false;
    }
    let_it_come_in_front();
    // Through Explorer, so Steam runs as the player, not as administrator.
    const std::wstring explorer = std::wstring(windows, length) + L"\\explorer.exe";
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", explorer.c_str(), quote_arg(program).c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

void let_it_come_in_front()
{
    if (!test_mode()) {
        AllowSetForegroundWindow(ASFW_ANY);
    }
}

// The logs are read again only when they grew.
Logs logs(const std::string& steam_folder)
{
    static std::mutex lock;
    static std::map<std::string, std::vector<long long>> seen;
    static std::map<std::string, Logs> kept;
    std::lock_guard<std::mutex> guard(lock);
    const std::string folder = join_path(steam_folder, "logs");
    const std::string content = join_path(folder, "content_log.txt"), games = join_path(folder, "gameprocess_log.txt");
    const long long since = opened();
    const std::vector<long long> now = {size_now(content), size_now(games), since};
    const auto known = seen.find(steam_folder);
    if (known != seen.end() && known->second == now) {
        return kept[steam_folder];
    }
    Logs out;
    // Steam puts a full log aside as ".previous" and starts a new one.
    const auto both = [&](const char* name) {
        std::string before, text;
        read_end(join_path(folder, std::string(name) + ".previous.txt"), before);
        if (!read_end(join_path(folder, std::string(name) + ".txt"), text)) {
            return std::string();
        }
        return before.empty() ? text : before + "\n" + text;
    };
    out.work = steam_log::read_work(both("content_log"), since);
    out.runs = steam_log::read_runs(both("gameprocess_log"));
    seen[steam_folder] = now;
    kept[steam_folder] = out;
    return out;
}

steam_log::Line line(const std::string& steam_folder)
{
    std::string text;
    if (!read_end(join_path(steam_folder, "logs\\connection_log.txt"), text, 512 * 1024)) {
        text.clear();
    }
    const steam_log::Line out = steam_log::read_line(text);
    return out == steam_log::Line::Unknown && !signed_in() ? steam_log::Line::Offline : out;
}

long long library_stamp(const std::string& steam_folder)
{
    bool known = false;
    const DWORD user = test_mode() ? 111 : active_user(known);
    FileStamp stamp;
    if (user == 0 || !file_stamp(join_path(steam_folder, "userdata\\" + std::to_string(user) + "\\config\\licensecache"), stamp)) {
        return 0;
    }
    return static_cast<long long>(stamp.written);
}

}  // namespace steam_client
}  // namespace csi
