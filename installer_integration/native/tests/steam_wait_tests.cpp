// The wait for CS:GO in Steam, in a made-up Steam folder and with a made-up
// clock (28 Dec 2026). The notes and log lines are those of the real test of
// that day:  steam_wait_tests <an empty folder>
#include "csgo_from_steam.hpp"
#include "engine_internal.hpp"
#include "steam_client.hpp"
#include "steam_wait_rules.hpp"

#include <cstdio>

using namespace csi;
using steam_wait::Shown;

static int failed = 0;
static void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failed += ok ? 0 : 1;
}

static std::string steam, content, games;
static void put(const std::string& path, const std::string& text)
{
    make_dirs(parent_path(path));
    write_file(path, text);
}
static void content_line(const std::string& line) { put(steam + "\\logs\\content_log.txt", content += line + "\n"); }
static void games_line(const std::string& line) { put(steam + "\\logs\\gameprocess_log.txt", games += line + "\n"); }
static const std::string kNote = "\\steamapps\\appmanifest_4465480.acf";
static void note(const char* flags, const char* done, const char* total)
{
    put(steam + kNote, std::string("\"AppState\"\n{\n\t\"appid\"\t\t\"4465480\"\n\t\"StateFlags\"\t\t\"") + flags +
                           "\"\n\t\"installdir\"\t\t\"csgo legacy\"\n\t\"BytesToDownload\"\t\t\"" + total + "\"\n\t\"BytesDownloaded\"\t\t\"" + done + "\"\n}\n");
}

static double now_at = 1000;
static bool open_now = true, signed_now = true;
struct Seen {
    int asks = 0, shops = 0, sites = 0, opens = 0, offers = 0;
    Shown show = Shown::Nothing;
    double changed_at = 0;
};
static Seen seen;
static void run(steam_wait::Waiting& waiting, double seconds)
{
    for (const double until = now_at + seconds; now_at < until; now_at += 2) {
        const auto found = csgo_from_steam::look();
        const auto logs = steam_client::logs(found.steam_folder);
        steam_wait::Look look;
        look.now = now_at;
        look.steam = found.steam;
        look.running = open_now;
        look.signed_in = signed_now;
        look.state = found.state;
        look.queued = logs.work.queued;
        look.library = steam_client::library_stamp(found.steam_folder);
        look.counts_as_installed = !found.state.known && steam_log::counts_as_installed(logs.runs, logs.work);
        const auto next = waiting.look(look);
        seen.asks += next.ask;
        seen.shops += next.open_shop;
        seen.sites += next.open_site;
        seen.opens += next.open_steam;
        seen.offers += next.offer_other;
        seen.changed_at = next.changed ? now_at : seen.changed_at;
        seen.show = next.show;
    }
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    SetEnvironmentVariableW(L"CS_INSTALLER_TEST", L"1");
    const auto fresh = [&](const char* name) {
        steam = join_path(argv[1], name);
        content.clear();
        games.clear();
        make_dirs(steam + "\\steamapps");
        put(steam + "\\steam.exe", "made up");
        SetEnvironmentVariableW(L"CS_TEST_STEAM_FOLDER", widen(steam).c_str());
        open_now = signed_now = true;
        seen = Seen();
    };

    // The real afternoon: Steam open since the night, our game ran, Steam shows Play.
    fresh("1");
    content_line("[2026-12-28 00:33:26] Loaded 12 apps from install folder \"A:\\Program Files\\steamapps\\appmanifest_*.acf\".");
    games_line("[2026-12-27 00:00:07] AppID 4465480 adding PID 14264 as a tracked process \"\"A:\\game\\CSGO Project.exe\"\"");
    games_line("[2026-12-28 12:06:17] AppID 4465480 adding PID 48160 as a tracked process \"\"A:\\game\\CSGO Project.exe\"\"");
    games_line("[2026-12-28 12:09:04] AppID 4465480 no longer tracking PID 48160, exit code 0");
    steam_wait::Waiting real(false);
    const double began = now_at;
    run(real, 14);
    check(seen.asks == 1 && seen.show == Shown::Ask, "Steam is asked for its install window, once");
    run(real, 60);
    check(seen.show == Shown::OpenAgain && seen.changed_at - began <= 20, "no window can come after our game ran: said within 20 seconds, not two minutes");
    check(seen.asks == 1 && seen.shops == 0 && seen.offers == 0, "no shop page and no other way offered meanwhile");
    open_now = false;
    run(real, 10);
    check(seen.show == Shown::OpenSteam && seen.opens == 1, "the player closed Steam: we open it again, once");
    open_now = true;
    signed_now = false;
    content_line("[2026-12-28 16:51:27] Loaded 12 apps from install folder \"A:\\Program Files\\steamapps\\appmanifest_*.acf\".");
    run(real, 30);
    check(seen.show == Shown::OpenSteam && seen.asks == 1 && seen.opens == 1, "not signed in yet: Steam isn't asked");
    signed_now = true;
    run(real, 20);
    check(seen.show == Shown::Ask && seen.asks == 2, "signed in: asked again by itself");
    run(real, 20);  // the player took 39 seconds
    check(seen.show == Shown::Ask && seen.shops == 0, "39 seconds until Install is pressed: nothing gets in the way");
    note("2", "0", "0");
    run(real, 4);
    note("1026", "0", "14783871008");
    run(real, 20);
    check(seen.show == Shown::Loading, "downloading");
    note("1538", "5563234112", "14783871008");
    run(real, 400);
    check(seen.show == Shown::Paused && seen.asks == 2 && seen.offers == 0, "Steam paused (state 1538): said so, nothing else is asked or offered");
    note("1026", "5563234112", "14783871008");
    run(real, 4);
    check(seen.show == Shown::Loading, "Resume was pressed: downloading again");
    open_now = false;
    run(real, 8);
    check(seen.show == Shown::OpenSteam && seen.opens == 2, "Steam closed in the middle of the download: it's opened again");
    open_now = true;
    run(real, 8);
    check(seen.show == Shown::Loading && seen.asks == 2, "and the download goes on without a new question");
    note("4", "14783871008", "14783871008");
    make_dirs(steam + "\\steamapps\\common\\csgo legacy\\csgo");
    run(real, 2);
    check(seen.show == Shown::Ready, "finished (state 4)");

    // Closed and opened so quickly that no look saw it.
    fresh("2");
    content_line("[2026-12-28 00:33:26] Loaded 12 apps from install folder \"x\".");
    games_line("[2026-12-28 12:06:17] AppID 4465480 adding PID 48160 as a tracked process \"x\"");
    steam_wait::Waiting quick(false);
    run(quick, 40);
    content_line("[2026-12-28 16:51:27] Loaded 12 apps from install folder \"x\".");
    run(quick, 10);
    check(seen.show == Shown::Ask && seen.asks == 2, "a quick restart is noticed in Steam's log");

    // An account without CS:GO in its library: nothing comes, and nothing ran.
    fresh("3");
    content_line("[2026-12-28 16:51:27] Loaded 12 apps from install folder \"x\".");
    games_line("[2026-12-27 10:00:00] AppID 730 adding PID 1 as a tracked process \"x\"");
    put(steam + "\\userdata\\111\\config\\licensecache", "locked");
    steam_wait::Waiting none(false);
    run(none, 60);
    check(seen.show == Shown::Ask && seen.shops == 0, "a minute for the install window");
    run(none, 20);
    check(seen.show == Shown::AddToLibrary && seen.shops == 1, "then CS:GO's page in Steam, with what to press");
    Sleep(50);
    put(steam + "\\userdata\\111\\config\\licensecache", "locked, and longer");
    run(none, 4);
    check(seen.show == Shown::Ask && seen.asks == 2, "something new in the library: the install window is asked for again");
    run(none, 200);
    check(seen.offers == 1 && seen.shops == 1 && seen.asks == 2, "still nothing: another way is offered, once, and no more windows");

    // A PC without Steam.
    fresh("4");
    SetEnvironmentVariableW(L"CS_TEST_STEAM_FOLDER", L"");
    open_now = signed_now = false;
    steam_wait::Waiting without(false);
    run(without, 300);
    check(seen.show == Shown::GetSteam && seen.sites == 1 && seen.offers == 0, "no Steam: its page once, and five minutes of peace");
    SetEnvironmentVariableW(L"CS_TEST_STEAM_FOLDER", widen(steam).c_str());
    run(without, 10);
    check(seen.show == Shown::OpenSteam && seen.opens == 1, "Steam is there now: noticed and opened");
    open_now = signed_now = true;
    run(without, 10);
    check(seen.show == Shown::Ask && seen.asks == 1, "and asked by itself");

    // Something changes in the library again and again.
    fresh("5");
    content_line("[2026-12-28 16:51:27] Loaded 12 apps from install folder \"x\".");
    steam_wait::Waiting often(false);
    for (int i = 0; i < 40; ++i) {
        Sleep(20);
        put(steam + "\\userdata\\111\\config\\licensecache", std::string(i + 1, 'x'));
        run(often, 20);
    }
    check(seen.asks == 4 && seen.shops == 1, "the library changes 40 times: asked three times more, not 40");

    // The player closes Steam's sign-in window again and again.
    fresh("6");
    open_now = signed_now = false;
    steam_wait::Waiting closing(false);
    run(closing, 146);
    check(seen.opens == 3 && seen.offers == 1 && seen.show == Shown::OpenItYourself,
          "Steam is closed every time: opened three times, then left to the player and the other way offered at once");
    run(closing, 3600);
    check(seen.opens == 3 && seen.offers == 1, "an hour later still three times, and one offer");
    closing.ask_later(now_at);  // "Keep waiting", or the question was closed
    run(closing, 590);
    check(seen.offers == 1, "keep waiting: ten minutes of peace");
    run(closing, 30);
    check(seen.offers == 2 && seen.opens == 3, "then the question comes back, so nobody is left without a way on");
    open_now = true;
    run(closing, 4);
    check(seen.show == Shown::OpenSteam, "the player opened it: waits for the sign-in");
    signed_now = true;
    content_line("[2026-12-28 16:51:27] Loaded 12 apps from install folder \"x\".");
    games_line("[2026-12-28 17:12:00] AppID 4465480 adding PID 84480 as a tracked process \"x\"");
    run(closing, 20);
    check(seen.show == Shown::OpenAgain, "signed in, and here our game ran before");
    open_now = false;
    run(closing, 10);
    check(seen.show == Shown::OpenSteam && seen.opens == 4, "closed because we asked for it: that once it's opened again all the same");

    // Paused for long, and waiting behind other downloads.
    fresh("7");
    content_line("[2026-12-28 16:51:27] Loaded 12 apps from install folder \"x\".");
    note("1538", "5563234112", "14783871008");
    steam_wait::Waiting still(false);
    run(still, 590);
    check(seen.show == Shown::Paused && seen.offers == 0, "paused: ten minutes of peace");
    run(still, 3000);
    check(seen.offers == 1 && seen.asks == 0, "then the other way, once");
    note("1026", "5563234112", "14783871008");
    content_line("[2026-12-28 16:59:21] AppID 4465480 state changed : Update Required,Update Queued,Update Started,");
    run(still, 6);
    check(seen.show == Shown::Loading, "a moment in Steam's queue is nothing to talk about");
    run(still, 700);
    check(seen.show == Shown::Queued && seen.offers == 2, "waiting behind other downloads: said so, and the other way after ten minutes");
    content_line("[2026-12-28 16:59:21] AppID 4465480 state changed : Update Required,Update Queued,Update Running,Update Started,");
    run(still, 4000);
    check(seen.show == Shown::Loading && seen.offers == 2, "its turn came: a slow download is left alone");

    // Paused and resumed during Steam's check: the words must change back.
    steam_wait::Waiting in_check(true);
    note("1538", "0", "178784");
    run(in_check, 4);
    note("1026", "0", "178784");
    seen.changed_at = 0;
    run(in_check, 2);
    check(seen.show == Shown::Checking && seen.changed_at > 0, "resumed during a check: \"press Resume\" goes away");

    // A folder that Steam was removed from.
    remove_file(steam + "\\steam.exe");
    check(!csgo_from_steam::look().steam, "a Steam folder without steam.exe isn't Steam");

    // Steam checking its copy: the note says "installed" all the time.
    using namespace steam_log;
    const std::string before = "[2026-12-28 17:00:49] AppID 4465480 scheduler finished : removed from schedule (result No Error, state 0xc) \n";
    const std::string start = "[2026-12-28 17:04:04] Start validating appID 4465480 on BuildID 22100934\n"
                              "[2026-12-28 17:04:04] AppID 4465480 state changed : Fully Installed,Update Queued,Update Running,\n";
    const std::string end = "[2026-12-28 17:05:31] AppID 4465480 scheduler finished : removed from schedule (result No Error, state 0xc) \n";
    const long long asked = line_time("[2026-12-28 17:04:03] x");
    check(check_since(read_work(before), asked) == Check::NotSeen, "a check: not begun yet");
    check(check_since(read_work(before + start), asked) == Check::Going, "going on");
    check(check_since(read_work(before + start + end), asked) == Check::Over, "over after 87 seconds");
    check(check_since(read_work(before + start + end), asked + 128) == Check::NotSeen, "an earlier check doesn't count for a new one");
    check(check_since(read_work(before + start + "[2026-12-28 17:04:30] Loaded 12 apps from install folder \"x\".\n"), asked) == Check::Stopped,
          "Steam was closed in the middle of it");

    // When Steam counts it as installed.
    const Work today = read_work("[2026-12-28 16:51:27] Loaded 12 apps from install folder \"x\".\n[2026-12-28 17:08:12] AppID 4465480 state changed : Uninstalled,\n");
    Runs runs = read_runs("[2026-12-28 17:11:58] AppID 4465480 adding PID 84480 as a tracked process \"x\"\n");
    check(counts_as_installed(runs, today), "our game ran after the uninstall: Play, as in the real test");
    runs.last = line_time("[2026-12-28 17:02:00] x");
    check(!counts_as_installed(runs, today), "it ran before the uninstall: not said");
    check(!counts_as_installed(Runs(), today) && !counts_as_installed(runs, Work()), "logs that say nothing claim nothing");
    // Words we don't know, one day.
    const std::string old_line = "[2026-12-27 10:00:00] AppID 730 adding PID 1 as a tracked process \"x\"\n";
    const long long copied = line_time("[2026-12-28 12:00:00] x");
    check(read_runs(old_line).none_since(copied), "nothing about our number: nobody ran");
    check(!read_runs(old_line + "[2026-12-28 13:00:00] App 4465480 process created 84480\n").none_since(copied) &&
              !read_runs(old_line + "28/12/2026 13:00 AppID 4465480 adding PID 84480\n").none_since(copied),
          "an unknown line, or one without a time we can read: not sure");
    const Work odd = read_work("[2026-12-28 13:00:00] AppID 4465480 state changed : Fully Installed,App Running,\n");
    check(odd.unsure > copied && odd.lines.empty(), "an unknown state in the other log: not sure either, and no work of Steam's");
    const Work real_lines = read_work("[2026-12-28 16:54:03] AppID 4465480 state changed : Update Required,Update Queued,Update Started, (File locked)\n"
                                      "[2026-12-28 16:53:02] Dependency added: parent 228980, child 4465480, depot 228988\r\n"
                                      "[2026-12-28 17:07:15] AppID 4465480 state changed : Update Required,Fully Installed,Update Queued,Files Corrupt,Update Running,\n"
                                      "[2026-12-28 17:08:11] AppID 4465480 state changed : Update Required,Fully Installed,Files Missing,Uninstalling,\n"
                                      "[2026-12-28 17:00:34] Current download rate: 857.914 Mbps\n");
    check(real_lines.unsure == 0 && real_lines.lines.size() == 4 && real_lines.speed > 857 && real_lines.speed < 858, "the real lines are all known");
    check(read_runs("rubbish\n[2026-99-").from == 0 && read_work("4465480 [ rubbish").lines.empty(), "broken logs");
    std::printf(failed ? "%d WENT WRONG\n" : "ALL GOOD\n", failed);
    return failed ? 1 : 0;
}
