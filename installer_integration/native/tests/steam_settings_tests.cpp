// The player's settings while Steam works on CS:GO (28 Dec 2026), in a made-up
// Steam folder:  steam_settings_tests <an empty folder>
#include "steam_settings_copy.hpp"
#include "engine_internal.hpp"
#include "steam_settings_rules.hpp"

#include <cstdio>

using namespace csi;
using namespace csi::steam_settings;

static int failed = 0;
static void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failed += ok ? 0 : 1;
}

static std::string steam, copies;
static std::string cfg(const char* account, const char* name) { return steam + "\\userdata\\" + account + "\\4465480\\local\\cfg\\" + name; }
static void put(const std::string& path, const std::string& text)
{
    make_dirs(parent_path(path));
    SetFileAttributesW(widen(path).c_str(), FILE_ATTRIBUTE_NORMAL);
    write_file(path, text);
}
static std::string get(const std::string& path)
{
    std::string text;
    return read_file(path, text) ? text : "(gone)";
}
static void played(const char* account, const char* when, const char* apps = "apps")
{
    put(steam + "\\userdata\\" + account + "\\config\\localconfig.vdf",
        std::string("\"UserLocalConfigStore\"\n{\n\t\"Software\"\n\t{\n\t\t\"Valve\"\n\t\t{\n\t\t\t\"Steam\"\n\t\t\t{\n\t\t\t\t\"") + apps +
            "\"\n\t\t\t\t{\n\t\t\t\t\t\"730\"\n\t\t\t\t\t{\n\t\t\t\t\t\t\"LastPlayed\"\t\t\"5\"\n\t\t\t\t\t}\n\t\t\t\t\t\"4465480\"\n\t\t\t\t\t{\n\t\t\t\t\t\t\"LastPlayed\"\t\t\"" +
            when + "\"\n\t\t\t\t\t}\n\t\t\t\t}\n\t\t\t}\n\t\t}\n\t}\n}\n");
}
// Steam's own logs, with lines as in the real test of 28 Dec 2026.
static std::string content, games;
static std::string at_time(long long when)
{
    const std::time_t t = static_cast<std::time_t>(when);
    char text[32];
    std::strftime(text, sizeof(text), "[%Y-%m-%d %H:%M:%S] ", std::localtime(&t));
    return text;
}
static void content_line(long long when, const std::string& line) { put(steam + "\\logs\\content_log.txt", content += at_time(when) + line + "\n"); }
static void games_line(long long when, const std::string& line) { put(steam + "\\logs\\gameprocess_log.txt", games += at_time(when) + line + "\n"); }
static void installing(long long when) { content_line(when, "AppID 4465480 state changed : Update Required,"); }
// How many copies are whole, and whether a text is still somewhere in the copies.
static int copies_made()
{
    std::vector<std::string> all;
    list_files(copies, all);
    int n = 0;
    for (const std::string& name : all) n += ends_with(name, "/list.txt") ? 1 : 0;
    return n;
}
static bool still_kept(const std::string& text)
{
    std::vector<std::string> all;
    list_files(copies, all);
    for (const std::string& name : all) if (get(join_path(copies, name)) == text) return true;
    return false;
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    const std::string top = argv[1];
    const auto fresh = [&](const char* name) {
        steam = join_path(top, std::string(name) + "\\steam");
        copies = join_path(top, std::string(name) + "\\copies");
        put(cfg("111", "config.cfg"), "one config");
        put(cfg("111", "video.txt"), "one video");
        put(cfg("111", "autoexec \xC3\xA9.cfg"), "one autoexec");
        put(cfg("222", "config.cfg"), "two config");
        put(steam + "\\userdata\\333\\730\\local\\cfg\\config.cfg", "not ours");
        played("111", "1000");
        played("222", "2000", "Apps");
        played("333", "");
        content.clear();
        games.clear();
        games_line(unix_now() - 86400, "AppID 730 adding PID 1 as a tracked process \"x\"");
        content_line(unix_now(), "AppID 4465480 state changed : Fully Installed,Update Queued,Update Running,");
        return Places{steam, copies};
    };
    std::string said;
    const Say log = [&](const std::string& line) { said += line + "\n"; };

    Places at = fresh("1");
    check(keep(at, false, log) && is_open(at) && copies_made() == 1 && still_kept("one autoexec") && still_kept("two config") && !still_kept("not ours"),
          "every account's settings are copied out of Steam's folder, and nothing else");
    check(put_back(at, false, log).put_back == 0, "nothing happened, nothing is written");
    remove_tree(steam + "\\userdata\\111\\4465480");
    put(cfg("222", "config.cfg"), "Steam's own");
    SetFileAttributesW(widen(cfg("222", "config.cfg")).c_str(), FILE_ATTRIBUTE_READONLY);
    const Result back = put_back(at, false, log);
    check(back.put_back == 4 && back.failed == 0 && get(cfg("111", "config.cfg")) == "one config" && get(cfg("111", "video.txt")) == "one video" &&
              get(cfg("111", "autoexec \xC3\xA9.cfg")) == "one autoexec" && get(cfg("222", "config.cfg")) == "two config",
          "a whole folder gone and a changed read-only file: all back, both accounts");
    check(still_kept("Steam's own"), "what was written over is kept too");

    // Played since.
    played("111", "1500");
    put(cfg("111", "config.cfg"), "one config, new");
    put(cfg("222", "config.cfg"), "changed");
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "one config, new", "the account that played keeps its new settings");
    check(get(cfg("222", "config.cfg")) == "two config", "the other account still gets its own back");

    // The second request, before the uninstall.
    check(keep(at, false, log) && copies_made() == 2 && still_kept("one config, new") && still_kept("one config"),
          "played in between: a fresh copy, and the first one stays");
    remove_file(cfg("111", "config.cfg"));
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "one config, new", "and it is the fresh one that goes back");

    // A break in the middle: Steam spoils a file, the installer starts again and asks again.
    at = fresh("2");
    keep(at, false, log);
    put(cfg("111", "config.cfg"), "spoilt");
    check(keep(at, false, log) && copies_made() == 1 && get(cfg("111", "config.cfg")) == "one config", "asking again keeps the FIRST copy and puts it back");

    // The game is open, and Steam's note comes late.
    put(cfg("111", "config.cfg"), "being played");
    remove_file(cfg("111", "video.txt"));
    check(put_back(at, true, log).put_back == 0, "nothing is touched while the game runs");
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "being played" && get(cfg("111", "video.txt")) == "one video",
          "seen running, Steam doesn't say who: only what is gone goes back");
    remove_file(steam + "\\userdata\\222\\config\\localconfig.vdf");
    put(cfg("222", "config.cfg"), "unsure");
    put_back(at, false, log);
    check(get(cfg("222", "config.cfg")) == "unsure", "Steam's note is gone: nothing is written over");

    // A file that cannot be copied: Steam must not be asked.
    at = fresh("3");
    HANDLE held = CreateFileW(widen(cfg("111", "video.txt")).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    check(!keep(at, false, log) && !is_open(at), "a file that cannot be read: no copy, so Steam is not asked");
    CloseHandle(held);
    check(keep(at, false, log), "and it works once the file is free");
    held = CreateFileW(widen(cfg("111", "video.txt")).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD wrote = 0;
    WriteFile(held, "XXX", 3, &wrote, nullptr);
    check(put_back(at, false, log).failed == 1, "a file in use now is said to have failed");
    CloseHandle(held);
    check(put_back(at, false, log).put_back == 1 && get(cfg("111", "video.txt")) == "one video", "and goes back at the next look");

    // The real test: Steam's install itself changed "last played", 3 seconds after its start.
    at = fresh("5");
    played("111", "1798463965");
    keep(at, false, log);
    long long now = unix_now();
    installing(now);
    played("111", std::to_string(now + 3).c_str());
    put(cfg("111", "config.cfg"), "Steam's empty one");
    remove_file(cfg("111", "video.txt"));
    check(put_back(at, false, log).put_back == 2 && get(cfg("111", "config.cfg")) == "one config" && get(cfg("111", "video.txt")) == "one video",
          "Steam's install noted as \"played\": lost and spoilt settings still go back");
    put(cfg("111", "config.cfg"), "spoilt once more");
    {
        HANDLE busy = CreateFileW(widen(cfg("111", "config.cfg")).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        check(!keep(at, false, log) && copies_made() == 1, "putting back fails: Steam isn't asked, and the spoilt settings don't become the copy");
        CloseHandle(busy);
    }
    check(keep(at, false, log) && get(cfg("111", "config.cfg")) == "one config", "once the file is free it goes back, and then Steam may be asked");

    // Really played after the install.
    at = fresh("6");
    keep(at, false, log);
    now = unix_now();
    installing(now);
    played("111", std::to_string(now + 3).c_str());
    games_line(now, "AppID 4465480 adding PID 84480 as a tracked process \"x\"");
    put(cfg("111", "config.cfg"), "newer, from playing");
    remove_file(cfg("111", "video.txt"));
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "newer, from playing" && get(cfg("111", "video.txt")) == "one video",
          "our game ran, Steam's note still says install: the newer file stays, the missing one goes back");
    played("111", std::to_string(now + 900).c_str());
    remove_file(cfg("111", "video.txt"));
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "newer, from playing" && get(cfg("111", "video.txt")) == "one video", "played later: the same");

    // Two accounts: the other one played, and Steam's note about this one is late.
    at = fresh("11");
    keep(at, false, log);
    now = unix_now();
    content_line(now, "AppID 4465480 scheduler finished : removed from schedule");
    games_line(now, "AppID 4465480 adding PID 84480 as a tracked process \"x\"");
    played("222", std::to_string(now + 900).c_str());
    put(cfg("111", "config.cfg"), "newer, from playing");
    remove_file(cfg("111", "video.txt"));
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "newer, from playing" && get(cfg("111", "video.txt")) == "one video",
          "another account played: no proof that this one didn't, nothing is written over");

    // A line about our number that we don't know.
    at = fresh("12");
    keep(at, false, log);
    content_line(unix_now(), "AppID 4465480 scheduler finished : removed from schedule");
    games_line(unix_now(), "App 4465480 process created 84480");
    put(cfg("111", "config.cfg"), "newer perhaps");
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "newer perhaps", "an unknown line in Steam's log: not sure, nothing is written over");

    // Changed by hand, long after Steam was busy.
    at = fresh("7");
    now = unix_now();
    content.clear();
    installing(now - 3600);
    played("111", std::to_string(now - 3597).c_str());
    keep(at, false, log);
    put(cfg("111", "autoexec \xC3\xA9.cfg"), "changed by hand");
    put_back(at, false, log);
    check(get(cfg("111", "autoexec \xC3\xA9.cfg")) == "changed by hand", "a file changed while Steam did nothing is the player's own");
    CopyFileW(widen(cfg("111", "video.txt")).c_str(), widen(cfg("111", "config.cfg")).c_str(), FALSE);
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "one video", "also one copied in with an old date");

    // Steam without its logs: in doubt, nothing is written over.
    at = fresh("8");
    remove_tree(steam + "\\logs");
    keep(at, false, log);
    put(cfg("111", "config.cfg"), "who knows");
    remove_file(cfg("111", "video.txt"));
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "who knows" && get(cfg("111", "video.txt")) == "one video", "no logs: only what is gone goes back");

    // The player says No to the uninstall.
    at = fresh("9");
    keep(at, false, log);
    now = unix_now();
    removal_was_asked(at, now);
    put(cfg("111", "config.cfg"), "Steam's empty one");
    check(!look_again(at, false, {true, true, false}, now + 30, log) && get(cfg("111", "config.cfg")) == "one config",
          "while Steam's question is open the settings are looked after");
    put(cfg("111", "config.cfg"), "the player's own again");
    remove_file(cfg("111", "video.txt"));
    check(look_again(at, false, {true, true, false}, now + 11 * 60, log) && get(cfg("111", "config.cfg")) == "the player's own again" &&
              get(cfg("111", "video.txt")) == "one video",
          "No to the uninstall: over after ten minutes, and nothing newer is written over");
    check(keep(at, false, log) && !look_again(at, false, {true, true, false}, now + 11 * 60, log), "a new request starts it again");
    check(look_again(at, false, {true, false, false}, now + 60, log), "Yes to the uninstall: over once Steam's copy is gone");
    check(!look_again(at, false, {true, false, true}, now + 60, log) && !look_again(at, false, {false, false, false}, now + 60, log) &&
              !look_again(at, true, {true, false, false}, now + 60, log),
          "not over while an install is on its way, without Steam, or while the game runs");

    // A damaged copy never replaces anything.
    at = fresh("10");
    keep(at, false, log);
    std::string open;
    read_file(join_path(copies, "open.txt"), open);
    put(join_path(copies, open + "\\userdata\\111\\4465480\\local\\cfg\\config.cfg"), "damaged copy");
    put(cfg("111", "config.cfg"), "changed");
    check(put_back(at, false, log).failed == 1 && get(cfg("111", "config.cfg")) == "changed", "a damaged copy is never put back");

    finish(at);
    check(!is_open(at) && copies_made() == 1 && still_kept("one autoexec"), "at the end the copy stays");
    content_line(unix_now(), "AppID 4465480 state changed : Uninstalled,");
    put(cfg("111", "config.cfg"), "the player's own change");
    put_back(at, false, log);
    check(get(cfg("111", "config.cfg")) == "the player's own change", "and nothing is put back any more");
    check(keep({"", copies}, false, log), "no Steam: nothing to do");
    make_dirs(join_path(top, "4\\steam"));
    check(keep({join_path(top, "4\\steam"), join_path(top, "4\\copies")}, false, log), "a new Steam without accounts is fine");
    check(last_played("broken \"UserLocalConfigStore\" { \"Software") == 0, "a broken note of Steam's");
    check(said.find("Put back 4") != std::string::npos, "the log says it");
    std::printf(failed ? "%d WENT WRONG\n" : "ALL GOOD\n", failed);
    return failed ? 1 : 0;
}
