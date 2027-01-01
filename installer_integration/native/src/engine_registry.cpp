// ---------------------------------------------------------------------------
// What Windows is told about the install, and the installer's saved settings.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

namespace {

// ---------------------------------------------------------------------------
// Apps and features, the installer's own copy, programs in use
// ---------------------------------------------------------------------------

const wchar_t* const kUninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\CsgoProject";

void set_string(HKEY key, const wchar_t* name, const std::string& value)
{
    const std::wstring wide = widen(value);
    RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(wide.c_str()),
                   static_cast<DWORD>((wide.size() + 1) * sizeof(wchar_t)));
}

void set_dword(HKEY key, const wchar_t* name, DWORD value)
{
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
}

}  // namespace

std::string installer_copy_path(const std::string& install_dir)
{
    return join_path(install_dir, kInstallerCopyName);
}

namespace {

// GAME CRASH FILES (15 Nov 2026). The game's own crash writer fails on
// players' PCs and leaves empty "(failed)...mdmp" files, so there was nothing
// to read. Windows Error Reporting writes the crash file from outside the
// game, which works even when the game is too broken to write its own. Only
// for CSGO Project.exe: small files, newest five kept, in each player's
// own %LOCALAPPDATA%\CrashDumps, where the launcher reads where it crashed
// and sends that one line to the host. Windows only reads this setting from
// the machine part of the registry (not the player's own part), which is why
// the installer, running as administrator, has to set it.
const wchar_t* const kGameCrashFilesKey =
    L"SOFTWARE\\Microsoft\\Windows\\Windows Error Reporting\\LocalDumps\\CSGO Project.exe";
}  // namespace

void keep_game_crash_files(Context& ctx)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kGameCrashFilesKey, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr,
                        &key, nullptr) != ERROR_SUCCESS) {
        ctx.log("Warning: Windows could not be asked to keep crash files of the game.");
        return;
    }
    const wchar_t folder[] = L"%LOCALAPPDATA%\\CrashDumps";
    RegSetValueExW(key, L"DumpFolder", 0, REG_EXPAND_SZ, reinterpret_cast<const BYTE*>(folder), sizeof(folder));
    set_dword(key, L"DumpType", 1);   // a small crash file, not the whole of memory
    set_dword(key, L"DumpCount", 5);  // the newest five
    RegCloseKey(key);
}

// 22 Dec 2026: csgoproject://invite/<CODE>, the link the website's verify
// page gives (for players who cannot use Discord). Opens this install's
// "CSGO Project Link.exe", which runs as the player (no permission prompt
// while the launcher is open). Review round 2: never the launcher itself, which
// runs as administrator; without the helper the link is not registered at all
// (and an old one for this install is removed). Only a code in our exact shape
// is taken from the address; it is shown and never sent by itself.
const wchar_t* const kLinkKey = L"Software\\Classes\\csgoproject";

void unregister_invite_link(const std::string& install_dir);

// Lets invite links open the launcher.
void register_invite_link(Context& ctx, const std::string& install_dir)
{
    const std::string helper = join_path(install_dir, "CSGO Project Link.exe");
    if (!file_exists(helper)) {
        ctx.log("Warning: CSGO Project Link.exe is missing, so the csgoproject:// link was not registered.");
        unregister_invite_link(install_dir);
        return;
    }
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kLinkKey, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        ctx.log("Warning: the csgoproject:// link could not be registered.");
        return;
    }
    set_string(key, L"", "URL:CS:GO Project");
    set_string(key, L"URL Protocol", "");
    HKEY command = nullptr;
    if (RegCreateKeyExW(key, L"shell\\open\\command", 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &command,
                        nullptr) == ERROR_SUCCESS) {
        set_string(command, L"", "\"" + helper + "\" \"%1\"");
        RegCloseKey(command);
    }
    RegCloseKey(key);
}

void unregister_invite_link(const std::string& install_dir)
{
    // Only when it still opens something in this install's folder.
    std::wstring command;
    if (!registry_string(HKEY_LOCAL_MACHINE, std::wstring(kLinkKey) + L"\\shell\\open\\command", KEY_WOW64_64KEY,
                         L"", command)) {
        return;
    }
    if (lower(narrow(command)).find(lower(join_path(install_dir, ""))) == std::string::npos) {
        return;
    }
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kLinkKey);
}

void register_app(Context& ctx, const std::string& install_dir, const std::string& version, long long bytes)
{
    keep_game_crash_files(ctx);  // first, so an early return below cannot skip it
    register_invite_link(ctx, install_dir);
    // A copy of this installer lives in the game's folder, so Windows'
    // "Apps and features" can uninstall the game, and the player can update
    // or check the files without downloading the installer again.
    const std::string copy = installer_copy_path(install_dir);
    const std::string self = exe_path();
    if (lower(copy) != lower(self)) {
        if (!CopyFileW(widen(self).c_str(), widen(copy).c_str(), FALSE)) {
            ctx.log("Warning: the installer could not keep a copy of itself in the game folder (" +
                    windows_error(GetLastError()) + ").");
        }
    }
    // Windows runs this copy as administrator (uninstalling from Apps and
    // features), so only administrators may change or replace it, even in a
    // folder on another drive that every user may write to.
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (file_exists(copy) &&
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;BU)",
                                                             SDDL_REVISION_1, &descriptor, nullptr)) {
        BOOL present = FALSE, defaulted = FALSE;
        PACL dacl = nullptr;
        if (GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted) && present) {
            std::wstring wide_copy = widen(copy);
            SetNamedSecurityInfoW(&wide_copy[0], SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                  dacl, nullptr);
        }
        LocalFree(descriptor);
    }
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        ctx.log("Warning: CS:GO Project could not be added to Apps and features.");
        return;
    }
    set_string(key, L"DisplayName", kAppName);
    set_string(key, L"DisplayVersion", version.empty() ? std::string("unknown") : version);
    set_string(key, L"Publisher", kAppName);
    set_string(key, L"InstallLocation", install_dir);
    set_string(key, L"DisplayIcon", join_path(install_dir, kLauncherExe));
    set_string(key, L"UninstallString", "\"" + copy + "\" --uninstall");
    set_string(key, L"URLInfoAbout", "https://www.example.com");
    set_dword(key, L"NoModify", 1);
    set_dword(key, L"NoRepair", 1);
    if (bytes > 0) {
        set_dword(key, L"EstimatedSize", static_cast<DWORD>(std::min<long long>(bytes / 1024, 0xFFFFFFFFLL)));
    }
    RegCloseKey(key);
}

void unregister_app(const std::string& install_dir)
{
    // Only the entry for this install: a second copy elsewhere keeps its own.
    std::wstring location;
    if (registry_string(HKEY_LOCAL_MACHINE, kUninstallKey, KEY_WOW64_64KEY, L"InstallLocation", location) &&
        lower(absolute_path(narrow(location))) != lower(absolute_path(install_dir))) {
        return;
    }
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, KEY_WOW64_64KEY, 0);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kGameCrashFilesKey, KEY_WOW64_64KEY, 0);
    unregister_invite_link(install_dir);
}

// ---------------------------------------------------------------------------
// The player's settings (speed limit, language), kept for next time
// ---------------------------------------------------------------------------
long long load_setting(const char* name, long long fallback)
{
    DWORD value = 0;
    return registry_dword(HKEY_CURRENT_USER, widen(kRegistryKey), 0, widen(name).c_str(), value)
               ? static_cast<long long>(value)
               : fallback;
}

void save_setting(const char* name, long long value)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, widen(kRegistryKey).c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                        nullptr) == ERROR_SUCCESS) {
        set_dword(key, widen(name).c_str(), static_cast<DWORD>(value));
        RegCloseKey(key);
    }
}

std::string load_setting_text(const char* name)
{
    std::wstring value;
    return registry_string(HKEY_CURRENT_USER, widen(kRegistryKey), 0, widen(name).c_str(), value) ? narrow(value)
                                                                                                 : std::string();
}

void save_setting_text(const char* name, const std::string& value)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, widen(kRegistryKey).c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                        nullptr) == ERROR_SUCCESS) {
        set_string(key, widen(name).c_str(), value);
        RegCloseKey(key);
    }
}

}  // namespace csi
