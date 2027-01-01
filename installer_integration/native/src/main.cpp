// CS:GO Project Installer: start-up checks, then the window.
#include <winsock2.h>
#include <windows.h>

#include "app.hpp"
#include "steam_settings_copy.hpp"
#include "engine.hpp"
#include "i18n.hpp"
#include "net.hpp"
#include "ui.hpp"
#include "util.hpp"

#include <objbase.h>
#include <shellapi.h>
#include <winver.h>

#include <algorithm>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

using namespace csi;

namespace {

bool test_mode()
{
    wchar_t buffer[8];
    return GetEnvironmentVariableW(L"CS_INSTALLER_TEST", buffer, 8) > 0 && buffer[0] == L'1';
}

// Whether `path` is a CS:GO Project Installer (by its version details), so
// a newer copy only ever writes itself over an older copy of itself.
bool is_our_installer(const std::wstring& path)
{
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (size == 0) {
        return false;
    }
    std::vector<unsigned char> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) {
        return false;
    }
    struct Translation {
        WORD language;
        WORD codepage;
    };
    Translation* translations = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &length) ||
        length < sizeof(Translation)) {
        return false;
    }
    wchar_t key[80];
    swprintf(key, 80, L"\\StringFileInfo\\%04x%04x\\InternalName", translations[0].language,
             translations[0].codepage);
    wchar_t* name = nullptr;
    if (!VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&name), &length) || !name) {
        return false;
    }
    return std::wstring(name) == L"CsgoProjectInstaller";
}

void refuse(const std::string& text)
{
    MessageBoxW(nullptr, widen(text).c_str(), widen(tr("title.installer")).c_str(),
                MB_OK | MB_ICONERROR | (language_right_to_left() ? MB_RTLREADING | MB_RIGHT : 0));
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    // Runs as administrator, often from Downloads: Windows' own folder is
    // the only place its DLLs are loaded from, never the installer's folder.
    // Looked up rather than linked, because Windows 7 without its 2011
    // security update does not have it, and a missing function would stop
    // the installer before it could even say which Windows it needs.
    using SetDllDirectoriesFn = BOOL(WINAPI*)(DWORD);
    const auto set_dll_directories = reinterpret_cast<SetDllDirectoriesFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetDefaultDllDirectories")));
    if (set_dll_directories) {
        set_dll_directories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    }

    // The player's language (or the one they chose last time).
    i18n_init();

    // Said plainly before anything else, rather than failing deep inside the install.
    DWORD major = 0, minor = 0, build = 0;
    windows_version(major, minor, build);
    if (major < 10) {
        refuse(tr("refuse.old_windows"));
        return 1;
    }
    if (running_under_wine() && !test_mode()) {
        refuse(tr("refuse.wine"));
        return 1;
    }

    // How this installer was started.
    StartOptions options;
    std::wstring replace_path;
    DWORD parent = 0;
    {
        int count = 0;
        LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
        for (int i = 1; args && i < count; ++i) {
            const std::wstring arg = args[i];
            if (lstrcmpiW(arg.c_str(), L"--replace") == 0 && i + 1 < count) {
                replace_path = args[++i];
                continue;
            }
            if (lstrcmpiW(arg.c_str(), L"--parent") == 0 && i + 1 < count) {
                parent = static_cast<DWORD>(wcstoul(args[++i], nullptr, 10));
                continue;
            }
            if (lstrcmpiW(arg.c_str(), L"--uninstall") == 0) {
                options.uninstall = true;
            } else if (lstrcmpiW(arg.c_str(), L"--update") == 0) {
                options.update = true;
            } else if (lstrcmpiW(arg.c_str(), L"--then-play") == 0) {
                options.then_play = true;
            } else if (lstrcmpiW(arg.c_str(), L"--repair") == 0) {
                options.repair = true;
            }
            // anything else is ignored
        }
        if (args) {
            LocalFree(args);
        }
    }

    // Started by an earlier copy of this installer (a newer version, or a
    // new language): that copy closes first.
    if (parent) {
        HANDLE old_process = OpenProcess(SYNCHRONIZE, FALSE, parent);
        if (old_process) {
            WaitForSingleObject(old_process, 60000);
            CloseHandle(old_process);
        }
    }

    // A newer installer, just fetched by an older one: it copies itself over
    // the old one (so shortcuts and the copy in the game folder are the new
    // version from now on) and carries on, running from the protected folder
    // it was fetched into. Nothing is started from the old place, which may
    // be a folder anyone can change (Downloads). Only an older CS:GO
    // Project Installer is ever written over; anything else is left alone.
    if (!replace_path.empty()) {
        options.just_updated = true;
        const std::string self = exe_path();
        const std::string target = narrow(replace_path);
        if (ends_with(lower(target), ".exe") && lower(target) != lower(self) && is_our_installer(replace_path)) {
            bool copied = false;
            for (int attempt = 0; attempt < 40 && !copied; ++attempt) {
                copied = CopyFileW(widen(self).c_str(), replace_path.c_str(), FALSE) != 0;
                if (!copied) {
                    Sleep(250);
                }
            }
        }
    }

    // One installer at a time: a second copy brings the first to the front.
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\CsgoProjectInstaller");
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"CsgoProjectInstaller", nullptr);
        if (existing) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
            return 0;
        }
        // No window: the other copy is closing (an older installer handing
        // over to this one). Wait for it rather than vanishing without a word.
        const DWORD waited = WaitForSingleObject(single, 60000);
        if (waited != WAIT_OBJECT_0 && waited != WAIT_ABANDONED) {
            return 0;
        }
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput gdiplus_input;
    ULONG_PTR gdiplus_token = 0;
    Gdiplus::GdiplusStartup(&gdiplus_token, &gdiplus_input, nullptr);

    // The helper program (curl) is put in this job so it ends with the
    // installer, whichever way it closes.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        net_set_job(job);
    }

    // The controller is never destroyed: background work (an update check
    // waiting on a slow network, say) must not keep a closed installer alive.
    Controller* controller = new Controller();
    // A newer installer taking the place of the copy kept in the game folder
    // (the launcher's "Update now", or Apps and features) works on that
    // install, whatever folder this Windows account remembered last. Done
    // before the start options, so "--update" sees the install's mode.
    if (!replace_path.empty()) {
        const std::string replaced = narrow(replace_path);
        const std::string folder = parent_path(replaced);
        if (lower(file_name(replaced)) == lower(kInstallerCopyName) && looks_like_install(folder)) {
            controller->path_edited(folder);
        }
    }
    controller->set_start_options(options);
    const int code = run_window(instance, *controller, options);
    steam_settings::put_back_now(nullptr);
    // Closing the job ends a helper that is still running.
    if (job) {
        CloseHandle(job);
    }
    Gdiplus::GdiplusShutdown(gdiplus_token);
    start_self_delete();  // after an uninstall: this installer (and its folder) go once it has closed
    ExitProcess(static_cast<UINT>(code));
}
