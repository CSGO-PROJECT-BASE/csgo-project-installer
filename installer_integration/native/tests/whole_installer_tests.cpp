// The whole installer without its window (28 Dec 2026): run_whole_installer_tests.py
// starts this and plays the player, Steam and the servers.
//   whole_installer_tests <install|update|repair|repair,button> <game folder> <work folder> [answers, such as 1,2] [language]
//
// Nothing of the real PC is touched: Windows' registry is put aside for one of
// its own, removed at the end, and every Windows folder (Start menu, desktop, AppData) is
// one inside the work folder.
#include "engine_internal.hpp"
#include "app.hpp"
#include "i18n.hpp"
#include "net.hpp"
#include "other_way.hpp"

#include <shlobj.h>

#include <cstdio>
#include <sstream>

using namespace csi;

static std::wstring g_folders;

// util.cpp and engine_self_update.cpp are built to ask this instead of Windows (tests.cmake).
extern "C" HRESULT STDAPICALLTYPE cs_test_known_folder(REFKNOWNFOLDERID id, DWORD, HANDLE, PWSTR* out)
{
    wchar_t name[64];
    StringFromGUID2(id, name, 64);
    const std::wstring path = g_folders + L"\\" + name;
    CreateDirectoryW(path.c_str(), nullptr);
    *out = static_cast<PWSTR>(CoTaskMemAlloc((path.size() + 1) * sizeof(wchar_t)));
    wcscpy_s(*out, path.size() + 1, path.c_str());
    return S_OK;
}

static void say(const char* what, std::string text)
{
    for (char& c : text) {
        c = c == '\n' || c == '\r' ? ' ' : c;
    }
    std::printf("%s|%s\n", what, text.c_str());
    std::fflush(stdout);
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 4 || !engine_detail::test_mode() || engine_detail::env("CS_PATCH_BASE_URL").find("http://127.0.0.1") != 0 ||
        engine_detail::env("CS_STATS_URL").find("http://127.0.0.1") != 0 || engine_detail::env("CS_HELP_URL").find("http://127.0.0.1") != 0) {
        std::printf("STOPPED|only against servers on this PC\n");
        return 2;
    }
    const std::string action = narrow(argv[1]), dest = narrow(argv[2]);
    g_folders = std::wstring(argv[3]) + L"\\windows folders";
    CreateDirectoryW(g_folders.c_str(), nullptr);
    std::vector<int> answers;
    std::stringstream list(argc > 4 ? narrow(argv[4]) : std::string());
    for (std::string one; std::getline(list, one, ',');) {
        answers.push_back(std::atoi(one.c_str()));
    }
    // Windows reads how to use the internet from its registry, once: before it is put aside.
    net_init("checks");
    std::string body;
    NetError error;
    http_get_text(engine_detail::env("CS_PATCH_BASE_URL") + "/release_config.json", body, error, 1);
    const std::wstring own = L"Software\\CS installer checks " + std::to_wstring(GetCurrentProcessId());
    HKEY user = nullptr, machine = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, (own + L"\\user").c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &user, nullptr) != ERROR_SUCCESS ||
        RegCreateKeyExW(HKEY_CURRENT_USER, (own + L"\\machine").c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &machine, nullptr) != ERROR_SUCCESS ||
        RegOverridePredefKey(HKEY_LOCAL_MACHINE, machine) != ERROR_SUCCESS || RegOverridePredefKey(HKEY_CURRENT_USER, user) != ERROR_SUCCESS) {
        std::printf("STOPPED|no registry of its own\n");
        return 2;
    }
    if (engine_detail::env("CS_TEST_ASKED_BEFORE") == "1") {
        save_setting_text("SteamCsgoAsked", std::to_string(engine_detail::unix_now()));  // Steam fetched CS:GO for us a moment ago
    }
    if (engine_detail::env("CS_TEST_CHECK_ASKED_BEFORE") == "1") {
        save_setting_text("SteamCheckAsked", std::to_string(engine_detail::unix_now() - 10));  // Check files was pressed a moment ago
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    i18n_init();
    choose_language(argc > 5 ? narrow(argv[5]) : "en");
    remember_install_dir(dest);
    int code = 1;
    {
        Controller* app = new Controller();
        app->set_prerequisites(false);
        app->path_edited(dest);
        app->wait_idle();
        size_t logged = 0, answered = 0;
        std::string status, detail, primary;
        const auto look = [&]() {
            const View now = app->view();
            for (; logged < now.log.size(); ++logged) {
                say("LOG", now.log[logged]);
            }
            if (now.status != status) {
                status = now.status;
                say("STATUS", status + " / " + now.detail);
            } else if (now.detail != detail) {
                say("DETAIL", now.detail);
            }
            detail = now.detail;
            for (const Message& m : app->take_messages()) {
                std::string text = m.text;
                for (const auto& choice : m.choices) {
                    text += " [" + std::to_string(choice.first) + " " + choice.second + "]";
                }
                if (m.question) {
                    text += " [Enter " + std::to_string(m.safe) + "]";
                }
                say(m.question ? "QUESTION" : "MESSAGE", text);
                if (m.question) {
                    app->answer(m.question, answered < answers.size() ? answers[answered] : 2);
                    ++answered;
                }
            }
            return now;
        };
        View now = look();
        say("MODE", now.mode == Mode::Update ? "update" : "install");
        // "repair,button": then the main button is pressed too, once.
        const bool again = action == "repair,button";
        if (action == "repair" || again) {
            app->check_files();
        } else {
            say("READY", now.update_summary + (now.update_ready ? " (ready)" : ""));
            app->primary();
        }
        const auto to_the_end = [&]() {
            do {
                Sleep(100);
                now = look();
            } while (app->busy());
            app->wait_idle();
            now = look();
            say("END", std::string(now.finished ? "finished" : "stopped") + "|" + now.primary_label + "|" + (now.primary_enabled ? "button on" : "button off"));
        };
        to_the_end();
        if (again && !now.finished) {
            say("SUMMARY", now.update_summary);
            app->primary();
            to_the_end();
        }
        if (now.failed) {
            say("REPORT", app->report_text());
        }
        code = now.finished ? 0 : 1;
    }
    RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
    RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
    RegCloseKey(user);
    RegCloseKey(machine);
    RegDeleteTreeW(HKEY_CURRENT_USER, own.c_str());
    std::fflush(stdout);
    ExitProcess(static_cast<UINT>(code));
}
