// Checks for reading Steam's own notes about its games (28 Dec 2026).
#include "../src/steam_game_rules.hpp"

#include <cstdio>

using namespace csi::steam_game;

static int failed = 0;
static void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failed += ok ? 0 : 1;
}

static std::string game(const char* app, const char* flags, const char* folder, const std::string& extra = std::string())
{
    return std::string("\"AppState\"\n{\n\t\"appid\"\t\t\"") + app + "\"\n\t\"StateFlags\"\t\t\"" + flags + "\"\n\t\"installdir\"\t\t\"" + folder +
           "\"\n\t\"BytesToDownload\"\t\t\"1000\"\n\t\"BytesDownloaded\"\t\t\"250\"\n" + extra + "}\n";
}

int main()
{
    const auto places = libraries("\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t\t\"apps\"\n\t\t{\n\t\t\t\"730\"\t\t\"1\"\n\t\t}\n\t}\n"
                                  "\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\Игры\"\n\t}\n}\n");
    check(places.size() == 2 && places[0] == "C:\\Program Files (x86)\\Steam" && places[1] == "D:\\Игры", "two libraries, one in Russian");
    check(libraries("\"LibraryFolders\"\n{\n\t\"1\"\t\t\"E:\\\\Steam\"\n}\n").size() == 1, "the old shape");
    const auto done = read_game(game(kCsgo, "4", "csgo legacy"), kCsgo);
    check(done.known && done.ready && done.folder == "csgo legacy", "finished");
    check(read_game(game(kCsgo, "6", "csgo legacy"), kCsgo).ready, "finished, an update is waiting");
    const auto going = read_game(game(kCsgo, "1026", "csgo legacy"), kCsgo);
    check(going.known && !going.ready && going.done == 250 && going.total == 1000, "on its way");
    check(!read_game(game(kCsgo, "516", "csgo legacy"), kCsgo).ready, "a paused update is not finished");
    check(!read_game(game(kCs2, "4", "Counter-Strike Global Offensive"), kCs2).known, "CS2 is not CS:GO");
    check(read_game(game(kCs2, "4", "Counter-Strike Global Offensive", "\t\"UserConfig\"\n\t{\n\t\t\"BetaKey\"\t\t\"csgo_legacy\"\n\t}\n"), kCs2).ready,
          "CS2's entry on the CS:GO branch is");
    for (const char* bad : {"..", "..\\\\..\\\\Windows", "a/b", "C:", ""}) {
        check(!read_game(game(kCsgo, "4", bad), kCsgo).known, "a folder name that leads elsewhere is refused");
    }
    check(!read_game("", kCsgo).known && !read_game("\"AppState\" { \"appid\" \"44", kCsgo).known && read_values("}}}{{\"").empty(), "broken files");
    check(may_be_shared("csgo/pak01_001.vpk", kShareFrom) && !may_be_shared("bin/engine.dll", kShareFrom * 9) &&
              !may_be_shared("CSGO.EXE", kShareFrom * 9) && !may_be_shared("a.vpk", kShareFrom - 1),
          "programs and small files are never shared");
    AskSteam ask;
    check(!ask.look(false, false) && !ask.look(false, false) && ask.look(false, false), "asks after three looks");
    check(!ask.look(true, true) && !ask.look(false, false) && !ask.look(true, false) && !ask.look(false, false) && !ask.look(false, false),
          "not for one unreadable look during a download");
    check(!read_game("\"AppState\" { \"appid\" \"4465480\" \"StateFlags\" \"4194308\" \"installdir\" \"csgo legacy\" }", kCsgo).ready,
          "not ready while Steam puts files in place");

    // While Steam checks its copy: ten minutes without a size, and never asked again.
    const auto checking = read_game("\"AppState\" { \"appid\" \"4465480\" \"StateFlags\" \"131364\" \"installdir\" \"csgo legacy\" }", kCsgo);
    check(checking.known && !checking.ready && checking.working && checking.total == 0, "Steam is checking, and names no size");
    AskSteam quiet;
    bool asked = false, offered = false;
    for (int i = 0; i < 300; ++i) {
        asked = asked || quiet.look(checking.known, steam_is_at_it(checking, false));
        offered = offered || !steam_is_at_it(checking, false);
    }
    check(!asked && !offered, "no install window and no other way offered while it works");
    Progress waiting = checking;
    waiting.working = false;
    for (int i = 0; i < 300; ++i) {
        asked = asked || quiet.look(waiting.known, steam_is_at_it(waiting, true));
        offered = offered || !steam_is_at_it(waiting, true);
    }
    check(!asked && !offered, "nor while the check we asked for waits its turn");
    for (int i = 0; i < 20; ++i) asked = asked || quiet.look(waiting.known, steam_is_at_it(waiting, false));
    check(asked && !steam_is_at_it(Progress(), true), "but still when Steam does nothing, or no longer has it");

    // Room, in GB as on the 2.4.6 release: 41.5 in all, 32.6 of it shareable.
    const long long GB = 1000LL * 1000 * 1000;
    Need need;
    need.to_write = 415 * GB / 10;
    need.shareable = 326 * GB / 10;
    need.can_share = true;
    need.free_here = 46 * GB;
    check(room(need).enough && room(need).one_drive, "46 GB on one drive is enough");
    need.free_here = 44 * GB;
    check(!room(need).enough, "44 GB is not, with no other drive");
    need.free_other = 40 * GB;
    check(room(need).enough && !room(need).one_drive, "but it is with Steam on another drive");
    need.free_here = 40 * GB;
    check(!room(need).enough, "40 GB is never enough");
    need.free_here = 46 * GB;
    need.can_share = false;
    need.free_other = -1;
    check(!room(need).enough, "a drive that cannot share needs room for both");
    need.can_share = need.steam_ready = need.same_drive = true;
    need.free_here = 12 * GB;
    check(!room(need).enough, "the player's own CS:GO is copied whole");
    need.ours = true;
    check(room(need).enough, "the one fetched for us takes little more");
    check(asked_by_us(1000, 1000) && asked_by_us(1000, 1000 + 2 * 86400), "asked by us");
    check(!asked_by_us(0, 1000) && !asked_by_us(1000, 1000 + 4 * 86400) && !asked_by_us(2000, 1000), "no note, an old one, a wrong clock: the player's");
    std::printf(failed ? "%d WENT WRONG\n" : "ALL GOOD\n", failed);
    return failed ? 1 : 0;
}
