// The shared start of the install engine: folders, settings and the pieces the
// other engine files use.

#include "engine_internal.hpp"

namespace csi {

const char* const kInstallerVersion = "0.0.0";
const char* const kAppName = "CSGO Project";
const char* const kInstallFolderName = "CSGO Project";
const char* const kLauncherExe = "CsgoProjectLauncher.exe";
const char* const kLocalManifestName = ".cs_manifest.json";
const char* const kFileCheckName = ".cs_filecheck.txt";
const char* const kStagingName = ".cs-download";
const char* const kInstallerCopyName = "CSGO Project Installer.exe";

void Context::check_cancel() const
{
    if (cancelled()) {
        throw InstallError(InstallError::Cancelled, "the installer was closed");
    }
}

// ---------------------------------------------------------------------------
// Install location
// ---------------------------------------------------------------------------
std::string default_install_dir()
{
    return join_path(program_files_x86(), kInstallFolderName);
}

// the folder used last time, if it still has an install.
std::string saved_install_dir()
{
    std::wstring value;
    if (registry_string(HKEY_CURRENT_USER, widen(kRegistryKey), 0, L"InstallDir", value)) {
        const std::string dir = narrow(value);
        // An install, or a first install stopped part way (paused, closed).
        if (!dir.empty() && (looks_like_install(dir) || has_unfinished_install(dir))) {
            return dir;
        }
    }
    return std::string();
}

void remember_install_dir(const std::string& dir)
{
    HKEY key = nullptr;
    if (dir.empty()) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, widen(kRegistryKey).c_str(), L"InstallDir");
        return;
    }
    if (RegCreateKeyExW(HKEY_CURRENT_USER, widen(kRegistryKey).c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                        nullptr) == ERROR_SUCCESS) {
        const std::wstring value = widen(dir);
        RegSetValueExW(key, L"InstallDir", 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
    }
}

// a drive root gets its own folder.
std::string normalise_install_dir(const std::string& chosen)
{
    std::string dir = trim(chosen);
    if (dir.empty()) {
        return dir;
    }
    dir = absolute_path(dir);
    if (is_drive_root(dir)) {
        // D:\ on its own: the game gets its own folder there.
        dir = join_path(dir, kInstallFolderName);
    }
    return dir;
}

bool has_unfinished_install(const std::string& install_dir)
{
    return dir_exists(staging_dir(install_dir, false));
}

std::string staging_dir(const std::string& install_dir, bool create)
{
    const std::string path = join_path(install_dir, kStagingName);
    if (create) {
        make_dirs(path);
        set_hidden(path);
    }
    return path;
}

bool open_launcher_as_player(const std::string& install_dir)
{
    // The installer runs as administrator; a launcher started straight from
    // it would be too, and could not talk to a normal Steam. Asking Explorer
    // to open it starts it just as a double-click would.
    const std::string target = join_path(install_dir, kLauncherExe);
    if (!file_exists(target)) {
        return false;
    }
    wchar_t windows[MAX_PATH] = {0};
    const UINT length = GetWindowsDirectoryW(windows, MAX_PATH);
    const std::wstring explorer = (length > 0 && length < MAX_PATH ? std::wstring(windows, length) : L"C:\\Windows") +
                                  L"\\explorer.exe";
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", explorer.c_str(), quote_arg(target).c_str(), nullptr,
                                           SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

bool looks_like_install(const std::string& dir)
{
    return file_exists(join_path(dir, kLocalManifestName)) || file_exists(join_path(dir, kLauncherExe));
}

bool open_url_as_player(const std::string& url)
{
    // Through Explorer, so the browser opens as the player, not as administrator.
    if (!(starts_with(url, "https://") || starts_with(url, "http://"))) {
        return false;
    }
    if (test_mode()) {
        return true;
    }
    wchar_t windows[MAX_PATH] = {0};
    const UINT length = GetWindowsDirectoryW(windows, MAX_PATH);
    const std::wstring explorer = (length > 0 && length < MAX_PATH ? std::wstring(windows, length) : L"C:\\Windows") +
                                  L"\\explorer.exe";
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", explorer.c_str(), quote_arg(url).c_str(), nullptr,
                                           SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

}  // namespace csi
