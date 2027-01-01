// ---------------------------------------------------------------------------
// Finding and closing the game and launcher while files are replaced.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

// Lists the programs that keep files in the folder busy.
std::vector<RunningProgram> programs_in_use(const std::string& install_dir)
{
    std::vector<RunningProgram> found;
    if (install_dir.empty() || !dir_exists(install_dir)) {
        return found;
    }
    const std::string prefix = lower(absolute_path(install_dir)) + "\\";
    const DWORD self = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return found;
    }
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == self || entry.th32ProcessID == 0) {
            continue;
        }
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) {
            continue;
        }
        wchar_t path[MAX_PATH * 4] = {0};
        DWORD length = MAX_PATH * 4;
        if (QueryFullProcessImageNameW(process, 0, path, &length)) {
            const std::string full = narrow(std::wstring(path, length));
            if (starts_with(lower(full), prefix)) {
                found.push_back({entry.th32ProcessID, file_name(full)});
            }
        }
        CloseHandle(process);
    }
    CloseHandle(snapshot);
    return found;
}

bool close_programs(const std::string& install_dir, const std::vector<RunningProgram>& programs)
{
    // Each program is checked again right before it is touched: if it has
    // closed meanwhile, its number may already belong to something else.
    const std::string prefix = lower(absolute_path(install_dir)) + "\\";
    auto still_ours = [&](HANDLE process) {
        wchar_t path[MAX_PATH * 4] = {0};
        DWORD length = MAX_PATH * 4;
        return QueryFullProcessImageNameW(process, 0, path, &length) &&
               starts_with(lower(narrow(std::wstring(path, length))), prefix);
    };
    std::vector<RunningProgram> checked;
    for (const RunningProgram& program : programs) {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, program.pid);
        if (process) {
            if (still_ours(process)) {
                checked.push_back(program);
            }
            CloseHandle(process);
        }
    }
    // Asked nicely first (their windows are told to close), then, after a
    // few seconds, ended.
    for (const RunningProgram& program : checked) {
        struct Search {
            DWORD pid;
        } search{program.pid};
        EnumWindows(
            [](HWND hwnd, LPARAM param) -> BOOL {
                DWORD pid = 0;
                GetWindowThreadProcessId(hwnd, &pid);
                if (pid == reinterpret_cast<Search*>(param)->pid) {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&search));
    }
    bool all_closed = true;
    for (const RunningProgram& program : checked) {
        HANDLE process =
            OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, program.pid);
        if (!process) {
            continue;  // already gone
        }
        if (!still_ours(process)) {
            CloseHandle(process);
            continue;  // closed, and the number reused by something else
        }
        if (WaitForSingleObject(process, 4000) != WAIT_OBJECT_0) {
            TerminateProcess(process, 1);
            if (WaitForSingleObject(process, 3000) != WAIT_OBJECT_0) {
                all_closed = false;
            }
        }
        CloseHandle(process);
    }
    return all_closed;
}

}  // namespace csi
