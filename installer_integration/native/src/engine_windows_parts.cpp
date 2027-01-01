// ---------------------------------------------------------------------------
// The Windows parts the game needs (Visual C++, WebView2, DirectX) and installing them.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

namespace {

// Any 2015-2022 runtime sets Installed=1, so that alone is not enough. The
// launcher is built with Visual Studio 2022 17.10 or newer, and those builds
// crash inside msvcp140.dll (access violation at start-up, no log) on a
// runtime older than 14.40. So an older one counts as "not installed" and the
// current redistributable is put on top of it.
constexpr DWORD kVcRedistMinMajor = 14;
constexpr DWORD kVcRedistMinMinor = 40;

// True when the Visual C++ files the game needs are installed.
bool vc_redist_installed(const wchar_t* arch)
{
    const std::wstring path = std::wstring(L"SOFTWARE\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\") + arch;
    for (const REGSAM view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY}) {
        DWORD installed = 0;
        if (!registry_dword(HKEY_LOCAL_MACHINE, path, view, L"Installed", installed) || installed != 1) {
            continue;
        }
        DWORD major = 0;
        DWORD minor = 0;
        if (!registry_dword(HKEY_LOCAL_MACHINE, path, view, L"Major", major) ||
            !registry_dword(HKEY_LOCAL_MACHINE, path, view, L"Minor", minor)) {
            continue;  // no version recorded: treat it as too old and reinstall
        }
        if (major > kVcRedistMinMajor || (major == kVcRedistMinMajor && minor >= kVcRedistMinMinor)) {
            return true;
        }
    }
    return false;
}

// True when WebView2, which draws the launcher's pages, is installed.
bool webview2_installed()
{
    const std::wstring guid = L"{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    const std::wstring plain = L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\" + guid;
    const std::wstring wow = L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\" + guid;
    struct Probe {
        HKEY hive;
        std::wstring path;
        REGSAM view;
    };
    const Probe probes[] = {
        {HKEY_LOCAL_MACHINE, wow, KEY_WOW64_64KEY},
        {HKEY_LOCAL_MACHINE, plain, KEY_WOW64_32KEY},
        {HKEY_CURRENT_USER, plain, 0},
    };
    for (const Probe& probe : probes) {
        std::wstring pv;
        if (registry_string(probe.hive, probe.path, probe.view, L"pv", pv)) {
            const std::string value = trim(narrow(pv));
            if (!value.empty() && value != "0.0.0.0") {
                return true;
            }
        }
    }
    return false;
}

bool directx_installed()
{
    // The game is 32-bit, so on 64-bit Windows it loads these from SysWOW64.
    std::string folder = system_dir(true);
    if (folder.empty() || !dir_exists(folder)) {
        folder = system_dir(false);
    }
    for (const char* name : {"d3dx9_43.dll", "D3DCompiler_43.dll", "XAudio2_7.dll", "xinput1_3.dll"}) {
        if (!file_exists(join_path(folder, name))) {
            return false;
        }
    }
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Windows parts
// ---------------------------------------------------------------------------
std::vector<Prerequisite> prerequisites()
{
    std::vector<Prerequisite> list;
    list.push_back({"Microsoft Visual C++ Redistributable (x86)", "https://aka.ms/vs/17/release/vc_redist.x86.exe",
                    L"/install /quiet /norestart", false, [] { return vc_redist_installed(L"x86"); }});
    list.push_back({"Microsoft Visual C++ Redistributable (x64)", "https://aka.ms/vs/17/release/vc_redist.x64.exe",
                    L"/install /quiet /norestart", false, [] { return vc_redist_installed(L"x64"); }});
    list.push_back({"Microsoft Edge WebView2 Runtime", "https://go.microsoft.com/fwlink/p/?LinkId=2124703",
                    L"/silent /install", true, [] { return webview2_installed(); }});
    list.push_back({"DirectX End-User Runtime",
                    "https://download.microsoft.com/download/1/7/1/1718CCC4-6315-4D8E-9543-8E28A4E18C4C/dxwebsetup.exe",
                    L"/Q", true, [] { return directx_installed(); }});
    return list;
}

bool prerequisite_exit_ok(unsigned long code)
{
    // 0 done, 3010 done (restart wanted), 1638 a newer version is already there.
    return code == 0 || code == 1638 || code == 3010;
}

// Runs one setup program, hidden, and waits. Returns its exit code (or -1).
long run_setup(const std::string& exe, const std::wstring& args)
{
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info = {};
    std::wstring line = quote_arg(exe) + L" " + args;
    if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        widen(parent_path(exe)).c_str(), &startup, &info)) {
        return -1;
    }
    CloseHandle(info.hThread);
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return static_cast<long>(code);
}

}  // namespace csi
