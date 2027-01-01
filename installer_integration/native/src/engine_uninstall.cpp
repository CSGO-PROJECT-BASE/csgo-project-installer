// ---------------------------------------------------------------------------
// Uninstalling, and the installer deleting itself.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

// Removes the game folder. Files that are not ours stay, unless it is the game's
// own folder.
void remove_install_dir(Context& ctx, const std::string& dir)
{
    if (dir.empty() || !dir_exists(dir)) {
        ctx.log("Install folder not found (already removed?): " + dir);
        return;
    }
    const std::string normal = absolute_path(dir);
    if (is_drive_root(normal) || !looks_like_install(normal)) {
        throw InstallError(InstallError::Other,
                           "This folder does not look like a CS:GO Project install, so nothing was removed: " + normal);
    }
    if (lower(file_name(normal)) == lower(kInstallFolderName)) {
        // The game's own folder: all of it goes.
        ctx.log("Removing game files and launcher from: " + normal);
        if (!remove_tree(normal) && dir_exists(normal)) {
            // The one file allowed to stay is this installer itself, when it
            // was started from the game's folder: it goes when it closes.
            std::vector<std::string> left;
            list_files(normal, left);
            const std::string self = lower(exe_path());
            for (const std::string& relative : left) {
                if (lower(join_path(normal, relative)) != self) {
                    throw InstallError(InstallError::Permission,
                                       "Some files could not be removed (" + relative +
                                           "). Close the game and the launcher, then try again.");
                }
            }
        }
        ctx.log("Removed install folder: " + normal);
        return;
    }
    // Any other folder (the game was put straight into, say, D:\\Games) may
    // hold other things: only the game's own files go.
    Manifest record;
    if (!load_local_manifest(normal, record)) {
        throw InstallError(InstallError::Other,
                           "This folder is not called \"CSGO Project\" and has no record of which files are the "
                           "game's, so nothing was removed, to keep anything else in it safe: " + normal);
    }
    ctx.log("Removing the game's files from: " + normal);
    std::vector<std::string> paths;
    for (const FileEntry& entry : manifest_files(record)) {
        paths.push_back(entry.path);
    }
    paths.push_back(kLauncherExe);
    apply_deletions(ctx, normal, paths);
    remove_tree(staging_dir(normal, false));
    remove_file(join_path(normal, kLocalManifestName));
    remove_file(join_path(normal, kFileCheckName));
    ctx.log("Removed the game's files. The folder itself and anything else in it were left.");
}

// Removes what the installer left in the temporary folder.
void remove_temp_data(Context& ctx)
{
    const std::string temp = temp_dir();
    std::vector<std::string> targets;
    if (dir_exists(join_path(temp, "CsgoProjectInstaller_logs"))) {
        targets.push_back(join_path(temp, "CsgoProjectInstaller_logs"));
    }
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(widen(join_path(temp, "cs_installer_*")).c_str(), &data);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                targets.push_back(join_path(temp, narrow(data.cFileName)));
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    for (const std::string& path : targets) {
        remove_tree(path);
        ctx.log("Removed temporary data: " + path);
    }
}

namespace {

std::string g_self_delete_script;  // ready to run when the installer closes
void* g_self_delete_hold = nullptr;  // keeps that script from being changed until then
}  // namespace

// Removes this installer once it closes, and `folder` too (only if empty, unless
// whole_folder) when the installer was started from inside it.
bool schedule_self_delete(Context& ctx, const std::string& folder, bool whole_folder)
{
    if (test_mode() && !env("CS_NO_SELF_DELETE").empty()) {
        ctx.log("Test run: the installer is not removed.");
        return false;
    }
    // The paths reach the batch file through environment variables, not
    // written inside it: the file itself is plain English letters only, so
    // no character in a folder name can be misread by cmd, whatever the
    // language of Windows.
    const std::string exe = exe_path();
    const bool remove_folder = !folder.empty() && dir_exists(folder);
    SetEnvironmentVariableW(L"CS_REMOVE_EXE", widen(exe).c_str());
    SetEnvironmentVariableW(L"CS_REMOVE_DIR", remove_folder ? widen(folder).c_str() : nullptr);
    // 7 Oct 2026: the helper is kept in a folder only administrators
    // can change (the temporary folder, as before, if one cannot be made),
    // because it is run as administrator. It removes that folder at the end.
    const std::string script_folder = protected_work_folder();
    SetEnvironmentVariableW(L"CS_REMOVE_SCRIPT_DIR", script_folder.empty() ? nullptr : widen(script_folder).c_str());
    const std::string script_path = join_path(script_folder.empty() ? temp_dir() : script_folder,
                                              "cs_uninstall_" + std::to_string(GetCurrentProcessId()) + ".bat");
    // Waits (up to about two minutes) for the installer to close and removes
    // it; then, only once it is gone, the game folder it ran from (when
    // started from Apps and features); then itself.
    const std::string script = std::string("@echo off\r\n"
                                           "set /a tries=0\r\n"
                                           ":retry\r\n"
                                           "del /f /q \"%CS_REMOVE_EXE%\" >nul 2>&1\r\n"
                                           "if not exist \"%CS_REMOVE_EXE%\" goto removed\r\n"
                                           "set /a tries+=1\r\n"
                                           "if %tries% geq 60 goto finish\r\n"
                                           "ping 127.0.0.1 -n 3 >nul\r\n"
                                           "goto retry\r\n"
                                           ":removed\r\n") +
                               (remove_folder ? (whole_folder ? "if defined CS_REMOVE_DIR rmdir /s /q \"%CS_REMOVE_DIR%\" >nul 2>&1\r\n"
                                                              : "if defined CS_REMOVE_DIR rmdir \"%CS_REMOVE_DIR%\" >nul 2>&1\r\n")
                                              : "") +
                               ":finish\r\n"
                               "del /f /q \"%~f0\" >nul 2>&1 & if defined CS_REMOVE_SCRIPT_DIR rmdir "
                               "\"%CS_REMOVE_SCRIPT_DIR%\" >nul 2>&1\r\n";
    if (!write_file(script_path, script)) {
        ctx.log("Warning: the installer could not arrange to remove itself.");
        return false;
    }
    // Started as the installer closes (see start_self_delete), so the wait
    // is only for Windows to let go of the file, however long the player
    // leaves the last message on screen.
    g_self_delete_script = script_path;
    release_file(g_self_delete_hold);
    g_self_delete_hold = hold_file(script_path);  // let go of by Windows when the installer closes
    ctx.log("The installer will remove itself when it closes.");
    return true;
}

// Called as the installer closes: starts the removal prepared above, if any.
void start_self_delete()
{
    if (g_self_delete_script.empty()) {
        return;
    }
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info = {};
    const std::wstring cmd = widen(join_path(system_dir(false), "cmd.exe"));
    // /d: no AutoRun commands from the registry; /v:off: a ! in a path is kept.
    std::wstring line = quote_arg(narrow(cmd)) + L" /d /v:off /c " + quote_arg(g_self_delete_script);
    if (CreateProcessW(cmd.c_str(), &line[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                       widen(temp_dir()).c_str(), &startup, &info)) {
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }
    g_self_delete_script.clear();
}

std::string hide_user_folder(std::string text)
{
    // The Windows user name is part of folder paths; it is not the team's business.
    wchar_t buffer[MAX_PATH] = {0};
    const DWORD length = GetEnvironmentVariableW(L"USERPROFILE", buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return text;
    }
    // Any "\\Users\\<name>" too: a player may elevate with another account.
    {
        std::string low = lower(text);
        size_t at = 0;
        while ((at = low.find("\\users\\", at)) != std::string::npos) {
            const size_t name_start = at + 7;
            size_t name_end = name_start;
            while (name_end < text.size() && text[name_end] != '\\' && text[name_end] != '\r' &&
                   text[name_end] != '\n' && text[name_end] != '"') {
                ++name_end;
            }
            const std::string name = lower(text.substr(name_start, name_end - name_start));
            if (name_end > name_start && name != "public" && name != "default" && name != "(user)") {
                text.replace(name_start, name_end - name_start, "(user)");
                low = lower(text);
            }
            at = name_start + 1;
        }
    }
    const std::string profile = narrow(std::wstring(buffer, length));
    if (profile.size() < 4) {
        return text;
    }
    const std::string low_profile = lower(profile);
    std::string low = lower(text);
    size_t at = 0;
    while ((at = low.find(low_profile, at)) != std::string::npos) {
        text.replace(at, profile.size(), "%USERPROFILE%");
        low.replace(at, profile.size(), "%userprofile%");
        at += 13;
    }
    return text;
}

}  // namespace csi
