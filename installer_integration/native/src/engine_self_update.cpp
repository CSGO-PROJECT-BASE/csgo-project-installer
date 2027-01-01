// ---------------------------------------------------------------------------
// Getting a newer installer.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

// ---------------------------------------------------------------------------
// A newer installer
// ---------------------------------------------------------------------------
bool version_newer(const std::string& candidate, const std::string& current)
{
    const std::vector<std::string> a = split(trim(candidate), '.'), b = split(trim(current), '.');
    for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
        const long long x = i < a.size() ? std::strtoll(a[i].c_str(), nullptr, 10) : 0;
        const long long y = i < b.size() ? std::strtoll(b[i].c_str(), nullptr, 10) : 0;
        if (x != y) {
            return x > y;
        }
    }
    return false;
}

namespace {

// A folder only administrators can write to, for the new installer while it
// is checked and started: nothing else on the PC can swap it in between.
// A newer installer is fetched into a folder made fresh for it, with a name
// nobody can guess, owned by Administrators and changeable by nobody else:
// %ProgramData%\CsgoProject\Update-<random>. The folder is created with
// its permissions in one step (never an existing folder whose permissions are
// changed afterwards, which a planted link could point anywhere).
const wchar_t* const kUpdateFolderSddl = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)";

bool is_plain_folder(const std::string& path)
{
    const DWORD attributes = GetFileAttributesW(widen(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Earlier update folders, except the one this installer is running from.
void remove_old_update_folders(const std::string& root, const char* prefix)
{
    const std::string running = lower(exe_dir());
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(widen(join_path(root, std::string(prefix) + "*")).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            continue;
        }
        const std::string folder = join_path(root, narrow(data.cFileName));
        if (lower(folder) == running) {
            continue;
        }
        WIN32_FIND_DATAW inner;
        // "Parts-" folders can also hold the uninstall helper, a .bat.
        HANDLE files = FindFirstFileW(widen(join_path(folder, prefix[0] == 'P' ? "*" : "*.exe")).c_str(), &inner);
        if (files != INVALID_HANDLE_VALUE) {
            do {
                if (!(inner.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
                    DeleteFileW(widen(join_path(folder, narrow(inner.cFileName))).c_str());
                }
            } while (FindNextFileW(files, &inner));
            FindClose(files);
        }
        RemoveDirectoryW(widen(folder).c_str());
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

// Makes a folder for the installer's own update that nobody else can write in.
std::string fresh_update_folder(const char* prefix = "Update-")
{
    wchar_t* base = nullptr;
    std::string root;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &base)) && base) {
        root = join_path(narrow(base), "CsgoProject");
    }
    if (base) {
        CoTaskMemFree(base);
    }
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (root.empty() ||
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(kUpdateFolderSddl, SDDL_REVISION_1, &descriptor, nullptr)) {
        return std::string();
    }
    SECURITY_ATTRIBUTES attributes = {sizeof(attributes), descriptor, FALSE};
    CreateDirectoryW(widen(root).c_str(), &attributes);  // already there is fine
    std::string folder;
    if (is_plain_folder(root)) {
        remove_old_update_folders(root, prefix);
        for (int attempt = 0; attempt < 8 && folder.empty(); ++attempt) {
            unsigned char bytes[8] = {0};
            BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
            char name[32];
            std::snprintf(name, sizeof(name), "%s%02x%02x%02x%02x%02x%02x%02x%02x", prefix, bytes[0], bytes[1], bytes[2],
                          bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]);
            const std::string candidate = join_path(root, name);
            // Fails if anything already has that name: only a folder made
            // here, now, with these permissions is used.
            if (CreateDirectoryW(widen(candidate).c_str(), &attributes)) {
                folder = candidate;
            }
        }
    }
    LocalFree(descriptor);
    return folder;
}

// The fetched installer, held open from its checksum until this installer
// closes: nothing can change, move or replace it (or rename its folder) in
// between, so the file that was checked is the file that is started.
HANDLE g_new_installer_lock = nullptr;
}  // namespace

// 7 Oct 2026: Microsoft's setup programs (Visual C++, WebView2,
// DirectX) and the uninstall helper used to be saved in the game's download
// folder or the temporary folder and then run as administrator. When the
// game is on a drive every user may write to (D:\\Games), another program
// could have swapped one before it ran. They now go in a folder only
// administrators can change, like the installer's own update.
std::string protected_work_folder()
{
    return fresh_update_folder("Parts-");
}

void* hold_file(const std::string& path)
{
    // Others may read (and run) it; nobody may change, replace or delete it.
    HANDLE handle = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    return handle == INVALID_HANDLE_VALUE ? nullptr : handle;
}

void release_file(void* held)
{
    if (held) {
        CloseHandle(static_cast<HANDLE>(held));
    }
}

// Fetches the newer installer into a folder only administrators can change, and
// checks it against the release's checksum.
bool download_new_installer(const HelpInfo& help, const ProgressFn& progress, const std::atomic<bool>* cancel,
                            std::string& path, std::string& error)
{
    if (help.installer_urls.empty() || !is_sha256(help.installer_sha256) || !plain_version(help.installer_version)) {
        error = "the release does not say where the new installer is, or its checksum";
        return false;
    }
    const std::string folder = fresh_update_folder();
    if (folder.empty()) {
        error = "a safe place for the new installer could not be made";
        return false;
    }
    path = join_path(folder, "CsgoProjectInstaller-" + help.installer_version + ".exe");
    if (!download_any(help.installer_urls, path, false, progress, cancel, error)) {
        remove_file(path);
        return false;
    }
    // Locked first (reading allowed, nothing else), then checked: only a file
    // that matches the release's checksum is ever started.
    HANDLE lock = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        remove_file(path);
        error = "the new installer could not be opened";
        return false;
    }
    if (sha256_file(path, nullptr, cancel) != help.installer_sha256) {
        CloseHandle(lock);
        remove_file(path);
        error = "the new installer did not match its checksum";
        return false;
    }
    if (g_new_installer_lock) {
        CloseHandle(g_new_installer_lock);
    }
    g_new_installer_lock = lock;  // closed by Windows when this installer exits
    return true;
}

}  // namespace csi
