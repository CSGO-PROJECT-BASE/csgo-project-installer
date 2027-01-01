// Paused, offline, cut off (28 Dec 2026): the real test's own log lines, played
// again second by second:  steam_check_tests <the folder steam_log_lines>
#include "../src/steam_check_rules.hpp"
#include "../src/steam_wait_rules.hpp"

#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>

using namespace csi;
using namespace csi::steam_log;
using steam_check::End;

static int failed = 0;
static void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failed += ok ? 0 : 1;
}

static std::string folder;
static std::string lines_of(const char* name)
{
    std::ifstream in(folder + "\\" + name, std::ios::binary);
    const std::string out((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(out.size() > 300, name);
    return out;
}
// What stood in the log at that moment.
static std::string until(const std::string& text, long long when)
{
    std::string out;
    each_line(text, [&](const std::string& line) { out += line_time(line) <= when ? line + "\n" : std::string(); });
    return out;
}
static long long at(const char* clock) { return line_time(std::string("[2026-12-28 ") + clock + "] x"); }

struct Played {
    End end = End::NotYet;
    double after = 0;
    std::vector<steam_check::Shown> shown;
};
// Looks every two seconds, as the installer does.
static Played play(long long asked, double longest, const std::function<std::string(long long)>& content, const std::function<Line(long long)>& line,
                   const std::function<bool(long long)>& running = [](long long) { return true; }, long long opened = 0)
{
    Played out;
    steam_check::Waiting waiting;
    for (double t = 2; t <= longest && out.end == End::NotYet; t += 2) {
        const long long now = asked + static_cast<long long>(t);
        const Work work = read_work(content(now), now >= opened ? opened : 0);
        steam_check::Look look;
        look.now = t;
        look.check = check_since(work, asked);
        look.line = line(now);
        look.steam_start = work.steam_start;
        look.running = running(now);
        look.opening = steam_check::opening(look.running, now >= opened ? opened : 0, work.steam_start, now);
        const steam_check::Next next = waiting.look(look);
        if (out.shown.empty() || out.shown.back() != next.show) {
            out.shown.push_back(next.show);
        }
        out.end = next.end;
        out.after = t;
    }
    return out;
}
static const auto online = [](long long) { return Line::Online; };
static const auto offline = [](long long) { return Line::Offline; };
static const auto unknown = [](long long) { return Line::Unknown; };

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    folder = argv[1];
    const std::string pause = lines_of("install with a pause.txt"), whole = lines_of("check that ended.txt"),
                      away = lines_of("check while offline, then online.txt"), cut = lines_of("check cut off by closing Steam.txt"),
                      line = lines_of("connection offline, then online.txt"), other = lines_of("another download goes first (other game's number changed).txt");
    using steam_check::Shown;

    // 1. Paused by hand, 19:41:48 to 19:42:48.
    check(!read_work(until(pause, at("19:41:30"))).paused && !read_work(until(pause, at("19:41:30"))).queued, "downloading: neither paused nor queued");
    check(read_work(until(pause, at("19:41:49"))).paused && read_work(until(pause, at("19:42:47"))).paused, "Pause pressed in Steam: paused, all the minute");
    check(!read_work(until(pause, at("19:42:48"))).paused, "Resume pressed: not paused any more");
    check(!read_work(pause).paused && !read_work(pause).queued && read_work(pause).unsure == 0, "finished: neither, and every line is known");
    std::string first = other.substr(0, other.rfind("[2026-05-03 22:46:00]"));
    check(read_work(first).queued && !read_work(first).paused, "another download goes first: queued, not paused");
    check(!read_work(other).queued, "its turn again");
    check(!read_work(until(pause, at("19:42:00")) + "[2026-12-28 19:42:10] Loaded 12 apps from install folder \"x\".\n").paused, "Steam was opened again: an old pause doesn't count");
    {
        steam_wait::Waiting waiting(false);
        std::vector<steam_wait::Shown> shown;
        double paused_at = 0;
        for (long long now = at("19:41:30"); now < at("19:43:30"); now += 2) {
            const Work work = read_work(until(pause, now));
            steam_wait::Look look;
            look.now = static_cast<double>(now - at("19:41:00"));
            look.steam = look.running = look.signed_in = true;
            look.queued = work.queued;
            look.paused = work.paused;
            look.state = steam_game::read_game("\"AppState\" { \"appid\" \"4465480\" \"StateFlags\" \"1026\" \"installdir\" \"csgo legacy\" \"BytesToDownload\" \"14783871008\" }", steam_game::kCsgo);
            const auto next = waiting.look(look);
            if (shown.empty() || shown.back() != next.show) {
                shown.push_back(next.show);
                paused_at = next.show == steam_wait::Shown::Paused ? static_cast<double>(now - at("19:41:48")) : paused_at;
            }
        }
        check(shown == std::vector<steam_wait::Shown>({steam_wait::Shown::Loading, steam_wait::Shown::Paused, steam_wait::Shown::Loading}) && paused_at <= 10,
              "the window (state 1026 as in the real test): downloading, paused within 10 seconds, downloading. Never \"queue\"");
    }

    // 2. Offline from 19:54:21 to 20:01:13.
    check(read_line(line) == Line::Online && read_line(until(line, at("19:54:21"))) == Line::Offline && read_line(until(line, at("20:01:13"))) == Line::Online &&
              read_line("") == Line::Unknown && read_line("rubbish\n[2026-12-28 19:54:21] [") == Line::Unknown, "online and offline from Steam's connection log");
    const auto real_line = [&](long long now) { return read_line(until(line, now)); };
    const auto away_now = [&](long long now) { return until(away, now); };
    Played seen = play(at("19:54:45"), 600, away_now, real_line);
    check(seen.end == End::Offline && seen.after >= 60 && seen.after <= 66, "Steam offline: known after a minute, not after 45");
    check(seen.shown == std::vector<Shown>({Shown::Checking}), "and never \"in the queue\" or \"paused\" before that");
    seen = play(at("19:54:45"), 3600, away_now, unknown);
    check(seen.end == End::NotChecked && seen.after <= 66, "without a connection log: the general words, after a minute too");
    seen = play(at("19:54:45"), 3600, [&](long long now) { return until(away, std::min(now, at("19:54:45"))); }, online);
    check(seen.end == End::NotChecked && seen.after >= 600 && seen.after <= 604 && seen.shown.back() == Shown::Queued,
          "online, but in Steam's queue: said so, and after ten minutes a way on");
    seen = play(at("19:54:30"), 600, [&](long long now) { return until(whole, std::min(now, at("19:52:23"))); }, offline);
    check(seen.end == End::Offline && seen.after <= 62, "signed out, nothing in the log at all: a minute");
    seen = play(at("19:54:30"), 600, [&](long long now) { return until(whole, std::min(now, at("19:52:23"))); }, online);
    check(seen.end == End::NotChecked && seen.after <= 62, "online and nothing in the log: a minute, the general words");
    // The player goes online and presses Check files: that check is still in Steam's hands.
    const Work queued = read_work(until(away, at("19:58:00")));
    check(steam_check::in_hand(queued, true, at("20:01:15")) && !steam_check::in_hand(queued, false, at("20:01:15")) && !steam_check::in_hand(queued, true, at("23:30:00")),
          "a check Steam still has in hand isn't asked for again; a closed Steam or an old line is");
    check(!steam_check::in_hand(read_work(whole), true, at("19:52:30")) && !steam_check::in_hand(read_work(cut), true, at("20:05:00")) &&
              !steam_check::in_hand(Work(), true, at("20:05:00")), "one that ended or was cut off is asked for anew");
    steam_check::Waiting goes_on;
    End end = End::NotYet;
    double t = 0;
    for (long long now = at("20:01:15"); end == End::NotYet && t < 600; now += 2, t += 2) {
        const Work work = read_work(until(away, now));
        end = goes_on.look({t, check_since(work, queued.check_asked), Line::Online, work.steam_start, true}).end;
    }
    check(end == End::Done && t >= 95 && t <= 105, "and it's waited for until it ends");

    // A real check, and one on a drive forty times slower.
    seen = play(at("19:50:11"), 600, [&](long long now) { return until(whole, now); }, online);
    check(seen.end == End::Done && seen.after >= 71 && seen.after <= 74 && seen.shown.size() == 1, "the real check of 72 seconds: waited for, then done");
    for (const std::function<Line(long long)>& of : std::vector<std::function<Line(long long)>>{online, unknown}) {
        seen = play(at("19:50:11"), 3600, [&](long long now) { return until(whole, at("19:50:11") + (now - at("19:50:11")) / 40); }, of);
        check(seen.end == End::Done && seen.after >= 2800 && seen.shown.size() == 1, "the same check on a very slow drive, 48 minutes: never interrupted");
    }
    seen = play(at("19:50:11"), 3600, [&](long long now) { return until(whole, at("19:50:11") + (now - at("19:50:11")) / 40); }, offline);
    check(seen.end == End::Done, "not even when Steam loses its connection meanwhile");

    // 3. Steam closed at 20:04:47, in the middle of its check.
    seen = play(at("20:04:27"), 600, [&](long long now) { return until(cut, now); }, online, [&](long long now) { return now < at("20:04:49"); });
    check(seen.end == End::Unfinished && seen.after <= 24, "Steam closed in the middle: \"hadn't finished\", at once, not \"checked\"");
    seen = play(at("20:04:27"), 600, [&](long long now) { return until(cut, std::min(now, at("20:04:46"))); }, online, [&](long long now) { return now < at("20:04:49"); });
    check(seen.end == End::Unfinished && seen.after <= 30, "Steam crashed and wrote nothing: the same");
    seen = play(at("20:04:27"), 600, [&](long long now) { return until(cut, std::min(now, at("20:04:46"))) + (now > at("20:04:55") ? "[2026-12-28 20:04:55] Loaded 13 apps from install folder \"x\".\n" : ""); }, online);
    check(seen.end == End::Unfinished, "Steam opened itself again: the same");
    std::string no_line = whole;
    no_line.replace(no_line.find("(result No Error"), 16, "(result No connection to content servers");
    seen = play(at("19:50:11"), 600, [&](long long now) { return until(no_line, now); }, online);
    check(seen.end == End::Unfinished, "Steam couldn't fetch what it wanted to repair: not finished either");

    // Paused during its check, then resumed.
    std::string held = until(cut, at("20:04:46")) + "[2026-12-28 20:04:47] AppID 4465480 update canceled : Disabled (Suspended)\n"
                       "[2026-12-28 20:04:47] AppID 4465480 state changed : Fully Installed,Update Queued, (Suspended)\n"
                       "[2026-12-28 20:04:47] AppID 4465480 scheduler finished : staying in schedule (result Suspended, state 0xc) \n"
                       "[2026-12-28 20:10:00] AppID 4465480 state changed : Fully Installed,Update Queued,Update Running,\n"
                       "[2026-12-28 20:11:00] AppID 4465480 scheduler finished : removed from schedule (result No Error, state 0xc) \n";
    seen = play(at("20:04:27"), 3600, [&](long long now) { return until(held, now); }, online);
    check(seen.end == End::Done && seen.shown == std::vector<Shown>({Shown::Checking, Shown::Paused, Shown::Checking}), "paused in its check: said so, waited for, and done after Resume");

    // Steam was closed: ours opens it, and it takes 50 seconds to be ready.
    seen = play(at("20:04:27"), 600, [&](long long now) {
        return now < at("20:05:17") ? std::string() : "[2026-12-28 20:05:17] Loaded 13 apps from install folder \"x\".\n" + (now < at("20:06:00") ? std::string() :
            "[2026-12-28 20:06:00] Start validating appID 4465480 on BuildID 1\n[2026-12-28 20:06:01] AppID 4465480 state changed : Fully Installed,Update Queued,Update Running,\n"
            "[2026-12-28 20:07:00] AppID 4465480 scheduler finished : removed from schedule (result No Error, state 0xc)\n");
    }, online, [&](long long now) { return now > at("20:04:40"); });
    check(seen.end == End::Done, "a Steam that is slow to start gets its minute from then on");

    // 4. The reviewer's timings: Steam was closed, and needs that long until it is ready. Real words, made-up times.
    const auto clock = [](long long when) {
        char out[40];
        const std::time_t t = static_cast<std::time_t>(when);
        std::strftime(out, sizeof out, "[%Y-%m-%d %H:%M:%S] ", std::localtime(&t));
        return std::string(out);
    };
    const long long pressed = at("20:10:00"), program = pressed + 3;
    const std::string before = until(cut, at("20:05:22"));  // Steam's last start, and all it did then
    const auto slow = [&](int ready, int length) {
        return [=](long long now) {
            const long long r = pressed + ready;
            std::string out = before;
            if (now >= r) out += clock(r) + "Loaded 13 apps from install folder \"x\".\n";
            if (now >= r + 2) out += clock(r + 2) + "Start validating appID 4465480 on BuildID 1\n" + clock(r + 2) + "AppID 4465480 state changed : Fully Installed,Update Queued,Update Running,\n";
            if (now >= r + 2 + length) out += clock(r + 2 + length) + "AppID 4465480 scheduler finished : removed from schedule (result No Error, state 0xc) \n";
            return out;
        };
    };
    const auto there = [&](long long now) { return now >= program; };
    for (const int ready : {58, 75, 150, 400}) {
        const auto on_then = [&](long long now) { return now >= pressed + ready + 1 ? Line::Online : Line::Offline; };
        seen = play(pressed, 1200, slow(ready, 72), on_then, there, program);
        const std::string name = "Steam needs " + std::to_string(ready) + " seconds to open: said so, waited for, then checked. Never \"offline\"";
        check(seen.end == End::Done && seen.after >= ready + 74 && seen.after <= ready + 78 && std::count(seen.shown.begin(), seen.shown.end(), Shown::Opening) == 1 &&
                  seen.shown.back() == Shown::Checking, name.c_str());
    }
    seen = play(pressed, 1200, [&](long long now) { return before + (now >= pressed + 150 ? clock(pressed + 150) + "Loaded 13 apps from install folder \"x\".\n" : ""); }, offline, there, program);
    check(seen.end == End::Offline && seen.after >= 210 && seen.after <= 216, "it opens after 150 seconds and is offline: known a minute after that");
    seen = play(pressed, 1200, [&](long long) { return before; }, offline, there, program);
    check(seen.end == End::Offline && seen.after >= 660 && seen.after <= 670, "it stays at its sign-in window: about eleven minutes, then signed out");
    seen = play(pressed, 1200, [&](long long) { return before; }, offline, [](long long) { return false; });
    check(seen.end == End::NotChecked && seen.after <= 62, "it doesn't open at all: a minute, and nothing about offline");
    seen = play(pressed, 1200, [&](long long) { return before; }, offline);
    check(seen.end == End::Offline && seen.after <= 62, "Windows doesn't say since when it runs: a minute, as before");
    // Check files pressed again while it opens.
    const auto again = [&](int after, int ready, bool is_there) {
        const long long now = pressed + after;
        const Work work = read_work(slow(ready, 72)(now), is_there ? program : 0);
        return steam_check::in_hand(work, is_there, now, is_there ? program : 0) || steam_check::asked_already(pressed, work, is_there, is_there ? program : 0, now);
    };
    check(again(2, 150, false) && again(30, 150, true) && again(75, 150, true) && again(149, 150, true) && again(151, 150, true) && again(170, 150, true),
          "pressed again while Steam opens: not asked a second time");
    check(!again(150 + 100, 150, true) && !steam_check::asked_already(0, Work(), true, program, pressed + 5) && !again(700, 5000, true) && !again(60, 5000, false),
          "pressed again after its check, or when Steam never came: asked anew");
    check(!steam_check::in_hand(read_work(until(cut, at("20:04:46")), at("20:05:22")), true, at("20:05:22"), at("20:05:22")), "a check from before Steam was opened anew isn't in hand");

    // 5. Work still to follow: the lines are the real ones of 21 December, with CS:GO's number.
    const std::string follow = lines_of("no error, but work still to follow (other game's number changed).txt");
    const long long f = line_time(follow);
    seen = play(f, 600, [&](long long now) { return until(follow, now); }, online);
    check(seen.end == End::Done && seen.after >= 143, "the whole check is waited for, 144 seconds, not only its first part of 133");
    const std::string stays = follow.substr(0, follow.find('\n', follow.find("staying in schedule")) + 1);
    check(read_work(stays).check == Check::Waiting && read_work(follow).check == Check::Over, "\"No Error\" with \"staying in schedule\": not finished, \"removed from schedule\" is");
    seen = play(f, 600, [&](long long now) { return until(stays, now); }, online);
    check(seen.end != End::Done, "and if nothing more came, it would never be called checked");

    // 6. "Loaded ... apps" in the middle of a check, from the Steam that is running all the time.
    const auto loaded_again = [&](long long now) {
        const std::string text = until(whole, now), more = "[2026-12-28 19:50:40] Loaded 13 apps from install folder \"x\".\n";
        const size_t cut_at = until(whole, at("19:50:40")).size();
        return now < at("19:50:40") ? text : text.substr(0, cut_at) + more + text.substr(cut_at);
    };
    const std::string began = "[2026-12-28 19:39:37] Loaded 13 apps from install folder \"x\".\n";
    seen = play(at("19:50:11"), 600, [&](long long now) { return began + loaded_again(now); }, online, [](long long) { return true; }, at("19:39:36"));
    check(seen.end == End::Done && seen.after >= 71, "a \"Loaded\" line in the middle of a check: it goes on, and is done");
    seen = play(at("19:50:11"), 600, [&](long long now) { return began + loaded_again(now); }, online, [](long long) { return true; }, at("19:50:39"));
    check(seen.end == End::Unfinished, "the same line from a Steam that really was started anew: cut off");
    std::printf(failed ? "%d WENT WRONG\n" : "ALL GOOD\n", failed);
    return failed ? 1 : 0;
}
