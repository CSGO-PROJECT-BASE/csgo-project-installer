// The first install, step by step: CS:GO from the player's Steam, then our files
// (28 Dec 2026). Called by Controller::install_job.

#include "app.hpp"

#include "csgo_from_steam.hpp"
#include "i18n.hpp"
#include "other_way.hpp"
#include "steam_client.hpp"
#include "steam_settings_copy.hpp"
#include "steam_wait_rules.hpp"
#include "valve_files.hpp"

#include <algorithm>
#include <ctime>

namespace csi {

namespace {

constexpr const char* kSteamSite = "https://store.steampowered.com/about/";

std::string drive_of(const std::string& path)
{
    return lower(path.substr(0, 2));
}

std::string shown_drive(const std::string& path)
{
    std::string drive = drive_of(path);
    if (!drive.empty() && drive[0] >= 'a' && drive[0] <= 'z') {
        drive[0] = static_cast<char>(drive[0] - 'a' + 'A');
    }
    return drive;
}

// The most free room on a drive built into this PC, other than `not_this`.
long long best_other_drive(const std::string& not_this)
{
    long long most = -1;
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        const std::string root = std::string(1, static_cast<char>('A' + i)) + ":\\";
        if ((drives >> i & 1) && drive_of(root) != not_this && GetDriveTypeW(widen(root).c_str()) == DRIVE_FIXED) {
            most = std::max(most, free_bytes(root));
        }
    }
    return most;
}

// Once the wait is over and Steam knows no CS:GO, whatever turns up later is
// the player's own: our note must not claim it.
struct ForgetWhenNothingCame {
    ~ForgetWhenNothingCame()
    {
        try {
            if (!csgo_from_steam::look().state.known) {
                csgo_from_steam::forget_asked();
            }
        } catch (...) {
        }
    }
};

// Fetched by this installer, and our folder is not inside Steam's copy (then
// removing that copy could take ours with it).
bool may_share(const csgo_from_steam::Found& steam, const std::string& dest)
{
    if (steam.folder.empty() || !csgo_from_steam::fetched_by_us(steam)) {
        return false;
    }
    const std::string theirs = lower(absolute_path(steam.folder)) + "\\";
    return (lower(absolute_path(dest)) + "\\").compare(0, theirs.size(), theirs) != 0;
}

}  // namespace

// Enough room, on our drive and on Steam's? Stops with plain numbers if not.
steam_game::Room Controller::check_steam_room(const csgo_from_steam::Found& steam, const std::string& dest,
                                             const std::vector<FileEntry>& todo)
{
    steam_game::Need need;
    for (const FileEntry& entry : todo) {
        need.to_write += entry.size;
        if (entry.valve && entry.made_from.empty() && steam_game::may_be_shared(entry.path, entry.size)) {
            need.shareable += entry.size;
        }
    }
    need.steam_ready = steam.state.ready;
    need.ours = may_share(steam, dest);
    // Before Steam has it: will it count as fetched by us? Not when anything
    // of an older CS:GO is still there, and then both copies need their room.
    const bool will_be_ours = need.ours || (!steam.state.known && !steam.traces);
    need.can_share = drive_filesystem(dest) == "NTFS" && will_be_ours;
    need.same_drive = steam.state.ready && drive_of(steam.folder) == drive_of(dest);
    need.free_here = free_bytes(dest);
    for (const std::string& place : steam.places) {
        if (drive_of(place) != drive_of(dest)) {
            need.free_other = std::max(need.free_other, free_bytes(place));
        }
    }
    if (!steam.steam) {
        // Steam itself comes first, and the player says where it goes.
        need.free_other = best_other_drive(drive_of(dest));
    }
    // What Steam has loaded already takes its room now, not later.
    if (steam.state.known && !steam.state.ready) {
        const long long there = std::max(0LL, steam.state.done);
        long long& room_there = drive_of(steam.folder) == drive_of(dest) ? need.free_here : need.free_other;
        if (room_there >= 0) {
            room_there += there;
        }
    }
    const steam_game::Room room = steam_game::room(need);
    if (room.enough || need.free_here < 0) {
        return room;
    }
    const auto size = [](long long bytes) { return human_size(static_cast<double>(std::max(0LL, bytes))); };
    InstallError error(InstallError::Disk, "Not enough free disk space to install. Free: " + size(need.free_here) + ". Needed: " +
                                               (need.steam_ready ? size(room.here_two)
                                                                 : size(room.here_one) + " with Steam on the same drive, or " + size(room.here_two) +
                                                                       " and " + size(steam_game::kSteamSize + steam_game::kSpare) + " on Steam's drive") + ".");
    error.plain = need.steam_ready
                      ? tr("steam.room_ready", {shown_drive(dest), size(room.here_two), size(need.free_here)})
                      : tr("steam.room", {shown_drive(dest), size(room.here_one), size(need.free_here), size(room.here_two),
                                          size(steam_game::kSteamSize + steam_game::kSpare)});
    throw error;
}

// Waits until Steam has CS:GO, telling the player what to press. What to do
// when is decided in steam_wait_rules.hpp; all else goes on by itself. Closing
// or pausing ends it, and the next run goes on from what Steam has by then.
// `checking`: Steam was asked to check its copy, so it has the game already.
std::string Controller::wait_for_steam(Context& ctx, double base, double span, const std::string& drive, bool checking)
{
    using steam_wait::Shown;
    const steam_settings::Say line = [this](const std::string& text) { log(text); };
    steam_wait::Waiting waiting(checking);
    const ForgetWhenNothingCame forget;
    unsigned offered = 0;
    set_stage("Waiting for CS:GO in Steam");
    while (true) {
        ctx.check_cancel();
        const int said = offered != 0 ? answer_to(offered) : 0;
        if (said == other_way::SteamAgain) {
            log("The player asked for Steam to be opened again.");
            waiting = steam_wait::Waiting(checking);
        } else if (said != 0) {
            waiting.ask_later(now_seconds());  // so nobody is ever left without a way on
        }
        const csgo_from_steam::Found found = csgo_from_steam::look();
        steam_client::Logs logs;
        steam_wait::Look look;
        look.now = now_seconds();
        look.steam = found.steam;
        look.state = found.state;
        if (found.steam && !found.state.ready) {
            look.running = steam_client::running();
            look.signed_in = steam_client::signed_in();
            look.library = steam_client::library_stamp(found.steam_folder);
            logs = steam_client::logs(found.steam_folder);
            look.queued = logs.work.queued;
            look.paused = logs.work.paused;
            look.counts_as_installed = !found.state.known && steam_log::counts_as_installed(logs.runs, logs.work);
        }
        const steam_wait::Next next = waiting.look(look);
        // The player's settings are safe first, or Steam is not asked at all.
        if (next.ask && !steam_settings::keep_before_asking(line)) {
            InstallError error(InstallError::FromSteam, "Steam was not asked, as the game's settings could not be made safe first.");
            error.plain = tr("steam.settings_unsafe");
            throw error;
        }
        const auto say = [&](const char* title, const std::string& detail) {
            if (next.changed) {
                set_status(tr(title), Tone::Normal, &detail);
                set_busy(true);
            }
        };
        switch (next.show) {
        case Shown::Ready:
            set_busy(false);
            set_progress(base + span);
            log("CS:GO in Steam: " + found.folder);
            steam_settings::put_back_now(line);
            return found.folder;
        case Shown::GetSteam:
            say("steam.get", tr("steam.get_detail"));
            break;
        case Shown::OpenSteam:
            say("steam.open", tr("steam.open_detail"));
            break;
        case Shown::OpenItYourself:
            say("steam.closed", tr("steam.closed_detail"));
            break;
        case Shown::Ask:
            say("steam.ask", tr("steam.ask_detail") + (drive.empty() ? std::string() : " " + tr("steam.ask_drive", {drive})));
            break;
        case Shown::OpenAgain:
            say("steam.restart", tr("steam.restart_detail"));
            if (next.changed) {
                log("Steam counts CS:GO as installed because the game ran, though it has no copy. It has to be opened again.");
            }
            break;
        case Shown::AddToLibrary:
            say("steam.add", tr("steam.add_detail"));
            break;
        case Shown::Queued:
            say("steam.queued", tr("steam.queued_detail"));
            break;
        case Shown::Paused:
            say("steam.paused", tr("steam.paused_detail"));
            if (next.changed) {
                set_busy(false);
                log("Steam has paused the download.");
            }
            break;
        case Shown::Loading: {
            say("steam.loading", tr("steam.minimise"));
            // Steam writes down how much it has only when it stops (real test,
            // 28 Dec 2026), so no amount is claimed here: the size, and its speed.
            std::string detail;
            const std::string dot = "  \xC2\xB7  ";
            if (found.state.total > 0) {
                detail = human_size(static_cast<double>(found.state.total)) + dot;
            }
            if (logs.work.speed > 0 && static_cast<long long>(std::time(nullptr)) - logs.work.speed_at < 150) {
                detail += human_size(logs.work.speed * 1000 * 1000 / 8) + "/s" + dot;
            }
            set_detail(detail + tr("steam.minimise"));
            break;
        }
        case Shown::Checking:
            say("steam.checking", tr("steam.checking_detail"));
            break;
        case Shown::Nothing:
            break;
        }
        if (next.open_site) {
            open_url_as_player(kSteamSite);
        }
        if (next.open_steam) {
            steam_client::open(found.steam_folder);
        }
        if (next.ask) {
            csgo_from_steam::note_asked(found);
            csgo_from_steam::ask_steam_to_install();
        }
        if (next.open_shop) {
            // Its window did not come, or CS:GO is not in the player's library yet.
            log("No install window in Steam: opened CS:GO's page there.");
            csgo_from_steam::show_in_steam();
        }
        if (next.offer_other) {
            offered = offer_other_way();
        }
        touch();
        for (int i = 0; i < 20; ++i) {
            ctx.check_cancel();
            Sleep(100);
        }
    }
}

// Steam's note about the game says "installed" all through a check of its
// copy; only its log says that it is checking. When to stop waiting, and what
// that means, is decided in steam_check_rules.hpp.
steam_check::End Controller::wait_for_steam_check(Context& ctx, const std::string& app)
{
    using steam_check::End;
    if (app != steam_game::kCsgo) {
        return End::NotChecked;
    }
    const std::string folder = csgo_from_steam::look().steam_folder;
    long long asked = static_cast<long long>(std::time(nullptr));
    const steam_log::Work before = steam_client::logs(folder).work;
    const bool open = steam_client::running();
    const long long opened = steam_client::opened(), last = csgo_from_steam::check_asked_at();
    if (steam_check::in_hand(before, open, asked, opened)) {
        log("Steam has a check of its copy in hand already.");
        asked = before.check_asked;
    } else if (steam_check::asked_already(last, before, open, opened, asked)) {
        log("Steam was asked for a check already and is still opening.");
        asked = last;
    } else {
        log("Asked Steam to check its CS:GO.");
        csgo_from_steam::ask_steam_to_check(app);
    }
    steam_check::Waiting waiting;
    steam_check::Next next;
    steam_check::Shown shown = steam_check::Shown::Checking;
    while (next.end == End::NotYet) {
        for (int i = 0; i < 20; ++i) {
            ctx.check_cancel();
            Sleep(100);
        }
        touch();
        const steam_log::Work work = steam_client::logs(folder).work;
        steam_check::Look look;
        look.now = now_seconds();
        look.check = steam_log::check_since(work, asked);
        look.running = steam_client::running();
        look.steam_start = work.steam_start;
        look.opening = steam_check::opening(look.running, steam_client::opened(), work.steam_start, static_cast<long long>(std::time(nullptr)));
        if (look.check != steam_log::Check::Going && look.check != steam_log::Check::Over) {
            look.line = steam_client::line(folder);
        }
        next = waiting.look(look);
        if (next.end == End::NotYet && next.show != shown) {
            shown = next.show;
            const char* title = shown == steam_check::Shown::Paused ? "steam.paused" : shown == steam_check::Shown::Queued ? "steam.queued"
                                : shown == steam_check::Shown::Opening ? "steam.open" : "steam.checking";
            const std::string detail = tr((std::string(title) + "_detail").c_str());
            set_status(tr(title), Tone::Normal, &detail);
        }
    }
    log(next.end == End::Done      ? "Steam has checked its copy."
        : next.end == End::Offline ? "Steam is offline or signed out, so it did not check its copy."
        : next.end == End::Unfinished ? "Steam did not finish checking its copy."
                                      : "Steam did not begin to check its copy.");
    return next.end;
}

// Copies the game from the player's own Steam copy, so it does not have to be
// downloaded.
long long Controller::install_from_steam(Context& ctx, const std::string& dest, double base, double span,
                                         FileCheckCache& known)
{
    const double wait_span = span * 0.45;
    const double copy_span = span * 0.35;
    const double ours_span = span - wait_span - copy_span;
    set_stage("Loading the update list");
    const Manifest release = fetch_manifest(ctx);
    const std::vector<FileEntry> entries = manifest_files(release);
    long long all = 0;
    for (const FileEntry& entry : entries) {
        all += entry.size;
    }
    // What an earlier run already put there stays.
    set_stage("Checking what is already there");
    const std::vector<FileEntry> all_missing = find_stale_files(ctx, dest, entries, nullptr, &known);
    const valve_files::Split todo = valve_files::split(all_missing);
    save_file_check(dest, known);

    set_stage("Checking free space");
    bool ours = false;  // this installer had Steam fetch it
    steam_game::Room room;
    if (!todo.valve.empty()) {
        room = check_steam_room(csgo_from_steam::look(), dest, all_missing);
    }  // else only our files are missing: apply_files looks at the room itself

    // An install cut short from here on reads as "not installed" next time.
    remove_file(join_path(dest, kLocalManifestName));
    if (!todo.valve.empty()) {
        wait_for_steam(ctx, base, wait_span, room.one_drive ? shown_drive(dest) : std::string());
        const csgo_from_steam::Found found = csgo_from_steam::look();
        ours = may_share(found, dest);
        const bool share = ours && drive_of(found.folder) == drive_of(dest);
        // Steam may have put it on another drive than hoped.
        check_steam_room(found, dest, all_missing);
        set_step(StepDownload, StepState::Done);
        set_step(StepUnpack, StepState::Active);
        set_stage("Copying CS:GO from Steam's folder");
        const std::string empty;
        set_status(tr("steam.copying"), Tone::Normal, &empty);
        double last = 0;
        const std::vector<FileEntry> left = take_valve_files(ctx, found, todo.valve, dest, known, share, [&](long long done, long long total) {
            const double now = now_seconds();
            if (now - last < 0.25 && done < total) {
                return;
            }
            last = now;
            touch();
            set_progress(base + wait_span + copy_span * static_cast<double>(done) / static_cast<double>(total));
            set_detail(tr("progress.of", {human_size(static_cast<double>(done)), human_size(static_cast<double>(total))}));
        });
        // Missing or changed in Steam's copy too: Steam puts it right, or it stops here.
        bring_valve_files(ctx, release, left, dest, known, false);
    } else {
        // An earlier run took all of CS:GO already; its uninstall is still open.
        const csgo_from_steam::Found found = csgo_from_steam::look();
        ours = found.state.ready && may_share(found, dest);
        set_step(StepDownload, StepState::Done);
        set_step(StepUnpack, StepState::Active);
    }

    if (!todo.ours.empty()) {
        set_stage("Downloading our files");
        const std::string empty;
        set_busy(false);
        set_status(tr_count("status.downloading_newer", static_cast<long long>(todo.ours.size())), Tone::Normal, &empty);
        SpeedEstimator speed;
        double last = 0;
        touch();
        // Says so in the window when nothing arrives for a while.
        struct Watched {
            Controller& self;
            explicit Watched(Controller& c) : self(c) { set(true); }
            ~Watched() { set(false); }
            void set(bool on)
            {
                std::lock_guard<std::mutex> lock(self.mutex_);
                self.watching_download_ = on;
            }
        } const watched(*this);
        apply_files(ctx, todo.ours, dest, [&](long long done, long long total, int files, int count) {
            speed.update(done);
            touch();
            const double now = now_seconds();
            if (now - last < 0.25 && files < count) {
                return;
            }
            last = now;
            set_progress(base + wait_span + copy_span + ours_span * static_cast<double>(done) / static_cast<double>(std::max(1LL, total)));
            std::string text = tr("progress.of", {human_size(static_cast<double>(done)), human_size(static_cast<double>(total))});
            if (speed.speed() > 0) {
                text += "  \xC2\xB7  " + human_size(speed.speed()) + "/s";
            }
            set_detail(text);
        }, &known);
        save_file_check(dest, known);
    }
    if (ours) {
        offer_to_remove_steams_copy();
    }
    return all;
}

}  // namespace csi
