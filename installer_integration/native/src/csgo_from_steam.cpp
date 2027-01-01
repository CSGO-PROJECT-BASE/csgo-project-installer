// The working code of csgo_from_steam.hpp (28 Dec 2026).

#include "engine_internal.hpp"

#include "csgo_from_steam.hpp"
#include "steam_client.hpp"

namespace csi {
namespace csgo_from_steam {

namespace {

constexpr const char* kAskedNote = "SteamCsgoAsked";
constexpr const char* kCheckNote = "SteamCheckAsked";

// A folder that Steam was removed from can stay, and so can its note in Windows.
bool is_steam(const std::string& folder)
{
    return !folder.empty() && file_exists(join_path(folder, "steam.exe"));
}

std::string steam_folder()
{
    if (test_mode()) {
        const std::string made_up = strip_slash(env("CS_TEST_STEAM_FOLDER"));
        return is_steam(made_up) ? made_up : std::string();
    }
    std::wstring value;
    if (registry_string(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, L"SteamPath", value) && is_steam(narrow(value))) {
        return absolute_path(narrow(value));
    }
    // Started with another Windows account's administrator rights.
    if (registry_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", KEY_WOW64_32KEY, L"InstallPath", value) && is_steam(narrow(value))) {
        return absolute_path(narrow(value));
    }
    return std::string();
}

// Through Explorer, so Steam opens as the player, not as administrator.
bool open_steam(const std::string& address)
{
    if (test_mode()) {
        return true;
    }
    wchar_t windows[MAX_PATH] = {0};
    const UINT length = GetWindowsDirectoryW(windows, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    steam_client::let_it_come_in_front();
    const std::wstring explorer = std::wstring(windows, length) + L"\\explorer.exe";
    const HINSTANCE result =
        ShellExecuteW(nullptr, L"open", explorer.c_str(), quote_arg(address).c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~Handle() { close(); }
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
    void close()
    {
        if (ok()) {
            CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
    }
};

enum class Copied { Yes, NotTheSame, Full, Stopped };

// A second name in our folder for Steam's own file. False when that does not
// work here (another drive, no NTFS, a link, Steam still writing it): copy it.
bool share_one(Context& ctx, const std::string& from, const FileEntry& entry, const std::string& dest,
               const std::function<void(long long)>& moved)
{
    Handle in;
    // Nobody may write to it while it is read.
    in.h = CreateFileW(widen(from).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    BY_HANDLE_FILE_INFORMATION source{};
    if (!in.ok() || !GetFileInformationByHandle(in.h, &source)) {
        return false;
    }
    make_dirs(parent_path(dest));
    const std::string part = dest + ".part";
    remove_file(part);
    if (!CreateHardLinkW(widen(part).c_str(), widen(from).c_str(), nullptr)) {
        return false;
    }
    // Really the file that is being read, and not a link to somewhere else.
    bool good = false;
    {
        Handle ours;
        ours.h = CreateFileW(widen(part).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION made{};
        good = ours.ok() && GetFileInformationByHandle(ours.h, &made) &&
               made.dwVolumeSerialNumber == source.dwVolumeSerialNumber && made.nFileIndexHigh == source.nFileIndexHigh &&
               made.nFileIndexLow == source.nFileIndexLow;
    }
    long long counted = 0;
    if (good) {
        long long last = 0;
        good = sha256_handle(in.h, [&](long long done, long long) {
                   moved(done - last);
                   counted += done - last;
                   last = done;
               }, ctx.cancel) == entry.sha256;
    }
    in.close();
    if (!good || !replace_file(part, dest)) {
        remove_file(part);
        moved(-counted);
        return false;
    }
    return true;
}

// Copies and works out the fingerprint in one read. Only a file that matches
// takes its place in our folder.
Copied copy_one(Context& ctx, const std::string& from, const FileEntry& entry, const std::string& dest,
                const std::function<void(long long)>& moved)
{
    const std::string part = dest + ".part";
    Handle in, out;
    in.h = CreateFileW(widen(from).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    LARGE_INTEGER size{};
    if (!in.ok() || !GetFileSizeEx(in.h, &size) || size.QuadPart != entry.size) {
        return Copied::NotTheSame;
    }
    make_dirs(parent_path(dest));
    // One left by a power cut can be a second name for Steam's own file.
    // Writing into it would empty that one, so it goes first.
    remove_file(part);
    out.h = CreateFileW(widen(part).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!out.ok()) {
        throw InstallError(InstallError::Permission, entry.path + " could not be written (" + windows_error(GetLastError()) + ").");
    }
    Sha256Stream sum;
    std::vector<char> buffer(1024 * 1024);
    Copied result = Copied::Yes;
    while (true) {
        if (ctx.cancelled()) {
            result = Copied::Stopped;
            break;
        }
        DWORD got = 0;
        if (!ReadFile(in.h, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
            result = Copied::NotTheSame;  // cannot be read there
            break;
        }
        if (got == 0) {
            break;
        }
        DWORD put = 0;
        if (!WriteFile(out.h, buffer.data(), got, &put, nullptr) || put != got) {
            result = Copied::Full;
            break;
        }
        sum.update(buffer.data(), got);
        moved(got);
    }
    out.close();
    if (result == Copied::Yes && sum.finish() != entry.sha256) {
        result = Copied::NotTheSame;
    }
    if (result != Copied::Yes) {
        remove_file(part);
        return result;
    }
    if (!replace_file(part, dest)) {
        const DWORD code = GetLastError();
        remove_file(part);
        throw InstallError(InstallError::Permission, entry.path + " could not be replaced (" + windows_error(code) +
                                                         "). Close the game and the launcher, then try again.");
    }
    return Copied::Yes;
}

}  // namespace

// A finished copy first, else one that Steam is working on.
Found look()
{
    Found best;
    best.steam_folder = steam_folder();
    best.steam = !best.steam_folder.empty();
    if (!best.steam) {
        return best;
    }
    std::vector<std::string>& places = best.places;
    places = {best.steam_folder};
    std::string text;
    if (read_file(join_path(best.steam_folder, "steamapps\\libraryfolders.vdf"), text)) {
        for (const std::string& place : steam_game::libraries(text)) {
            places.push_back(place);
        }
    }
    for (const std::string& place : places) {
        best.traces = best.traces || dir_exists(join_path(place, "steamapps\\common\\csgo legacy"));
    }
    for (const char* app : {steam_game::kCsgo, steam_game::kCs2}) {
        for (const std::string& place : places) {
            const std::string apps = join_path(place, "steamapps");
            if (!read_file(join_path(apps, std::string("appmanifest_") + app + ".acf"), text)) {
                continue;
            }
            Found one = best;
            one.state = steam_game::read_game(text, app);
            if (!one.state.known) {
                continue;
            }
            one.app = app;
            one.folder = join_path(join_path(apps, "common"), one.state.folder);
            one.state.ready = one.state.ready && dir_exists(join_path(one.folder, "csgo"));
            if (one.state.ready) {
                return one;
            }
            if (best.app.empty()) {
                best = one;
            }
        }
    }
    return best;
}

bool ask_steam_to_install()
{
    return open_steam(std::string("steam://install/") + steam_game::kCsgo);
}

void note_asked(const Found& before)
{
    if (before.steam && !before.state.known && !before.traces) {
        save_setting_text(kAskedNote, std::to_string(unix_now()));
    }
}

bool asked_lately()
{
    return steam_game::asked_by_us(std::strtoll(load_setting_text(kAskedNote).c_str(), nullptr, 10), unix_now());
}

bool fetched_by_us(const Found& found)
{
    return found.app == steam_game::kCsgo && asked_lately();
}

void forget_asked()
{
    save_setting_text(kAskedNote, "");
}

bool show_in_steam()
{
    return open_steam(std::string("steam://store/") + steam_game::kCsgo);
}

bool ask_steam_to_remove()
{
    return open_steam(std::string("steam://uninstall/") + steam_game::kCsgo);
}

bool ask_steam_to_check(const std::string& app)
{
    save_setting_text(kCheckNote, std::to_string(unix_now()));
    return open_steam("steam://validate/" + app);
}

long long check_asked_at()
{
    return std::strtoll(load_setting_text(kCheckNote).c_str(), nullptr, 10);
}

// Takes every entry that Steam's copy has with the right fingerprint. Gives back
// the ones it does not have. `share`: big files get a second name instead of a
// copy where the drive can do it (see the top).
std::vector<FileEntry> copy_files(Context& ctx, const std::string& steam_folder, const std::vector<FileEntry>& entries,
                                  const std::string& install_dir, bool share,
                                  const std::function<void(long long, long long)>& progress, FileCheckCache& known)
{
    long long total = 1;
    std::vector<char> there(entries.size(), 0);
    for (size_t i = 0; i < entries.size(); ++i) {
        const std::string from = safe_join(steam_folder, entries[i].path);
        there[i] = !from.empty() && is_sha256(entries[i].sha256) && !is_player_owned(entries[i].path) &&
                   file_size(from) == entries[i].size;
        total += there[i] ? entries[i].size : 0;
    }
    std::mutex lock;
    size_t next = 0;
    long long done = 0;
    std::unique_ptr<InstallError> problem;
    std::vector<char> missing(entries.size(), 1);
    auto worker = [&]() {
        while (!ctx.cancelled()) {
            size_t index;
            {
                std::lock_guard<std::mutex> guard(lock);
                while (next < entries.size() && !there[next]) {
                    ++next;
                }
                if (next >= entries.size() || problem) {
                    return;
                }
                index = next++;
            }
            const FileEntry& entry = entries[index];
            try {
                const std::string dest = safe_join(install_dir, entry.path);
                if (dest.empty()) {
                    continue;
                }
                const std::string from = safe_join(steam_folder, entry.path);
                const auto moved = [&](long long bytes) {
                    std::lock_guard<std::mutex> guard(lock);
                    done += bytes;
                    if (progress) {
                        progress(std::min(done, total), total);
                    }
                };
                Copied result = Copied::NotTheSame;
                if (share && steam_game::may_be_shared(entry.path, entry.size) && share_one(ctx, from, entry, dest, moved)) {
                    result = Copied::Yes;
                } else if (ctx.cancelled()) {
                    break;
                } else {
                    result = copy_one(ctx, from, entry, dest, moved);
                }
                if (result == Copied::Full) {
                    throw InstallError(InstallError::Disk, "Not enough free disk space to copy " + entry.path + ".");
                }
                if (result == Copied::Yes) {
                    FileStamp stamp;
                    if (file_stamp(dest, stamp)) {
                        known.record(entry.path, stamp, entry.sha256, unix_now());
                    }
                    std::lock_guard<std::mutex> guard(lock);
                    missing[index] = 0;
                }
            } catch (const InstallError& error) {
                std::lock_guard<std::mutex> guard(lock);
                if (!problem) {
                    problem.reset(new InstallError(error));
                }
            } catch (const std::exception& error) {
                std::lock_guard<std::mutex> guard(lock);
                if (!problem) {
                    problem.reset(new InstallError(InstallError::Other, entry.path + ": " + error.what()));
                }
            }
        }
    };
    std::vector<std::thread> threads;
    const int count = std::max(1, std::min({4, reader_threads(steam_folder), reader_threads(install_dir)}));
    for (int i = 0; i < count; ++i) {
        threads.emplace_back(worker);
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    ctx.check_cancel();
    if (problem) {
        throw *problem;
    }
    std::vector<FileEntry> rest;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (missing[i]) {
            rest.push_back(entries[i]);
        }
    }
    return rest;
}

}  // namespace csgo_from_steam
}  // namespace csi
