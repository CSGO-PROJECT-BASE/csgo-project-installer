// Small helpers the whole installer uses: text, file paths, sizes,
// fingerprints of files, dates and the log.

#include "util.hpp"

#include <bcrypt.h>
#include <shlobj.h>
#include <winioctl.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <memory>
#include <thread>

namespace csi {

std::wstring widen(const std::string& text)
{
    if (text.empty()) {
        return std::wstring();
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], size);
    return out;
}

std::string narrow(const std::wstring& text)
{
    if (text.empty()) {
        return std::string();
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], size, nullptr, nullptr);
    return out;
}

std::string trim(const std::string& text)
{
    size_t start = 0;
    size_t end = text.size();
    while (start < end && static_cast<unsigned char>(text[start]) <= ' ') {
        ++start;
    }
    while (end > start && static_cast<unsigned char>(text[end - 1]) <= ' ') {
        --end;
    }
    return text.substr(start, end - start);
}

std::string lower(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

bool ends_with(const std::string& text, const std::string& suffix)
{
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool starts_with(const std::string& text, const std::string& prefix)
{
    return text.compare(0, prefix.size(), prefix) == 0;
}

std::vector<std::string> split(const std::string& text, char separator)
{
    std::vector<std::string> parts;
    std::string current;
    for (const char c : text) {
        if (c == separator) {
            parts.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    parts.push_back(current);
    return parts;
}

// "13.4 GB", "2m 14s".
std::string human_size(double bytes)
{
    static const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    int unit = 0;
    while (bytes >= 1024.0 && unit < 4) {
        bytes /= 1024.0;
        ++unit;
    }
    char buffer[32];
    if (unit == 0) {
        std::snprintf(buffer, sizeof(buffer), "%.0f %s", bytes, units[unit]);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.1f %s", bytes, units[unit]);
    }
    return buffer;
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
std::string human_duration(double seconds)
{
    if (seconds < 0) {
        return "...";
    }
    const long long total = static_cast<long long>(seconds + 0.5);
    const long long hours = total / 3600;
    const long long minutes = (total % 3600) / 60;
    const long long secs = total % 60;
    char buffer[32];
    if (hours > 0) {
        std::snprintf(buffer, sizeof(buffer), "%lldh %02lldm", hours, minutes);
    } else if (minutes > 0) {
        std::snprintf(buffer, sizeof(buffer), "%lldm %02llds", minutes, secs);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%llds", secs);
    }
    return buffer;
}

std::string with_commas(long long value)
{
    std::string digits = std::to_string(value < 0 ? -value : value);
    std::string out;
    int count = 0;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        if (count && count % 3 == 0) {
            out.push_back(',');
        }
        out.push_back(*it);
        ++count;
    }
    if (value < 0) {
        out.push_back('-');
    }
    std::reverse(out.begin(), out.end());
    return out;
}

// Paths (UTF-8, backslashes).
std::string join_path(const std::string& a, const std::string& b)
{
    if (a.empty()) {
        return b;
    }
    std::string right = b;
    for (char& c : right) {
        if (c == '/') {
            c = '\\';
        }
    }
    if (a.back() == '\\' || a.back() == '/') {
        return a + right;
    }
    return a + "\\" + right;
}

std::string parent_path(const std::string& path)
{
    std::string p = path;
    while (p.size() > 3 && (p.back() == '\\' || p.back() == '/')) {
        p.pop_back();
    }
    const size_t slash = p.find_last_of("\\/");
    if (slash == std::string::npos) {
        return std::string();
    }
    if (slash == 2 && p.size() > 1 && p[1] == ':') {
        return p.substr(0, 3);  // "C:\"
    }
    return p.substr(0, slash);
}

std::string file_name(const std::string& path)
{
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string absolute_path(const std::string& path)
{
    const std::wstring wide = widen(path);
    wchar_t buffer[4096];
    const DWORD length = GetFullPathNameW(wide.c_str(), 4096, buffer, nullptr);
    if (length == 0 || length >= 4096) {
        return path;
    }
    std::string out = narrow(std::wstring(buffer, length));
    while (out.size() > 3 && (out.back() == '\\' || out.back() == '/')) {
        out.pop_back();
    }
    return out;
}

bool is_drive_root(const std::string& path)
{
    const std::string abs = absolute_path(path);
    return abs.size() <= 3 && abs.size() >= 2 && abs[1] == ':';
}

bool file_exists(const std::string& path)
{
    const DWORD attributes = GetFileAttributesW(widen(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool dir_exists(const std::string& path)
{
    const DWORD attributes = GetFileAttributesW(widen(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

long long file_size(const std::string& path)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(widen(path).c_str(), GetFileExInfoStandard, &data) ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return -1;
    }
    return (static_cast<long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

bool make_dirs(const std::string& path)
{
    if (path.empty() || dir_exists(path)) {
        return true;
    }
    const std::string parent = parent_path(path);
    if (!parent.empty() && parent != path && !dir_exists(parent)) {
        make_dirs(parent);
    }
    return CreateDirectoryW(widen(path).c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool remove_file(const std::string& path)
{
    const std::wstring wide = widen(path);
    SetFileAttributesW(wide.c_str(), FILE_ATTRIBUTE_NORMAL);
    return DeleteFileW(wide.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

// Removes a folder with everything in it.
bool remove_tree(const std::string& path)
{
    if (!dir_exists(path)) {
        return remove_file(path);
    }
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(widen(join_path(path, "*")).c_str(), &data);
    bool ok = true;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = data.cFileName;
            if (name == L"." || name == L"..") {
                continue;
            }
            const std::string child = join_path(path, narrow(name));
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                ok = remove_tree(child) && ok;
            } else if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                ok = RemoveDirectoryW(widen(child).c_str()) && ok;  // a link: never follow it
            } else {
                ok = remove_file(child) && ok;
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    SetFileAttributesW(widen(path).c_str(), FILE_ATTRIBUTE_NORMAL);
    return RemoveDirectoryW(widen(path).c_str()) && ok;
}

bool replace_file(const std::string& from, const std::string& to)
{
    SetFileAttributesW(widen(to).c_str(), FILE_ATTRIBUTE_NORMAL);
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (MoveFileExW(widen(from).c_str(), widen(to).c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        // An antivirus program scanning the new file holds it for a moment.
        Sleep(200 * (attempt + 1));
    }
    return false;
}

// Reads a whole file.
bool read_file(const std::string& path, std::string& out)
{
    out.clear();
    HANDLE file = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    char buffer[65536];
    DWORD got = 0;
    bool ok = true;
    while (true) {
        if (!ReadFile(file, buffer, sizeof(buffer), &got, nullptr)) {
            ok = false;
            break;
        }
        if (got == 0) {
            break;
        }
        out.append(buffer, got);
    }
    CloseHandle(file);
    return ok;
}

bool write_file(const std::string& path, const std::string& data)
{
    HANDLE file = CreateFileW(widen(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool ok = data.empty() ||
                    (WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                     written == data.size());
    CloseHandle(file);
    return ok;
}

bool write_file_atomic(const std::string& path, const std::string& data)
{
    const std::string temp = path + ".tmp";
    return write_file(temp, data) && replace_file(temp, path);
}

void set_hidden(const std::string& path)
{
    const std::wstring wide = widen(path);
    const DWORD attributes = GetFileAttributesW(wide.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        SetFileAttributesW(wide.c_str(), attributes | FILE_ATTRIBUTE_HIDDEN);
    }
}

bool is_writable_dir(const std::string& path)
{
    if (!make_dirs(path)) {
        return false;
    }
    const std::string probe = join_path(path, ".cs_write_test");
    if (!write_file(probe, "x")) {
        return false;
    }
    remove_file(probe);
    return true;
}

long long free_bytes(const std::string& path)
{
    std::string probe = absolute_path(path);
    while (!probe.empty() && !dir_exists(probe)) {
        const std::string parent = parent_path(probe);
        if (parent == probe || parent.empty()) {
            break;
        }
        probe = parent;
    }
    ULARGE_INTEGER available;
    if (!GetDiskFreeSpaceExW(widen(probe).c_str(), &available, nullptr, nullptr)) {
        return -1;
    }
    return static_cast<long long>(available.QuadPart);
}

std::string drive_filesystem(const std::string& path)
{
    const std::string abs = absolute_path(path);
    if (abs.size() < 2 || abs[1] != ':') {
        return std::string();
    }
    const std::wstring root = widen(abs.substr(0, 2) + "\\");
    wchar_t name[64] = {0};
    if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, name, 64)) {
        return std::string();
    }
    return narrow(name);
}

// How big a folder is.
long long folder_size(const std::string& path, const std::string& skip_top_level)
{
    long long total = 0;
    std::deque<std::pair<std::string, bool>> pending{{path, true}};
    while (!pending.empty()) {
        const auto [folder, top] = pending.front();
        pending.pop_front();
        WIN32_FIND_DATAW data;
        HANDLE find = FindFirstFileW(widen(join_path(folder, "*")).c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) {
            continue;
        }
        do {
            const std::string name = narrow(data.cFileName);
            if (name == "." || name == "..") {
                continue;
            }
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (!(top && name == skip_top_level) && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    pending.push_back({join_path(folder, name), false});
                }
            } else {
                total += (static_cast<long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    return total;
}

// Every file below `root`, as paths relative to it with forward slashes.
void list_files(const std::string& root, std::vector<std::string>& out)
{
    std::deque<std::string> pending{""};
    while (!pending.empty()) {
        const std::string relative = pending.front();
        pending.pop_front();
        const std::string folder = relative.empty() ? root : join_path(root, relative);
        WIN32_FIND_DATAW data;
        HANDLE find = FindFirstFileW(widen(join_path(folder, "*")).c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) {
            continue;
        }
        do {
            const std::string name = narrow(data.cFileName);
            if (name == "." || name == "..") {
                continue;
            }
            const std::string child = relative.empty() ? name : relative + "/" + name;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (!(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    pending.push_back(child);
                }
            } else {
                out.push_back(child);
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
}

std::string exe_path()
{
    wchar_t buffer[4096];
    const DWORD length = GetModuleFileNameW(nullptr, buffer, 4096);
    return narrow(std::wstring(buffer, length));
}

std::string exe_dir()
{
    return parent_path(exe_path());
}

static std::string known_folder(const KNOWNFOLDERID& id)
{
    PWSTR path = nullptr;
    std::string out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) && path) {
        out = narrow(path);
    }
    if (path) {
        CoTaskMemFree(path);
    }
    return out;
}

std::string desktop_dir()
{
    return known_folder(FOLDERID_Desktop);
}

std::string start_menu_dir()
{
    return known_folder(FOLDERID_CommonPrograms);
}

std::string appdata_dir()
{
    return known_folder(FOLDERID_RoamingAppData);
}

std::string temp_dir()
{
    wchar_t buffer[MAX_PATH + 1];
    const DWORD length = GetTempPathW(MAX_PATH + 1, buffer);
    std::string out = narrow(std::wstring(buffer, length));
    while (!out.empty() && out.back() == '\\') {
        out.pop_back();
    }
    return out;
}

std::string program_files_x86()
{
    std::string path = known_folder(FOLDERID_ProgramFilesX86);
    if (path.empty()) {
        path = known_folder(FOLDERID_ProgramFiles);
    }
    return path.empty() ? "C:\\Program Files (x86)" : path;
}

std::string system_dir(bool wow64)
{
    wchar_t buffer[MAX_PATH];
    UINT length = wow64 ? GetSystemWow64DirectoryW(buffer, MAX_PATH) : GetSystemDirectoryW(buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return std::string();
    }
    return narrow(std::wstring(buffer, length));
}

static std::string to_hex(const unsigned char* bytes, size_t count)
{
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(count * 2);
    for (size_t i = 0; i < count; ++i) {
        out.push_back(digits[bytes[i] >> 4]);
        out.push_back(digits[bytes[i] & 15]);
    }
    return out;
}

namespace {
// Opened once and shared. Opening Windows' SHA-256 provider is the
// slow part of checking a small file, and a check reads thousands of them.
// The handle may be used from several threads at once and lives as long as
// the installer.
BCRYPT_ALG_HANDLE sha256_provider()
{
    static const BCRYPT_ALG_HANDLE provider = []() -> BCRYPT_ALG_HANDLE {
        BCRYPT_ALG_HANDLE handle = nullptr;
        return BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 ? handle : nullptr;
    }();
    return provider;
}
}  // namespace

Sha256Stream::Sha256Stream()
{
    const BCRYPT_ALG_HANDLE provider = sha256_provider();
    BCRYPT_HASH_HANDLE hash = nullptr;
    ok_ = provider && BCryptCreateHash(provider, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    hash_ = hash;
}

Sha256Stream::~Sha256Stream()
{
    if (hash_) {
        BCryptDestroyHash(static_cast<BCRYPT_HASH_HANDLE>(hash_));
    }
}

void Sha256Stream::update(const void* data, size_t size)
{
    // In pieces a ULONG can hold, however big the block handed over.
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    while (ok_ && size) {
        const ULONG piece = static_cast<ULONG>(std::min<size_t>(size, 1u << 30));
        ok_ = BCryptHashData(static_cast<BCRYPT_HASH_HANDLE>(hash_), const_cast<PUCHAR>(bytes), piece, 0) == 0;
        bytes += piece;
        size -= piece;
    }
}

std::string Sha256Stream::finish()
{
    unsigned char digest[32];
    if (!ok_ || BCryptFinishHash(static_cast<BCRYPT_HASH_HANDLE>(hash_), digest, 32, 0) != 0) {
        ok_ = false;
        return std::string();
    }
    ok_ = false;  // a finished hash takes no more data
    return to_hex(digest, 32);
}

// SHA-256 of a file (lower-case hex), with optional progress. Empty on error.
std::string sha256_file(const std::string& path, const std::function<void(long long, long long)>& progress,
                        const std::atomic<bool>* cancel)
{
    HANDLE file = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return std::string();
    }
    const std::string out = sha256_handle(file, progress, cancel);
    CloseHandle(file);
    return out;
}

// The same for a file that is already open (read from the start).
std::string sha256_handle(HANDLE file, const std::function<void(long long, long long)>& progress,
                          const std::atomic<bool>* cancel)
{
    LARGE_INTEGER size;
    size.QuadPart = 0;
    GetFileSizeEx(file, &size);
    LARGE_INTEGER start;
    start.QuadPart = 0;
    if (!SetFilePointerEx(file, start, nullptr, FILE_BEGIN)) {
        return std::string();
    }
    Sha256Stream hasher;
    // A buffer no bigger than the file (4 MB at most, 64 KB at least), and
    // not filled with zeros first. Before, every file, however small,
    // got a fresh 4 MB buffer that was cleared before use.
    const size_t piece =
        static_cast<size_t>(std::max<long long>(64 * 1024, std::min<long long>(size.QuadPart, 4 * 1024 * 1024)));
    std::unique_ptr<char[]> buffer(new char[piece]);
    long long done = 0;
    DWORD got = 0;
    bool read_ok = true;
    while (true) {
        if (!ReadFile(file, buffer.get(), static_cast<DWORD>(piece), &got, nullptr)) {
            // A drive error part way: say "could not be read", never hand
            // back the checksum of only the part that was read.
            read_ok = false;
            break;
        }
        if (got == 0) {
            break;
        }
        hasher.update(buffer.get(), got);
        done += got;
        if (progress) {
            progress(done, size.QuadPart);
        }
        if (cancel && cancel->load()) {
            return std::string();
        }
    }
    return read_ok ? hasher.finish() : std::string();
}

std::string sha256_bytes(const std::string& data)
{
    Sha256Stream hasher;
    hasher.update(data.data(), data.size());
    return hasher.finish();
}

namespace {
unsigned long long file_time(const FILETIME& time)
{
    return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}
}  // namespace

// A file's size and times, to notice that it changed. False when missing.
bool file_stamp(const std::string& path, FileStamp& out)
{
    out = FileStamp();
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(widen(path).c_str(), GetFileExInfoStandard, &data) ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }
    out.size = (static_cast<long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    out.written = file_time(data.ftLastWriteTime);
    out.created = file_time(data.ftCreationTime);
    return true;
}

// A file's size and times, to notice that it changed. False when missing.
bool file_stamp(HANDLE file, FileStamp& out)
{
    out = FileStamp();
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }
    out.size = (static_cast<long long>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    out.written = file_time(info.ftLastWriteTime);
    out.created = file_time(info.ftCreationTime);
    return true;
}

int reader_threads(const std::string& path)
{
    // Windows says whether the drive has to seek (a spinning disk) or not
    // (an SSD). Several readers at once only help on an SSD; on a spinning
    // disk they make it jump about.
    const int fallback = 2;
    wchar_t volume[MAX_PATH + 1] = {0};
    if (!GetVolumePathNameW(widen(path).c_str(), volume, MAX_PATH)) {
        return fallback;
    }
    const std::wstring root = volume;
    if (root.size() < 2 || root[1] != L':') {
        return fallback;  // a network share or a folder mounted as a drive: unknown
    }
    const std::wstring device = L"\\\\.\\" + root.substr(0, 2);
    HANDLE handle = CreateFileW(device.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return fallback;
    }
    // StorageDeviceSeekPenaltyProperty and its answer, spelt out here so any
    // Windows SDK builds it.
    STORAGE_PROPERTY_QUERY query = {};
    query.PropertyId = static_cast<STORAGE_PROPERTY_ID>(7);
    query.QueryType = PropertyStandardQuery;
    struct SeekPenalty {
        DWORD Version;
        DWORD Size;
        BOOLEAN IncursSeekPenalty;
    } answer = {};
    DWORD got = 0;
    const BOOL ok = DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), &answer,
                                    sizeof(answer), &got, nullptr);
    CloseHandle(handle);
    if (!ok || got < sizeof(answer) || answer.IncursSeekPenalty) {
        return fallback;
    }
    const unsigned cores = std::thread::hardware_concurrency();
    return static_cast<int>(std::max(2u, std::min(6u, cores)));
}

// One command-line argument in quotes, for CreateProcess. A quote inside is
// escaped, and a trailing backslash is doubled so it cannot escape the closing
// quote.
std::wstring quote_arg(const std::string& arg)
{
    std::wstring out = L"\"";
    for (const wchar_t c : widen(arg)) {
        if (c == L'"') {
            out += L"\\\"";
        } else {
            out.push_back(c);
        }
    }
    // A trailing backslash would escape the closing quote.
    size_t slashes = 0;
    for (size_t i = out.size(); i > 1 && out[i - 1] == L'\\'; --i) {
        ++slashes;
    }
    out.append(slashes, L'\\');
    return out + L"\"";
}

// The Windows error text for a code, in plain words.
std::string windows_error(DWORD code)
{
    wchar_t* text = nullptr;
    HMODULE winhttp = GetModuleHandleW(L"winhttp.dll");
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_FROM_SYSTEM;
    if (code >= 12000 && code < 12200 && winhttp) {
        flags |= FORMAT_MESSAGE_FROM_HMODULE;
    }
    FormatMessageW(flags, (flags & FORMAT_MESSAGE_FROM_HMODULE) ? winhttp : nullptr, code, 0,
                   reinterpret_cast<LPWSTR>(&text), 0, nullptr);
    std::string out = text ? trim(narrow(text)) : std::string();
    if (text) {
        LocalFree(text);
    }
    if (out.empty()) {
        out = "Windows error " + std::to_string(code);
    } else {
        out += " (" + std::to_string(code) + ")";
    }
    return out;
}

// Windows version (from RtlGetVersion, which is not lied to by compatibility
// shims).
void windows_version(DWORD& major, DWORD& minor, DWORD& build)
{
    major = minor = build = 0;
    typedef LONG(WINAPI * RtlGetVersionFn)(PRTL_OSVERSIONINFOW);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto fn = ntdll ? reinterpret_cast<RtlGetVersionFn>(
                          reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")))
                    : nullptr;
    if (fn) {
        RTL_OSVERSIONINFOW info = {};
        info.dwOSVersionInfoSize = sizeof(info);
        if (fn(&info) == 0) {
            major = info.dwMajorVersion;
            minor = info.dwMinorVersion;
            build = info.dwBuildNumber;
        }
    }
}

bool running_under_wine()
{
    // Wine's own ntdll.dll has a function that the real Windows one never has.
    // That is the reliable sign, and Proton is Wine underneath, so it has it
    // too.
    //
    // This used to look for the registry key HKEY_CURRENT_USER\Software\Wine,
    // and that refused a player on a real Windows 10 PC on 23 September 2026.
    // Programs that run on Windows create that key as well (winevdm, which runs
    // old 16-bit programs on 64-bit Windows, is one), and it stays behind after
    // they are removed. Refusing a real Windows PC is far worse than letting a
    // rare Wine user through, so the key is no longer looked at.
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll != nullptr && GetProcAddress(ntdll, "wine_get_version") != nullptr;
}

void Log::line(const std::string& text)
{
    std::lock_guard<std::mutex> lock(mutex_);
    all_.push_back(text);
    if (all_.size() > 2000) {
        const size_t drop = all_.size() - 1500;
        all_.erase(all_.begin(), all_.begin() + static_cast<long>(drop));
        shown_ = shown_ > drop ? shown_ - drop : 0;
    }
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
std::vector<std::string> Log::take_new()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out(all_.begin() + static_cast<long>(shown_), all_.end());
    shown_ = all_.size();
    return out;
}

std::vector<std::string> Log::tail(size_t count) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t start = all_.size() > count ? all_.size() - count : 0;
    return std::vector<std::string>(all_.begin() + static_cast<long>(start), all_.end());
}

double now_seconds()
{
    using namespace std::chrono;
    return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
}

void SpeedEstimator::update(long long done)
{
    const double now = now_seconds();
    samples_.push_back({now, done});
    while (samples_.size() > 2 && samples_.front().first < now - 8.0) {
        samples_.erase(samples_.begin());
    }
}

double SpeedEstimator::speed() const
{
    if (samples_.size() < 2) {
        return 0.0;
    }
    const double dt = samples_.back().first - samples_.front().first;
    if (dt <= 0.2) {
        return 0.0;
    }
    return static_cast<double>(samples_.back().second - samples_.front().second) / dt;
}

double SpeedEstimator::eta(long long done, long long total) const
{
    const double s = speed();
    if (s <= 0 || total <= 0) {
        return -1;
    }
    return static_cast<double>(std::max(0LL, total - done)) / s;
}

}  // namespace csi
