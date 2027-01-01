// ---------------------------------------------------------------------------
// Unpacking the game with 7-Zip, with progress and checks.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

namespace {

// The .7z download is password protected. This only keeps casual browsers
// out of a leaked link; anyone with the installer can find it.
const char* const kArchivePassword = "PUT_YOUR_ARCHIVE_PASSWORD_HERE";

void* g_helper_job = nullptr;

// 7-Zip is carried inside the installer. It is written out fresh every time
// (a file already there is never trusted, whatever its size) and a handle is
// kept open that lets others read it but not change, replace or delete it,
// until unpacking is over. The installer runs as administrator, so nothing
// else may swap the program it starts.
struct ToolLock {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ToolLock() = default;
    ToolLock(const ToolLock&) = delete;
    ToolLock& operator=(const ToolLock&) = delete;
    ~ToolLock()
    {
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
};

// Writes a tool that is packed inside the installer to disk, and checks it is
// exactly that tool.
bool write_resource_locked(int id, const std::string& path, ToolLock& lock)
{
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!found) {
        return false;
    }
    HGLOBAL loaded = LoadResource(module, found);
    const DWORD size = SizeofResource(module, found);
    const void* data = loaded ? LockResource(loaded) : nullptr;
    if (!data || size == 0) {
        return false;
    }
    const std::wstring wide = widen(path);
    SetFileAttributesW(wide.c_str(), FILE_ATTRIBUTE_NORMAL);
    HANDLE file = CreateFileW(wide.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool ok = WriteFile(file, data, size, &written, nullptr) && written == size;
    CloseHandle(file);
    if (!ok) {
        return false;
    }
    lock.handle = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock.handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    // Check what is there now is exactly what was written.
    std::string check(size, '\0');
    DWORD got = 0;
    return ReadFile(lock.handle, &check[0], size, &got, nullptr) && got == size &&
           std::memcmp(check.data(), data, size) == 0;
}

std::string find_7zip(const std::string& tools_dir, ToolLock& lock)
{
    // The 64-bit standalone 7-Zip (7za.exe, one file).
    make_dirs(tools_dir);
    const std::string exe = join_path(tools_dir, "7za.exe");
    if (write_resource_locked(IDR_7Z_EXE, exe, lock)) {
        return exe;
    }
    if (lock.handle != INVALID_HANDLE_VALUE) {
        CloseHandle(lock.handle);
        lock.handle = INVALID_HANDLE_VALUE;
    }
    // Test and source builds only: an installer with 7-Zip inside it never gets here.
    const std::string candidates[] = {
        join_path(join_path(exe_dir(), "tools"), "7za.exe"),
        join_path(join_path(exe_dir(), "tools"), "7z.exe"),
        join_path(env("ProgramFiles"), "7-Zip\\7z.exe"),
    };
    for (const std::string& candidate : candidates) {
        if (file_exists(candidate)) {
            return candidate;
        }
    }
    throw InstallError(InstallError::Extract,
                       "The unpacking tool (7-Zip) could not be prepared. Download the installer again, and allow it "
                       "in your antivirus.");
}

// Runs a console program hidden, handing its output over as it arrives.
// Returns the exit code; stops the program when the installer is closing.
DWORD run_captured(Context& ctx, const std::wstring& command, const std::function<void(const char*, size_t)>& output)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 1 << 16)) {
        throw InstallError(InstallError::Other, "a helper program could not be started: " + windows_error(GetLastError()));
    }
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write_end;
    startup.hStdError = write_end;
    startup.hStdInput = nullptr;
    PROCESS_INFORMATION info = {};
    std::wstring line = command;
    const BOOL started = CreateProcessW(nullptr, &line[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                        nullptr, nullptr, &startup, &info);
    const DWORD start_error = GetLastError();
    CloseHandle(write_end);
    if (!started) {
        CloseHandle(read_end);
        throw InstallError(InstallError::Other, "a helper program could not be started: " + windows_error(start_error));
    }
    if (g_helper_job) {
        AssignProcessToJobObject(static_cast<HANDLE>(g_helper_job), info.hProcess);
    }
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    char buffer[8192];
    bool stopped = false;
    while (true) {
        if (ctx.cancelled() && !stopped) {
            TerminateProcess(info.hProcess, 1);
            stopped = true;
        }
        DWORD available = 0;
        if (!PeekNamedPipe(read_end, nullptr, 0, nullptr, &available, nullptr)) {
            break;  // the program has finished and its end of the pipe is closed
        }
        if (available == 0) {
            if (WaitForSingleObject(info.hProcess, 50) == WAIT_OBJECT_0) {
                // Finished: collect anything still in the pipe.
                DWORD got = 0;
                while (PeekNamedPipe(read_end, nullptr, 0, nullptr, &available, nullptr) && available &&
                       ReadFile(read_end, buffer, sizeof(buffer), &got, nullptr) && got) {
                    output(buffer, got);
                }
                break;
            }
            continue;
        }
        DWORD got = 0;
        if (!ReadFile(read_end, buffer, sizeof(buffer), &got, nullptr) || got == 0) {
            break;
        }
        output(buffer, got);
    }
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    CloseHandle(read_end);
    ctx.check_cancel();
    return code;
}

// Works out the SHA-256 of each file 7-Zip unpacks as soon as 7-Zip has
// finished with it, while it carries on with the rest. The file was
// only just written, so Windows usually still has it in memory, and the check
// against the newest release that follows the unpack does not have to read
// the whole game (tens of GB) back from the drive.
//
// Only files that were not there before the unpack are looked at, so 7-Zip
// never has to overwrite a file while this reads it. A file counts as
// finished once it can be opened with nobody else writing to it: 7-Zip holds
// each file open for writing from creating it until its data, times and
// attributes are all set, and does not open it again afterwards.
class UnpackChecker {
public:
    struct Item {
        std::string path;      // where 7-Zip writes it
        std::string relative;  // where it ends up in the install folder
        long long size = 0;
    };

    UnpackChecker(std::vector<Item> items, FileCheckCache& known, const std::atomic<bool>* cancel)
        : items_(std::move(items)), known_(known), cancel_(cancel)
    {
        if (!items_.empty()) {
            thread_ = std::thread([this]() { run(); });
        }
    }
    ~UnpackChecker() { stop(); }

    void stop()
    {
        stop_ = true;
        if (thread_.joinable()) {
            thread_.join();
        }
    }
    int checked() const { return checked_.load(); }

private:
    bool stopping() const { return stop_.load() || (cancel_ && cancel_->load()); }

    // 1: checked. 0: not finished yet. -1: left to the check afterwards.
    int try_one(const Item& item)
    {
        const std::wstring wide = widen(item.path);
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (!GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data)) {
            return 0;  // not there yet
        }
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            return -1;
        }
        if (((static_cast<long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow) != item.size) {
            return 0;
        }
        // Nobody may write to it while it is read. While 7-Zip still has it
        // open, this is refused: it is not finished.
        HANDLE file = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return GetLastError() == ERROR_SHARING_VIOLATION ? 0 : -1;
        }
        FileStamp before, after;
        std::string sha256;
        if (file_stamp(file, before) && before.size == item.size) {
            sha256 = sha256_handle(file, nullptr, cancel_);
        }
        const bool unchanged = !sha256.empty() && file_stamp(file, after) && after == before;
        CloseHandle(file);
        if (!unchanged) {
            return -1;
        }
        known_.record(item.relative, before, sha256, unix_now());
        ++checked_;
        return 1;
    }

    void run()
    {
        // Anything unexpected only means those files are read afterwards instead.
        try {
            std::vector<char> finished(items_.size(), 0);
            size_t first = 0;  // everything before this is finished with
            while (first < items_.size() && !stopping()) {
                // 7-Zip goes through the files in the order of the listing;
                // a few ahead are looked at too, in case it does not quite.
                bool any = false;
                size_t looked = 0;
                for (size_t i = first; i < items_.size() && looked < 64 && !stopping(); ++i) {
                    if (finished[i]) {
                        continue;
                    }
                    ++looked;
                    if (try_one(items_[i]) != 0) {
                        finished[i] = 1;
                        any = true;
                    }
                }
                while (first < items_.size() && finished[first]) {
                    ++first;
                }
                if (!any) {
                    Sleep(25);
                }
            }
        } catch (...) {
        }
    }

    std::vector<Item> items_;
    FileCheckCache& known_;
    const std::atomic<bool>* cancel_;
    std::atomic<bool> stop_{false};
    std::atomic<int> checked_{0};
    std::thread thread_;
};

// Moves an unpacked folder over the game folder.
void merge_tree(const std::string& from, const std::string& to)
{
    std::vector<std::pair<std::string, bool>> children;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(widen(join_path(from, "*")).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        const std::wstring name = data.cFileName;
        if (name != L"." && name != L"..") {
            children.emplace_back(narrow(name), (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    for (const auto& child : children) {
        const std::string source = join_path(from, child.first);
        const std::string target = join_path(to, child.first);
        if (child.second && dir_exists(target)) {
            merge_tree(source, target);
            RemoveDirectoryW(widen(source).c_str());
            continue;
        }
        if (dir_exists(target)) {
            remove_tree(target);
        } else if (file_exists(target)) {
            remove_file(target);
        }
        if (!MoveFileExW(widen(source).c_str(), widen(target).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            throw InstallError(InstallError::Permission, "a game file could not be moved into place (" + child.first +
                                                             "): " + windows_error(GetLastError()));
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Unpacking
// ---------------------------------------------------------------------------
// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void set_helper_job(void* job)
{
    g_helper_job = job;
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
Unpacked extract_archive(Context& ctx, const std::string& archive, const std::string& dest, long long already_installed,
                         const ProgressFn& progress, const std::function<void(const std::string&)>& stage,
                         FileCheckCache* known)
{
    make_dirs(dest);
    ToolLock tool_lock;
    const std::string sevenzip = find_7zip(join_path(parent_path(archive), "tools"), tool_lock);
    const std::wstring password = widen(std::string("-p") + kArchivePassword);

    // One listing: the wrapper folder to flatten and the unpacked size.
    stage("reading");
    std::string listing;
    const DWORD list_code = run_captured(
        ctx, quote_arg(sevenzip) + L" l -slt -sccUTF-8 " + password + L" " + quote_arg(archive),
        [&](const char* data, size_t size) { listing.append(data, size); });
    if (list_code != 0) {
        InstallError error(InstallError::Extract,
                           "7-Zip could not read the downloaded file (exit code " + std::to_string(list_code) + ").");
        error.sevenzip_code = static_cast<int>(list_code);
        error.sevenzip_output = listing.size() > 4000 ? listing.substr(listing.size() - 4000) : listing;
        throw error;
    }
    std::string archive_norm = archive;
    std::replace(archive_norm.begin(), archive_norm.end(), '\\', '/');
    std::vector<std::string> paths;
    long long total = 0;
    // Each entry's name, size and whether it is a folder, for checking the
    // files as they are unpacked.
    struct Listed {
        std::string name;
        long long size = -1;
        bool folder = false;
    };
    std::vector<Listed> listed;
    // Entries come after a "----------" line (the archive's own details are
    // above it). Without one, everything but the archive itself counts.
    bool in_entries = listing.find("\n----------") == std::string::npos;
    for (std::string line : split(listing, '\n')) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (starts_with(line, "----------")) {
            in_entries = true;  // entries follow; the archive's own block comes before
            continue;
        }
        if (!in_entries) {
            continue;
        }
        if (starts_with(line, "Path = ")) {
            std::string name = line.substr(7);
            std::replace(name.begin(), name.end(), '\\', '/');
            while (!name.empty() && name.front() == '/') name.erase(name.begin());
            while (!name.empty() && name.back() == '/') name.pop_back();
            if (!name.empty() && name != archive_norm) {
                paths.push_back(name);
            }
            Listed entry;
            entry.name = name != archive_norm ? name : std::string();
            listed.push_back(entry);
        } else if (starts_with(line, "Size = ")) {
            total += std::strtoll(line.c_str() + 7, nullptr, 10);
            if (!listed.empty() && line.size() > 7) {
                listed.back().size = std::strtoll(line.c_str() + 7, nullptr, 10);
            }
        } else if (starts_with(line, "Folder = +")) {
            if (!listed.empty()) {
                listed.back().folder = true;
            }
        } else if (starts_with(line, "Attributes = ")) {
            // Windows attributes come first ("D" is a folder); anything after a space is not them.
            std::string attributes = line.substr(13);
            const size_t space = attributes.find(' ');
            if (space != std::string::npos) {
                attributes.resize(space);
            }
            if (!listed.empty() && attributes.find('D') != std::string::npos) {
                listed.back().folder = true;
            }
        }
    }
    std::set<std::string> top_level, folders;
    for (const std::string& name : paths) {
        const size_t slash = name.find('/');
        top_level.insert(name.substr(0, slash));
        if (slash != std::string::npos) {
            folders.insert(name.substr(0, slash));
        }
    }
    bool root_files = false;
    for (const std::string& name : paths) {
        if (name.find('/') == std::string::npos && !folders.count(name)) {
            root_files = true;
        }
    }
    std::string wrapper;
    if (!root_files && top_level.size() == 1 && folders.count(*top_level.begin())) {
        wrapper = *top_level.begin();
    }

    // Room for it, counting game files it will overwrite as space.
    if (total > 0) {
        const long long free = free_bytes(dest);
        const long long required = std::max(0LL, total + total / 20 - already_installed);
        if (free >= 0 && free < required) {
            throw InstallError(InstallError::Disk, "Not enough free disk space to install. Needed: about " +
                                                       human_size(static_cast<double>(required)) +
                                                       " more. Available: " + human_size(static_cast<double>(free)) + ".");
        }
    }

    // The files this unpack creates, to check as they are finished (see
    // UnpackChecker). Names listed twice are left out: 7-Zip writes those
    // twice, and a file must never be held open while it might still write it.
    // Only with four or more processor cores: on fewer, checking while
    // unpacking would slow the unpacking itself down.
    std::unique_ptr<UnpackChecker> checker;
    if (known && std::thread::hardware_concurrency() >= 4) {
        std::map<std::string, int> seen;
        for (const Listed& entry : listed) {
            if (!entry.name.empty()) {
                ++seen[lower(entry.name)];
            }
        }
        std::vector<UnpackChecker::Item> items;
        for (const Listed& entry : listed) {
            if (entry.name.empty() || entry.folder || entry.size < 0 || seen[lower(entry.name)] != 1) {
                continue;
            }
            std::string relative = entry.name;
            if (!wrapper.empty()) {
                if (!starts_with(relative, wrapper + "/")) {
                    continue;
                }
                relative = relative.substr(wrapper.size() + 1);
            }
            if (is_player_owned(relative)) {
                continue;  // never unpacked (see below)
            }
            const std::string path = safe_join(dest, entry.name);
            if (path.empty() || relative.empty() || GetFileAttributesW(widen(path).c_str()) != INVALID_FILE_ATTRIBUTES) {
                continue;  // there already (7-Zip will overwrite it): checked afterwards instead
            }
            UnpackChecker::Item item;
            item.path = path;
            item.relative = relative;
            item.size = entry.size;
            items.push_back(item);
        }
        checker.reset(new UnpackChecker(std::move(items), *known, ctx.cancel));
    }

    // 31 Oct 2026: the player's own files are never unpacked. The
    // full download was packed from a developer's own game folder, so it can
    // hold that PC's launcher settings, video settings, autoexec and so on.
    // Unpacked with "overwrite all", "Reinstall from scratch" (or installing
    // into a folder that already had the game) wrote those over the player's
    // own copies, and a new player started with the developer's settings.
    // Now 7-Zip is told to leave every player-owned place out: an existing
    // copy stays exactly as it was, and a new player gets none, so the
    // launcher and the game make fresh ones.
    std::wstring keep_out;
    {
        const std::string prefix = wrapper.empty() ? std::string() : wrapper + "/";
        auto exclude = [&](const std::string& place) {
            std::string windows = prefix + place;
            std::replace(windows.begin(), windows.end(), '/', '\\');
            keep_out += L" " + quote_arg("-x!" + windows);
        };
        for (const std::string& owned : player_owned_paths()) {
            exclude(owned);
            exclude(owned + "/*");  // a folder: everything inside it as well
        }
        exclude("csgo/backup_round*.txt");
        keep_out += L" " + quote_arg("-xr!*.dmp") + L" " + quote_arg("-xr!*.mdmp");
    }

    stage("extracting");
    std::string tail;
    std::string carry;
    int last_percent = -1;
    const DWORD code = run_captured(
        ctx,
        quote_arg(sevenzip) + L" x " + quote_arg(archive) + L" -y -aoa -bso1 -bse1 -bsp1 -mmt=on -sccUTF-8 " + password + keep_out +
            L" " + quote_arg("-o" + dest),
        [&](const char* data, size_t size) {
            tail.append(data, size);
            if (tail.size() > 40000) {
                tail.erase(0, tail.size() - 20000);
            }
            // 7-Zip redraws "  42% 1234 - name" with backspaces and carriage returns.
            const std::string text = carry + std::string(data, size);
            int percent = -1;
            for (size_t i = 0; i < text.size(); ++i) {
                if (text[i] != '%') {
                    continue;
                }
                size_t start = i;
                while (start > 0 && i - start < 3 && isdigit(static_cast<unsigned char>(text[start - 1]))) {
                    --start;
                }
                if (start < i) {
                    percent = std::min(100, std::atoi(text.substr(start, i - start).c_str()));
                }
            }
            carry = text.size() > 8 ? text.substr(text.size() - 8) : text;
            if (percent >= 0 && percent != last_percent) {
                last_percent = percent;
                if (progress) {
                    progress(total > 0 ? total * percent / 100 : percent, total > 0 ? total : 100);
                }
            }
        });
    if (checker) {
        checker->stop();
        if (code == 0) {
            ctx.log("Checked " + with_commas(checker->checked()) + " of the new files while unpacking.");
        }
        checker.reset();
    }
    if (code != 0) {
        // Keep 7-Zip's real reason: split the redrawn progress apart, drop
        // bare percentages, and keep each error line once.
        std::vector<std::string> lines;
        std::string current;
        for (const char c : tail) {
            if (c == '\r' || c == '\n' || c == '\b') {
                const std::string line = trim(current);
                if (!line.empty()) {
                    lines.push_back(line);
                }
                current.clear();
            } else {
                current.push_back(c);
            }
        }
        if (!trim(current).empty()) {
            lines.push_back(trim(current));
        }
        std::vector<std::string> meaningful, errors;
        std::set<std::string> seen;
        for (const std::string& line : lines) {
            size_t digits = 0;
            while (digits < line.size() && isdigit(static_cast<unsigned char>(line[digits]))) {
                ++digits;
            }
            if (digits > 0 && digits <= 3 && digits < line.size() && line[digits] == '%') {
                continue;
            }
            meaningful.push_back(line);
            const std::string low = lower(line);
            if (contains_any(low, {"error", "denied", "cannot", "can not", "crc", "wrong password", "unsupported",
                                   "not enough", "no space", "unavailable", "sharing violation", "used by another",
                                   "not implemented"}) &&
                seen.insert(low).second) {
                errors.push_back(line);
            }
        }
        const std::vector<std::string>& shown = errors.empty() ? meaningful : errors;
        std::string detail;
        const size_t first = errors.empty() && shown.size() > 8 ? shown.size() - 8 : 0;
        for (size_t i = first; i < shown.size() && i < first + 20; ++i) {
            detail += "\n" + shown[i];
        }
        InstallError error(InstallError::Extract, "7-Zip could not unpack the game (exit code " + std::to_string(code) +
                                                      ")." + (detail.empty() ? "" : "\n" + detail));
        error.sevenzip_code = static_cast<int>(code);
        std::string output;
        const size_t from = shown.size() > 200 ? shown.size() - 200 : 0;
        for (size_t i = from; i < shown.size(); ++i) {
            output += shown[i] + "\n";
        }
        error.sevenzip_output = output;
        throw error;
    }
    if (!wrapper.empty()) {
        const std::string wrapper_path = join_path(dest, wrapper);
        if (dir_exists(wrapper_path)) {
            merge_tree(wrapper_path, dest);
            remove_tree(wrapper_path);
        }
    }
    if (progress) {
        progress(total > 0 ? total : 100, total > 0 ? total : 100);
    }
    Unpacked result;
    result.bytes = total;
    // 7 Oct 2026: what the download held, for remove_base_leftovers().
    for (const Listed& entry : listed) {
        if (entry.name.empty() || entry.folder) {
            continue;
        }
        if (wrapper.empty()) {
            result.files.push_back(entry.name);
        } else if (starts_with(entry.name, wrapper + "/") && entry.name.size() > wrapper.size() + 1) {
            result.files.push_back(entry.name.substr(wrapper.size() + 1));
        }
    }
    return result;
}

}  // namespace csi
