// Small helpers shared by the whole installer: text conversion, paths,
// files, disk space, SHA-256 and the running log.
#pragma once

#include <windows.h>

#include "file_check_cache.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace csi {

// UTF-8 <-> UTF-16. Everything inside the installer is UTF-8 std::string;
// Windows calls take UTF-16.
std::wstring widen(const std::string& text);
std::string narrow(const std::wstring& text);

std::string trim(const std::string& text);
std::string lower(std::string text);
bool ends_with(const std::string& text, const std::string& suffix);
bool starts_with(const std::string& text, const std::string& prefix);
std::vector<std::string> split(const std::string& text, char separator);

// "13.4 GB", "2m 14s".
std::string human_size(double bytes);
std::string human_duration(double seconds);
std::string with_commas(long long value);

// Paths (UTF-8, backslashes).
std::string join_path(const std::string& a, const std::string& b);
std::string parent_path(const std::string& path);
std::string file_name(const std::string& path);
std::string absolute_path(const std::string& path);
bool is_drive_root(const std::string& path);

bool file_exists(const std::string& path);
bool dir_exists(const std::string& path);
long long file_size(const std::string& path);  // -1 when missing
bool make_dirs(const std::string& path);
bool remove_file(const std::string& path);
bool remove_tree(const std::string& path);
bool replace_file(const std::string& from, const std::string& to);
bool read_file(const std::string& path, std::string& out);
bool write_file(const std::string& path, const std::string& data);
bool write_file_atomic(const std::string& path, const std::string& data);
void set_hidden(const std::string& path);
bool is_writable_dir(const std::string& path);
long long free_bytes(const std::string& path);  // -1 when unknown
std::string drive_filesystem(const std::string& path);
long long folder_size(const std::string& path, const std::string& skip_top_level);

// Every file below `root`, as paths relative to it with forward slashes.
void list_files(const std::string& root, std::vector<std::string>& out);

// Known folders.
std::string exe_path();
std::string exe_dir();
std::string desktop_dir();
std::string start_menu_dir();  // All users' Start menu \ Programs
std::string appdata_dir();
std::string temp_dir();
std::string program_files_x86();
std::string system_dir(bool wow64);  // SysWOW64 (true) or System32

// SHA-256 of a file (lower-case hex), with optional progress. Empty on error.
std::string sha256_file(const std::string& path,
                        const std::function<void(long long, long long)>& progress = nullptr,
                        const std::atomic<bool>* cancel = nullptr);
// The same for a file that is already open (read from the start).
std::string sha256_handle(HANDLE file, const std::function<void(long long, long long)>& progress = nullptr,
                          const std::atomic<bool>* cancel = nullptr);
std::string sha256_bytes(const std::string& data);

// SHA-256 worked out a piece at a time, as data goes past (Windows' own
// code). finish() gives lower-case hex, or "" if anything failed.
class Sha256Stream {
public:
    Sha256Stream();
    ~Sha256Stream();
    Sha256Stream(const Sha256Stream&) = delete;
    Sha256Stream& operator=(const Sha256Stream&) = delete;
    void update(const void* data, size_t size);
    std::string finish();

private:
    void* hash_ = nullptr;
    bool ok_ = false;
};

// A file's size and times, to notice that it changed. False when missing.
bool file_stamp(const std::string& path, FileStamp& out);
bool file_stamp(HANDLE file, FileStamp& out);

// How many files to read at the same time on the drive that holds `path`:
// several on an SSD, two on a spinning disk (or when it cannot be told).
int reader_threads(const std::string& path);

// One command-line argument in quotes, for CreateProcess. A quote inside is
// escaped, and a trailing backslash is doubled so it cannot escape the
// closing quote.
std::wstring quote_arg(const std::string& arg);

// The Windows error text for a code, in plain words.
std::string windows_error(DWORD code);

// Windows version (from RtlGetVersion, which is not lied to by compatibility shims).
void windows_version(DWORD& major, DWORD& minor, DWORD& build);
bool running_under_wine();

// The log shown in the window and written into debug files.
class Log {
public:
    void line(const std::string& text);
    std::vector<std::string> take_new();       // lines not yet shown in the window
    std::vector<std::string> tail(size_t count) const;

private:
    mutable std::mutex mutex_;
    std::vector<std::string> all_;
    size_t shown_ = 0;
};

// Monotonic seconds.
double now_seconds();

// Recent-throughput speed estimate (bytes/second over a sliding window).
class SpeedEstimator {
public:
    void update(long long done);
    double speed() const;  // 0 when unknown
    double eta(long long done, long long total) const;  // -1 when unknown

private:
    std::vector<std::pair<double, long long>> samples_;
};

}  // namespace csi
