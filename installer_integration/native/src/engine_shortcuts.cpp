// ---------------------------------------------------------------------------
// The desktop and Start menu shortcuts.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

namespace {

// ---------------------------------------------------------------------------
// Shortcuts, starting the launcher, removing
// ---------------------------------------------------------------------------

// Makes one Windows shortcut.
bool make_link(const std::string& link_path, const std::string& target, const std::string& workdir, std::string& error)
{
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                  reinterpret_cast<void**>(&link));
    if (SUCCEEDED(hr)) {
        link->SetPath(widen(target).c_str());
        link->SetWorkingDirectory(widen(workdir).c_str());
        link->SetDescription(L"Launch CS:GO Project");
        link->SetIconLocation(widen(target).c_str(), 0);
        IPersistFile* file = nullptr;
        hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file));
        if (SUCCEEDED(hr)) {
            hr = file->Save(widen(link_path).c_str(), TRUE);
            file->Release();
        }
        link->Release();
    }
    if (SUCCEEDED(init)) {
        CoUninitialize();
    }
    if (FAILED(hr)) {
        error = windows_error(static_cast<DWORD>(hr));
        return false;
    }
    return true;
}

}  // namespace

// Finishing and removing. Start menu always; desktop when asked.
bool create_shortcuts(const std::string& install_dir, bool desktop, std::string& error)
{
    const std::string target = join_path(install_dir, kLauncherExe);
    if (!file_exists(target)) {
        error = "the launcher is not in the install folder";
        return false;
    }
    // The Start menu entry is always made, so the game can be found by
    // searching for it; the desktop one is the player's choice.
    const std::string start = start_menu_dir();
    bool ok = true;
    std::string start_error;
    if (start.empty() || !make_link(join_path(start, std::string(kAppName) + ".lnk"), target, install_dir, start_error)) {
        error = "the Start menu shortcut could not be made" + (start_error.empty() ? "" : " (" + start_error + ")");
        ok = false;
    }
    if (desktop) {
        const std::string folder = desktop_dir();
        std::string desktop_error;
        if (folder.empty() || !make_link(join_path(folder, std::string(kAppName) + ".lnk"), target, install_dir,
                                         desktop_error)) {
            error = "the desktop shortcut could not be made" + (desktop_error.empty() ? "" : " (" + desktop_error + ")");
            ok = false;
        }
    }
    return ok;
}

void remove_shortcut(Context& ctx)
{
    for (const std::string& folder : {desktop_dir(), start_menu_dir()}) {
        if (folder.empty()) {
            continue;
        }
        const std::string link = join_path(folder, std::string(kAppName) + ".lnk");
        if (file_exists(link)) {
            if (remove_file(link)) {
                ctx.log("Removed shortcut: " + link);
            } else {
                ctx.log("Warning: could not remove shortcut " + link);
            }
        }
    }
}

}  // namespace csi
