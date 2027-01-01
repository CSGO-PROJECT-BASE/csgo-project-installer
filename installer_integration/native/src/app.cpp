// What the installer does, step by step: install, update, repair, move and
// uninstall. The window (ui.cpp) starts these steps and shows how far they
// are.

#include "app.hpp"

#include "csgo_from_steam.hpp"
#include "steam_settings_copy.hpp"
#include "steam_game_rules.hpp"
#include "valve_files.hpp"
#include "game_rewrites.hpp"

#include "i18n.hpp"
#include "net.hpp"

#include <algorithm>
#include <memory>
#include <functional>
#include <thread>

namespace csi {

namespace {

std::string install_title() { return tr("title.installer"); }
std::string update_title() { return tr("title.updater"); }
std::string uninstall_title() { return tr("title.uninstaller"); }

std::string drive_of(const std::string& path)
{
    const std::string abs = absolute_path(path);
    return abs.size() >= 2 && abs[1] == ':' ? abs.substr(0, 2) : std::string();
}

// A length of time for the player, in their language ("4 min 12 s").
std::string player_duration(double seconds)
{
    if (seconds < 0) {
        return "...";
    }
    const long long total = static_cast<long long>(seconds + 0.5);
    const long long hours = total / 3600, minutes = (total % 3600) / 60, secs = total % 60;
    if (hours > 0) {
        return tr("time.hours", {std::to_string(hours), std::to_string(minutes)});
    }
    if (minutes > 0) {
        return tr("time.minutes", {std::to_string(minutes), std::to_string(secs)});
    }
    return tr("time.seconds", {std::to_string(secs)});
}

// The message shown when a job stops: what happened and up to three things
// to try.
std::string failure_message(const std::string& summary, const std::vector<std::string>& fix)
{
    std::string message = summary;
    if (!fix.empty()) {
        message += "\n\n" + tr("failure.what_to_try");
        for (size_t i = 0; i < fix.size() && i < 3; ++i) {
            message += "\n  \xE2\x80\xA2  " + fix[i];
        }
    }
    return message;
}

// These read the disk, so they run before the lock is taken: a sleeping USB
// drive or a network folder must not freeze the window.
Mode probe_mode(const std::string& path)
{
    if (path.empty()) {
        return Mode::Install;
    }
    // A record of what is installed: the last install or update finished.
    Manifest local;
    if (load_local_manifest(path, local)) {
        return Mode::Update;
    }
    // The last install stopped before its end (the record is removed first), and
    // install mode carries on from what is there.
    if (has_unfinished_install(path)) {
        return Mode::Install;
    }
    // The launcher but no record: the last step did not finish. The files
    // are checked and fixed, not downloaded again.
    return file_exists(join_path(path, kLauncherExe)) ? Mode::Update : Mode::Install;
}

// Where an install into `chosen` really goes. A typed folder that already
// holds other things (D:\\Games, say) gets a "CS:GO Project" folder
// inside it, as Browse does, so the game never mixes with other files and
// uninstalling can remove it cleanly.
std::string install_destination(const std::string& chosen)
{
    std::string dest = normalise_install_dir(chosen);
    if (!dest.empty() && dir_exists(dest) && !looks_like_install(dest) &&
        lower(file_name(dest)) != lower(kInstallFolderName)) {
        bool empty = true;
        WIN32_FIND_DATAW data;
        HANDLE find = FindFirstFileW(widen(join_path(dest, "*")).c_str(), &data);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring name = data.cFileName;
                if (name != L"." && name != L".." && name != widen(kStagingName)) {
                    empty = false;
                }
            } while (empty && FindNextFileW(find, &data));
            FindClose(find);
        }
        if (!empty) {
            dest = join_path(dest, kInstallFolderName);
        }
    }
    return dest;
}

struct FolderInfo {
    Mode mode = Mode::Install;
    std::string note;
    bool warn = false;
    bool has_pending = false;
};

// Looks at a folder: what is installed there and how much room there is.
FolderInfo probe_folder(const std::string& path)
{
    FolderInfo info;
    info.mode = probe_mode(path);
    if (path.empty()) {
        return info;
    }
    info.has_pending = has_unfinished_install(path);
    const long long free = free_bytes(path);
    if (free < 0) {
        return info;
    }
    const std::string drive = drive_of(path);
    const std::string where = drive.empty() ? tr("drive.this") : drive;
    if (drive_filesystem(path) == "FAT32") {
        info.note = tr("drive.fat32", {where});
        info.warn = true;
        return info;
    }
    info.note = tr("drive.free", {where, human_size(static_cast<double>(free))});
    if (info.mode == Mode::Install && !looks_like_install(path) && !info.has_pending) {
        // Our folder at least; Steam's copy of CS:GO may lie on another drive.
        // The exact count comes before anything is fetched (check_steam_room).
        if (free < steam_game::kWholeGame) {
            info.note = tr("drive.too_small", {where, human_size(static_cast<double>(free)),
                                               human_size(static_cast<double>(steam_game::kWholeGame))});
            info.warn = true;
        } else {
            info.note += " " + tr("drive.needs", {human_size(static_cast<double>(steam_game::kWholeGame))});
        }
    }
    return info;
}

}  // namespace

Controller::Controller()
{
    net_init(std::string(kAppName) + " Installer/" + kInstallerVersion);
    // The copy kept in the game folder (started from Apps and features, say)
    // opens on its own install; otherwise the folder used last time.
    std::string path;
    const std::string own = exe_dir();
    if (lower(file_name(exe_path())) == lower(kInstallerCopyName) && looks_like_install(own)) {
        path = own;
        started_from_install_ = true;
    }
    if (path.empty()) {
        path = saved_install_dir();
    }
    if (path.empty()) {
        path = default_install_dir();
    }
    view_.path = path;
    last_path_ = path;
    view_.help_invite = "https://www.example.com";
    view_.speed_limit_mbps = static_cast<int>(std::max(0LL, load_setting("SpeedLimitMbps", 0)));
    net_set_speed_limit(static_cast<long long>(view_.speed_limit_mbps) * 125000);
    const FolderInfo info = probe_folder(path);
    std::lock_guard<std::mutex> lock(mutex_);
    refresh_drive_note(info.note, info.warn);
    detect_mode(info.mode);
    apply_mode();  // may start the update check, so it comes near the end
    if (view_.mode == Mode::Install && info.has_pending) {
        view_.status = tr("carry.status");
        view_.detail = tr("carry.detail");
    }
    // The Discord invite, without holding anything up.
    run([this]() { info_job(); });
    // Settings that Steam changed after an earlier run was closed go back.
    run([this]() { steam_settings::look_at_start([this](const std::string& line) { log(line); }); });
}

void Controller::info_job()
{
    const HelpInfo help = fetch_help_info();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        help_ = help;
        help_known_ = true;
        view_.help_invite = help.invite;
        // A copy that has just replaced an older one never offers to update
        // again: if the release lists a version this build does not call
        // itself, that would go round in circles.
        if (!just_updated_ && !help.installer_version.empty() && !help.installer_urls.empty() &&
            version_newer(help.installer_version, kInstallerVersion)) {
            view_.installer_update = help.installer_version;
        }
        view_.info_ready = true;
        changed();
    }
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void Controller::refresh_folder_note()
{
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = view_.path;
    }
    const FolderInfo info = probe_folder(path);
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.path == path) {
        refresh_drive_note(info.note, info.warn);
    }
}

Controller::~Controller()
{
    cancel_ = true;
    wait_idle();
}

void Controller::wait_idle()
{
    while (running_.load() > 0) {
        Sleep(20);
    }
}

void Controller::run(std::function<void()> job)
{
    ++running_;
    std::thread([this, job]() {
        // Every job deals with InstallError itself. Anything else (out of
        // memory, a thread Windows would not start) used to leave this thread
        // and end the installer on the spot. Now the job stops, the window
        // is given back and the player is told.
        std::string unexpected;
        try {
            job();
        } catch (const std::exception& error) {
            unexpected = error.what();
        } catch (...) {
            unexpected = "unknown error";
        }
        if (!unexpected.empty()) {
            try {
                log("ERROR: unexpected problem: " + unexpected);
                bool was_working = false;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    was_working = view_.working;
                    view_.working = false;
                    view_.busy = false;
                    view_.can_pause = false;
                    view_.installer_downloading = false;
                    view_.primary_enabled = true;
                    watching_download_ = false;
                    if (was_working && !idle_label_.empty()) {
                        view_.primary_label = idle_label_;
                    }
                    if (view_.mode == Mode::Update && !update_checked_) {
                        // An update check that stopped: offer to try again.
                        update_check_failed_ = true;
                        view_.check_failed = true;
                        view_.primary_label = tr("button.try_again");
                    }
                    view_.status = tr("diag.unexpected");
                    view_.status_tone = Tone::Bad;
                    changed();
                }
                pause_requested_ = false;
                if (!closing_) {
                    cancel_ = false;
                }
                if (was_working) {
                    push({Message::Error, install_title(), tr("diag.unexpected"), false});
                }
            } catch (...) {
            }
        }
        --running_;
    }).detach();
}

// ---------------------------------------------------------------------------
// The view
// ---------------------------------------------------------------------------
void Controller::changed()
{
    ++view_.version;
}

View Controller::view() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    View copy = view_;
    // Nothing has arrived for a while: say so, instead of leaving the last
    // speed and time on screen.
    if (view_.working && watching_download_ && last_activity_ > 0 && now_seconds() - last_activity_ > 12) {
        copy.detail = tr("download.quiet");
    }
    return copy;
}

unsigned long long Controller::version() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    // The quiet-connection line changes with time, not with an event.
    const bool quiet = view_.working && watching_download_ && last_activity_ > 0 && now_seconds() - last_activity_ > 12;
    return view_.version * 2 + (quiet ? 1 : 0);
}

std::vector<Message> Controller::take_messages()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Message> out(messages_.begin(), messages_.end());
    messages_.clear();
    return out;
}

void Controller::push(const Message& message)
{
    std::lock_guard<std::mutex> lock(mutex_);
    messages_.push_back(message);
    changed();
}

void Controller::log(const std::string& line)
{
    std::lock_guard<std::mutex> lock(mutex_);
    history_.push_back(line);
    if (history_.size() > 400) {
        history_.erase(history_.begin(), history_.begin() + 100);
    }
    view_.log.push_back(line);
    if (view_.log.size() > 300) {
        view_.log.erase(view_.log.begin(), view_.log.begin() + 50);
    }
    changed();
}

void Controller::set_status(const std::string& text, Tone tone, const std::string* detail)
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.status = text;
    view_.status_tone = tone;
    if (detail) {
        view_.detail = *detail;
    }
    changed();
}

void Controller::set_detail(const std::string& text)
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.detail = text;
    changed();
}

void Controller::set_progress(double value, Tone tone)
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.progress = std::max(0.0, std::min(100.0, value));
    view_.progress_tone = tone;
    changed();
}

void Controller::set_busy(bool on)
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.busy = on;
    changed();
}

void Controller::set_step(Step step, StepState state)
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.steps[step] = state;
    if (state == StepState::Active) {
        active_step_ = step;
    } else if (active_step_ == step) {
        active_step_ = -1;
    }
    changed();
}

void Controller::set_stage(const std::string& stage)
{
    std::lock_guard<std::mutex> lock(mutex_);
    stage_ = stage;
}

std::string Controller::stage() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return stage_;
}

void Controller::touch()
{
    std::lock_guard<std::mutex> lock(mutex_);
    last_activity_ = now_seconds();
}

void Controller::set_working(bool on)
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.working = on;
    view_.primary_enabled = !on;
    if (on) {
        last_activity_ = now_seconds();
        view_.log_open = false;
    }
    changed();
}

// Turns "so many bytes done" into the bar and the words under it.
ProgressFn Controller::progress_for(double base, double span, const std::string& label)
{
    struct State {
        SpeedEstimator speed;
        double last_shown = 0;
        long long last_done = -1;
    };
    auto state = std::make_shared<State>();
    auto guard = std::make_shared<std::mutex>();
    return [this, base, span, label, state, guard](long long done, long long total) {
        std::lock_guard<std::mutex> lock(*guard);
        state->speed.update(done);
        const double now = now_seconds();
        if (done != state->last_done) {
            state->last_done = done;
            touch();
        }
        const bool finished = total > 0 && done >= total;
        if (!finished && now - state->last_shown < 0.25) {
            return;
        }
        state->last_shown = now;
        std::string text = label.empty() ? std::string() : label + "  \xC2\xB7  ";
        if (total > 0) {
            set_progress(base + std::min(1.0, static_cast<double>(done) / total) * span);
            text += tr("progress.of", {human_size(static_cast<double>(done)), human_size(static_cast<double>(total))});
        } else {
            text += human_size(static_cast<double>(done));
        }
        const double speed = state->speed.speed();
        if (speed > 0) {
            text += "  \xC2\xB7  " + human_size(speed) + "/s";
        }
        const double eta = total > 0 ? state->speed.eta(done, total) : -1;
        if (eta >= 0 && !finished) {
            text += "  \xC2\xB7  " + tr("progress.left", {player_duration(eta)});
        }
        if (net_speed_limit() > 0 && !finished) {
            text += "  \xC2\xB7  " + tr("progress.limited", {std::to_string(net_speed_limit() / 125000)});
        }
        set_detail(text);
    };
}

// ---------------------------------------------------------------------------
// Modes
// ---------------------------------------------------------------------------
void Controller::detect_mode(Mode mode)
{
    view_.mode = mode;
    view_.update_ready = false;
    view_.up_to_date = false;
    view_.check_failed = false;
    update_checked_ = false;
    update_check_failed_ = false;
    pending_repair_ = false;
    pending_download_.clear();
    pending_delete_.clear();
    pending_manifest_ = Manifest();
}

void Controller::reset_steps()
{
    for (int i = 0; i < StepCount; ++i) {
        view_.steps[i] = view_.mode == Mode::Update ? (i == StepFinish ? StepState::Waiting : StepState::Skipped)
                                                    : StepState::Waiting;
    }
    view_.progress = 0;
    view_.progress_tone = Tone::Normal;
    view_.busy = false;
    view_.detail.clear();
}

void Controller::apply_install_mode(bool reinstall)
{
    view_.subtitle = tr("subtitle.installer");
    view_.location_note = reinstall ? tr("location.reinstall") : tr("location.install");
    view_.show_update_panel = false;
    view_.show_prereq_option = true;
    view_.show_uninstall = false;
    view_.show_reinstall = false;
    view_.primary_label = reinstall ? tr("button.reinstall") : tr("button.install");
    view_.primary_enabled = true;
    view_.status = reinstall ? tr("status.ready_reinstall") : tr("status.ready_install");
    view_.status_tone = Tone::Normal;
}

void Controller::apply_mode()
{
    // Called with the lock held, or before any other thread exists.
    if (view_.mode == Mode::Update) {
        view_.subtitle = tr("subtitle.updater");
        view_.location_note = tr("location.update");
        view_.show_update_panel = true;
        view_.update_summary = tr("update.checking");
        view_.update_tone = Tone::Quiet;
        // The shortcut choice stays; the Windows parts are already there.
        view_.show_prereq_option = false;
        view_.show_uninstall = true;
        view_.show_reinstall = true;
        view_.primary_label = tr("button.checking");
        view_.primary_enabled = false;
        view_.status = tr("update.checking");
        view_.status_tone = Tone::Normal;
        reset_steps();
        changed();
        start_update_check();
        return;
    }
    apply_install_mode(false);
    reset_steps();
    changed();
}

void Controller::refresh_drive_note(const std::string& note, bool warn)
{
    view_.drive_note = note;
    view_.drive_warn = warn;
    changed();
}

// the box lost focus or Enter was pressed.
void Controller::path_edited(const std::string& raw)
{
    const std::string path = trim(raw);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Only a real change of folder counts. Focus leaving the box is not one.
        if (view_.working || path == last_path_) {
            return;
        }
    }
    const FolderInfo info = probe_folder(path);
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.working) {
        return;
    }
    last_path_ = path;
    view_.path = path;
    view_.finished = false;
    view_.failed = false;
    view_.paused = false;
    const Mode previous = view_.mode;
    detect_mode(info.mode);
    refresh_drive_note(info.note, info.warn);
    if (view_.mode != previous || view_.mode == Mode::Update) {
        apply_mode();
    } else {
        apply_install_mode(false);
        reset_steps();
        changed();
    }
    if (view_.mode == Mode::Install && info.has_pending) {
        view_.status = tr("carry.status");
        view_.detail = tr("carry.detail");
    }
}

// The player chose a folder.
void Controller::folder_chosen(const std::string& folder)
{
    std::string chosen = absolute_path(trim(folder));
    if (chosen.empty()) {
        return;
    }
    // An existing install is used as it is; anywhere else gets its own folder.
    if (!looks_like_install(chosen) && lower(file_name(chosen)) != lower(kInstallFolderName)) {
        chosen = join_path(chosen, kInstallFolderName);
    }
    const FolderInfo info = probe_folder(chosen);
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.working) {
        return;
    }
    last_path_ = chosen;
    view_.path = chosen;
    view_.finished = false;
    view_.failed = false;
    view_.paused = false;
    detect_mode(info.mode);
    refresh_drive_note(info.note, info.warn);
    apply_mode();
    if (view_.mode == Mode::Install && info.has_pending) {
        view_.status = tr("carry.status");
        view_.detail = tr("carry.detail");
    }
}

void Controller::reinstall()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.working) {
        return;
    }
    ++check_generation_;  // a check still running no longer counts
    view_.mode = Mode::Install;
    view_.finished = false;
    update_checked_ = false;
    pending_repair_ = false;
    view_.failed = false;
    view_.paused = false;
    apply_install_mode(true);
    reset_steps();
    changed();
}

void Controller::toggle_log()
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.log_open = !view_.log_open;
    changed();
}

bool Controller::busy() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return view_.working;
}

void Controller::closing()
{
    if (busy()) {
        abandoned_ = true;
    }
    closing_ = true;
    cancel_ = true;
}

void Controller::clear_pause_signal()
{
    // A pause stops a job with the same signal closing uses. Once the job has
    // stopped, the signal is cleared so the next job (an update check after
    // choosing another folder, say) is not stopped by it too.
    if (pause_requested_.exchange(false) && !closing_) {
        cancel_ = false;
    }
}

void Controller::set_start_options(const StartOptions& options)
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.auto_update = options.update && view_.mode == Mode::Update;
    auto_then_play_ = options.then_play;
    just_updated_ = options.just_updated;
    if (just_updated_) {
        view_.installer_update.clear();
    }
    changed();
}

// The player picked another language: every sentence is made again.
void Controller::language_changed()
{
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (view_.working) {
            return;
        }
        path = view_.path;
        last_path_.clear();  // so the same folder counts as a change
        view_.subtitle = view_.mode == Mode::Update ? tr("subtitle.updater") : tr("subtitle.installer");
    }
    // Every sentence on screen is made again in the new language.
    path_edited(path);
}

void Controller::set_speed_limit(int mbps)
{
    mbps = std::max(0, mbps);
    // Megabits a second (as internet plans are sold) to bytes a second.
    net_set_speed_limit(static_cast<long long>(mbps) * 125000);
    save_setting("SpeedLimitMbps", mbps);
    std::lock_guard<std::mutex> lock(mutex_);
    view_.speed_limit_mbps = mbps;
    changed();
}

// Check every file against the newest release and fix any that differ.
void Controller::check_files()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.working || view_.mode != Mode::Update) {
        return;
    }
    ++check_generation_;  // a check still running no longer counts
    const std::string dest = view_.path;
    const bool shortcut = shortcut_;
    view_.working = true;
    view_.finished = false;
    view_.primary_enabled = false;
    view_.log_open = false;
    idle_label_ = view_.primary_label;
    view_.primary_label = tr("button.checking");
    view_.update_ready = false;
    view_.up_to_date = false;
    ++failure_generation_;
    view_.failed = false;
    view_.report_state = ReportState::None;
    view_.report_reference.clear();
    reset_steps();
    last_activity_ = now_seconds();
    changed();
    run([this, dest, shortcut]() { repair_job(dest, shortcut); });
}

// Fetch the newer installer; when ready, view().relaunch_path says what to
// start.
void Controller::update_installer()
{
    HelpInfo help;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (view_.working || view_.installer_update.empty() || view_.installer_downloading) {
            return;
        }
        help = help_;
        // Working keeps every button still; the main button's own label and
        // state are left alone, so an update check finishing meanwhile is not
        // undone afterwards. How far the download has got goes in the detail
        // line, not the main bar (which belongs to the game's files).
        view_.installer_downloading = true;
        view_.working = true;
        view_.status = tr("installer.getting");
        view_.status_tone = Tone::Normal;
        view_.detail.clear();
        changed();
    }
    run([this, help]() {
        auto shown = std::make_shared<double>(0);
        const ProgressFn progress = [this, shown](long long done, long long total) {
            touch();
            const double now = now_seconds();
            if (now - *shown < 0.25 && done < total) {
                return;
            }
            *shown = now;
            set_detail(total > 0 ? tr("progress.of", {human_size(static_cast<double>(done)),
                                                      human_size(static_cast<double>(total))})
                                 : human_size(static_cast<double>(done)));
        };
        std::string path, error;
        const bool ok = download_new_installer(help, progress, &cancel_, path, error);
        std::lock_guard<std::mutex> lock(mutex_);
        view_.installer_downloading = false;
        view_.working = false;
        if (ok) {
            view_.relaunch_path = path;
            view_.status = tr("installer.starting");
            view_.detail.clear();
        } else {
            view_.status = tr("installer.failed");
            view_.status_tone = Tone::Bad;
            view_.detail = tr("installer.failed_detail", {error});
            view_.installer_update.clear();
        }
        changed();
    });
}

bool Controller::play()
{
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = view_.path;
    }
    return open_launcher_as_player(path);
}

void Controller::relaunch_started()
{
    std::lock_guard<std::mutex> lock(mutex_);
    view_.relaunch_path.clear();
    changed();
}

// Pause the first install; the main button then says Resume.
void Controller::pause()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!view_.working || !view_.can_pause) {
        return;
    }
    pause_requested_ = true;
    cancel_ = true;
    view_.can_pause = false;
    view_.status = tr("status.pausing");
    view_.status_tone = Tone::Normal;
    changed();
}

std::string Controller::report_text() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return last_report_;
}

std::string Controller::help_url() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return view_.help_invite;
}

// Help after a failure.
void Controller::send_report()
{
    std::string report, mode, stage_text, summary;
    unsigned generation = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (last_report_.empty() || view_.report_state == ReportState::Sending ||
            view_.report_state == ReportState::Sent) {
            return;
        }
        generation = failure_generation_;
        report = last_report_;
        mode = last_report_mode_;
        stage_text = last_report_stage_;
        summary = last_report_summary_;
        view_.report_state = ReportState::Sending;
        view_.report_error.clear();
        changed();
    }
    run([this, report, mode, stage_text, summary, generation]() {
        HelpInfo help;
        bool known = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            help = help_;
            known = help_known_;
        }
        if (!known) {
            help = fetch_help_info();
        }
        std::string reference, error;
        const bool ok = send_problem_report(help, mode, stage_text, summary, report, reference, error);
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != failure_generation_) {
            return;  // a newer job or failure since: this answer is about an old one
        }
        view_.report_state = ok ? ReportState::Sent : ReportState::Failed;
        view_.report_reference = reference;
        view_.report_error = error;
        changed();
    });
}

std::string Controller::destination() const
{
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = view_.path;
    }
    return install_destination(path);
}

// Programs running from the folder that the next job would change (the launcher
// or the game); the window offers to close them.
std::vector<RunningProgram> Controller::programs_in_the_way() const
{
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (view_.working || view_.finished) {
            return {};
        }
        path = view_.path;
    }
    // Only a folder that holds the game is looked in, so nothing else a
    // player runs from nearby (Steam in D:\\Games, say) is ever touched.
    const std::string dest = install_destination(path);
    if (!looks_like_install(dest)) {
        return {};
    }
    return programs_in_use(dest);
}

// ---------------------------------------------------------------------------
// The main button
// ---------------------------------------------------------------------------
bool Controller::primary()
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (view_.working) {
        return false;
    }
    if (view_.finished) {
        const std::string dest = view_.path;
        lock.unlock();
        if (open_launcher_as_player(dest)) {
            return true;
        }
        push({Message::Error, install_title(),
              tr("message.launcher_not_started", {join_path(dest, kLauncherExe)}), false});
        return false;
    }
    if (view_.mode == Mode::Update) {
        if (update_check_failed_) {
            update_check_failed_ = false;
            view_.check_failed = false;
            view_.update_summary = tr("update.checking");
            view_.update_tone = Tone::Quiet;
            view_.primary_label = tr("button.checking");
            view_.primary_enabled = false;
            changed();
            start_update_check();
            return false;
        }
        if (!update_checked_ || (!pending_repair_ && pending_download_.empty() && pending_delete_.empty())) {
            return false;
        }
        const std::string dest = view_.path;
        const bool shortcut = shortcut_;
        const bool repair = pending_repair_;
        view_.working = true;
        view_.primary_enabled = false;
        view_.log_open = false;
        idle_label_ = view_.primary_label;
        view_.primary_label = repair ? tr("button.checking") : tr("button.updating");
        view_.update_ready = false;
        ++failure_generation_;
        view_.failed = false;
        view_.report_state = ReportState::None;
        view_.report_reference.clear();
        last_activity_ = now_seconds();
        changed();
        lock.unlock();
        if (repair) {
            run([this, dest, shortcut]() { repair_job(dest, shortcut); });
        } else {
            run([this, dest, shortcut]() { update_job(dest, shortcut); });
        }
        return false;
    }

    // Install.
    std::string dest = normalise_install_dir(view_.path);
    lock.unlock();
    if (dest.empty()) {
        push({Message::Error, install_title(), tr("message.choose_folder"), false});
        return false;
    }
    dest = install_destination(dest);
    {
        std::lock_guard<std::mutex> relock(mutex_);
        view_.path = dest;
        last_path_ = dest;
        changed();
    }
    if (drive_filesystem(dest) == "FAT32") {
        push({Message::Error, install_title(),
              tr("message.fat32"),
              false});
        return false;
    }
    if (!is_writable_dir(dest)) {
        push({Message::Error, install_title(),
              tr("message.not_writable", {dest}),
              false});
        return false;
    }
    const bool shortcut = shortcut_;
    const bool prereqs = prereqs_;
    {
        std::lock_guard<std::mutex> relock(mutex_);
        idle_label_ = view_.paused ? tr("button.resume") : view_.primary_label;
        view_.primary_label = tr("button.installing");
        ++failure_generation_;
        view_.paused = false;
        view_.failed = false;
        view_.report_state = ReportState::None;
        view_.report_reference.clear();
        view_.can_pause = true;
    }
    // A pause stops the last job by the same signal a close does: clear it.
    pause_requested_ = false;
    cancel_ = false;
    // Remembered now, so a download stopped part way is found next time.
    remember_install_dir(dest);
    set_working(true);
    run([this, dest, shortcut, prereqs]() { install_job(dest, shortcut, prereqs); });
    return false;
}

// ---------------------------------------------------------------------------
// Install
// ---------------------------------------------------------------------------
void Controller::record_failure(const std::string& mode, const InstallError& error,
                                std::vector<std::pair<std::string, std::string>> context, std::string* path_out,
                                bool offer)
{
    std::vector<std::string> recent;
    std::string current_stage;
    HelpInfo help;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        recent = history_;
        current_stage = stage_;
        help = help_;
    }
    // A connection problem: check each address now, so the details say which
    // could be reached (a blocked name, a firewall, or the servers down).
    std::vector<std::string> connection;
    if (error.kind == InstallError::Network) {
        const std::string text = tr("detail.checking_connection");
        set_detail(text);
        std::vector<std::string> urls = {manifest_url(),
                                         "https://www.cloudflare.com/", "https://www.microsoft.com/"};
        if (!help.base_url.empty()) {
            urls.push_back(help.base_url + "/v1/installer/help");
        }
        connection = connection_check(urls);
    }
    context.emplace_back("stage", current_stage);
    const std::string report = build_details_report(mode, current_stage, error, context, recent, connection);
    const std::string path = write_debug_log(mode, report);
    log(path.empty() ? "Warning: the details file could not be written."
                     : "Details for the CS:GO Project team were saved to: " + hide_user_folder(path));
    std::vector<std::string> what, fix;
    diagnose(error, what, fix, true);  // the report is read by the team: English
    std::lock_guard<std::mutex> lock(mutex_);
    last_report_ = report;
    last_report_mode_ = mode;
    last_report_stage_ = stage_in_plain_terms(current_stage, true);
    last_report_summary_ = what.empty() ? std::string(error.what()) : what.front();
    if (offer) {
        ++failure_generation_;
        view_.failed = true;
        view_.report_state = ReportState::None;
        view_.report_reference.clear();
        view_.report_error.clear();
    }
    changed();
    if (path_out) {
        *path_out = path;
    }
}

std::vector<std::string> Controller::install_prerequisites(Context& ctx, const std::string& work_dir, double base,
                                                           double span, bool alongside)
{
    // A Windows part that cannot be fetched (a network that blocks
    // Microsoft's download site, say) does not stop the game installing:
    // it is named at the end, with where to get it.
    std::vector<std::string> missing;
    const std::vector<Prerequisite> list = prerequisites();
    const double part = span / static_cast<double>(list.size());
    // 7 Oct 2026: the setup programs are saved in a folder only
    // administrators can change (made when the first one is needed), and
    // each is held so nothing can swap it between the download and the run.
    // The game's download folder is used, as before, if that folder cannot
    // be made.
    std::string setup_dir;
    bool own_setup_dir = false;
    for (size_t i = 0; i < list.size(); ++i) {
        ctx.check_cancel();
        const Prerequisite& item = list[i];
        const double part_base = base + part * static_cast<double>(i);
        if (item.installed()) {
            log("[Windows parts] " + item.name + " is already installed.");
            if (!alongside) {
                set_progress(part_base + part);
            }
            continue;
        }
        if (!alongside) {
            set_stage("Downloading prerequisite: " + item.name);
            const std::string empty;
            set_status(tr("status.getting_part", {item.name}), Tone::Normal, &empty);
        } else {
            log("[Windows parts] Getting " + item.name + "...");
        }
        std::string filename = url_object_name(item.url);
        if (filename.empty() || filename.find('?') != std::string::npos || filename.find('=') != std::string::npos) {
            filename = "prerequisite" + std::to_string(i);
        }
        if (!ends_with(lower(filename), ".exe")) {
            filename += ".exe";
        }
        if (setup_dir.empty()) {
            setup_dir = protected_work_folder();
            own_setup_dir = !setup_dir.empty();
            if (!own_setup_dir) {
                setup_dir = work_dir;
            }
        }
        const std::string setup = join_path(setup_dir, filename);
        // Always a fresh copy: a half file from a closed run is not a setup program.
        remove_file(setup);
        std::string error;
        const ProgressFn progress = alongside ? ProgressFn() : progress_for(part_base, part * 0.5, std::string());
        if (!download_any({item.url}, setup, false, progress, ctx.cancel, error)) {
            ctx.check_cancel();
            if (!curl_available() || !download_with_curl(item.url, setup, progress, ctx.cancel, error)) {
                ctx.check_cancel();
                remove_file(setup);
                log("Warning: " + item.name + " could not be downloaded (" + error + "). Carrying on with the game.");
                missing.push_back(item.name);
                if (!alongside) {
                    set_progress(part_base + part);
                }
                continue;
            }
        }
        if (!alongside) {
            set_stage("Installing prerequisite: " + item.name);
            const std::string detail = item.slow ? tr("detail.part_slow") : tr("detail.part_running");
            set_status(tr("status.installing_part", {item.name}), Tone::Normal, &detail);
            set_busy(true);
        } else {
            std::lock_guard<std::mutex> lock(mutex_);
            parts_now_ = item.name;
        }
        log("[Windows parts] Installing " + item.name + "...");
        void* held = hold_file(setup);
        const long code = run_setup(setup, item.args);
        release_file(held);
        if (!alongside) {
            set_busy(false);
        } else {
            std::lock_guard<std::mutex> lock(mutex_);
            parts_now_.clear();
        }
        if (code >= 0 && prerequisite_exit_ok(static_cast<unsigned long>(code))) {
            log("[Windows parts] " + item.name + " installed.");
        } else {
            log("Warning: " + item.name + " setup ended with code " + std::to_string(code) + ". Carrying on.");
            if (!item.installed()) {
                missing.push_back(item.name);
            }
        }
        remove_file(setup);
        if (!alongside) {
            set_progress(part_base + part);
        }
    }
    if (own_setup_dir) {
        remove_tree(setup_dir);
    }
    return missing;
}

bool Controller::catch_up(Context& ctx, const std::string& dest, double base, double span, std::string& version,
                          int& applied, bool rethrow, FileCheckCache* known)
{
    // Finds every file that is missing or wrong and puts it right, then saves
    // the record the next update is compared against. Whose file it is decides
    // where the good one comes from: ours from us, Valve's from the player's Steam.
    applied = 0;
    // Checksums worked out a moment ago (while copying, say) are used, and
    // everything read here is kept for next time, however this ends.
    FileCheckCache loaded;
    if (!known) {
        load_file_check(dest, loaded);
        known = &loaded;
    }
    struct SaveKnown {
        const std::string& dest;
        const FileCheckCache& known;
        ~SaveKnown() { save_file_check(dest, known); }
    } save_known{dest, *known};
    set_stage("Checking for updates");
    const std::string reading = tr("detail.reading_list");
    set_status(tr("status.checking_newer"), Tone::Normal, &reading);
    set_busy(true);
    try {
        const Manifest remote = fetch_manifest(ctx);
        version = remote.version();
        const std::vector<FileEntry> entries = manifest_files(remote);
        set_busy(false);
        set_stage("Comparing installed files with the latest release");
        const std::string empty;
        set_status(tr("status.checking_files"), Tone::Normal, &empty);
        const double check_span = span * 0.6;
        std::vector<FileEntry> stale =
            find_stale_files(ctx, dest, entries, [&](long long done, long long total, int files, int count) {
                touch();
                set_progress(base + check_span * static_cast<double>(done) / static_cast<double>(std::max(1LL, total)));
                set_detail(tr("detail.checked_files", {with_commas(files), with_commas(count)}));
            }, known);
        Manifest here;
        if (rethrow && load_local_manifest(dest, here)) {  // "Check files" only (game_rewrites.hpp)
            stale = game_rewrites::without_rewritten(ctx, dest, stale, here);
        }
        const valve_files::Split broken = valve_files::split(stale);
        if (!broken.ours.empty()) {
            set_stage("Downloading updates");
            const long long size = valve_files::bytes(broken.ours);
            log("Version " + version + ": " + with_commas(static_cast<long long>(broken.ours.size())) + (broken.ours.size() == 1 ? " newer file" : " newer files") +
                ", " + human_size(static_cast<double>(size)) + ".");
            set_status(tr_count("status.downloading_newer", static_cast<long long>(broken.ours.size())), Tone::Normal,
                       &empty);
            SpeedEstimator speed;
            double last = 0;
            apply_files(ctx, broken.ours, dest, [&](long long done, long long total, int files, int count) {
                speed.update(done);
                touch();
                const double now = now_seconds();
                if (now - last < 0.25 && files < count) {
                    return;
                }
                last = now;
                set_progress(base + check_span + (span - check_span) * static_cast<double>(done) / total);
                std::string text = tr("progress.files", {with_commas(files), with_commas(count)}) + "  \xC2\xB7  " +
                                   tr("progress.of", {human_size(static_cast<double>(done)),
                                                      human_size(static_cast<double>(total))});
                if (speed.speed() > 0) {
                    text += "  \xC2\xB7  " + human_size(speed.speed()) + "/s";
                }
                set_detail(text);
            }, known);
            save_file_check(dest, *known);
        }
        bring_valve_files(ctx, remote, broken.valve, dest, *known, true);
        applied = static_cast<int>(stale.size());
        set_stage("Saving update baseline");
        save_local_manifest(dest, remote);
        return true;
    } catch (const InstallError& error) {
        set_busy(false);
        if (error.kind == InstallError::Cancelled || rethrow) {
            throw;
        }
        log(std::string("Warning: the check for newer files did not work (") + error.what() + ").");
        record_failure("install", error, {{"install_dir", dest}, {"manifest_url", manifest_url()}}, nullptr, false);
        return false;
    }
}

// The whole install, from the first check to the shortcut.
void Controller::install_job(std::string dest, bool shortcut, bool prereqs)
{
    const double started = now_seconds();
    Context ctx;
    ctx.log = [this](const std::string& line) { log(line); };
    ctx.cancel = &cancel_;
    set_stage("Starting install");
    send_install_report("start", "install", "");
    {
        std::lock_guard<std::mutex> lock(mutex_);
        view_.finished = false;
        reset_steps();
        changed();
    }
    bool ok = false;
    try {
        make_dirs(dest);
        // Also clears away a full download that an older installer left there.
        remove_tree(staging_dir(dest, false));
        const std::string work_dir = staging_dir(dest, true);
        log("Install folder: " + dest);
        // Checksums of the game files, worked out while copying.
        FileCheckCache known;
        load_file_check(dest, known);

        // 1. Windows parts, next to the game download. Before, the
        // download waited for them, and Microsoft's DirectX and WebView2
        // setups alone can take minutes. They are only waited for, if still
        // going, once the game files are in place.
        const double runtimes_span = 0.0;
        const double download_span = 55.0;
        const double unpack_span = 30.0;
        const double finish_span = 100.0 - runtimes_span - download_span - unpack_span;
        double position = 0;
        std::vector<std::string> missing_parts;  // written by the parts thread, read once it has ended
        std::atomic<bool> parts_stop{false};
        std::atomic<bool> parts_done{false};
        Context parts_ctx;
        parts_ctx.log = ctx.log;
        parts_ctx.cancel = &parts_stop;
        std::thread parts_thread;
        // However this job ends, the parts thread is stopped (if the job did
        // not get that far) and waited for before what it uses goes away. A
        // Microsoft setup that is running is let finish, as it always was.
        struct PartsGuard {
            Controller& self;
            std::thread& thread;
            std::atomic<bool>& stop;
            ~PartsGuard()
            {
                if (!thread.joinable()) {
                    return;
                }
                stop = true;
                try {
                    std::string running;
                    {
                        std::lock_guard<std::mutex> lock(self.mutex_);
                        running = self.parts_now_;
                    }
                    if (!running.empty()) {
                        const std::string detail = tr("detail.part_slow");
                        self.set_status(tr("status.installing_part", {running}), Tone::Normal, &detail);
                        self.set_busy(true);
                    }
                } catch (...) {
                }
                thread.join();
            }
        } parts_guard{*this, parts_thread, parts_stop};
        if (prereqs) {
            set_step(StepRuntimes, StepState::Active);
            parts_thread = std::thread([this, &parts_ctx, &parts_done, &missing_parts, work_dir]() {
                try {
                    std::vector<std::string> missing;
                    bool finished = false;
                    try {
                        missing = install_prerequisites(parts_ctx, work_dir, 0, 0, true);
                        finished = true;
                    } catch (const InstallError&) {
                        // Stopped because the install stopped: done next time.
                        set_step(StepRuntimes, StepState::Waiting);
                    } catch (const std::exception& error) {
                        log(std::string("Warning: the Windows parts stopped unexpectedly (") + error.what() + ").");
                        for (const Prerequisite& item : prerequisites()) {
                            if (!item.installed()) {
                                missing.push_back(item.name);
                            }
                        }
                        finished = true;
                    }
                    if (finished) {
                        missing_parts = missing;
                        set_step(StepRuntimes, missing.empty() ? StepState::Done : StepState::Failed);
                    }
                } catch (...) {
                }
                parts_done = true;
            });
        } else {
            set_step(StepRuntimes, StepState::Skipped);
        }
        position += runtimes_span;

        // 2 and 3. CS:GO from the player's own Steam, then our files.
        set_step(StepDownload, StepState::Active);
        const std::string empty;
        set_status(tr("status.finding"), Tone::Normal, &empty);
        set_busy(true);
        const long long unpacked = install_from_steam(ctx, dest, position, download_span + unpack_span, known);
        set_step(StepUnpack, StepState::Done);
        position += download_span + unpack_span;

        // Past the long parts: a pause pressed in the last moment is let go.
        {
            std::lock_guard<std::mutex> lock(mutex_);
            view_.can_pause = false;
            if (pause_requested_ && !closing_) {
                pause_requested_ = false;
                cancel_ = false;
                view_.status = tr("status.installing_files");
            }
            changed();
        }
        // The Windows parts, if their setups are still going. They use the
        // download folder, so this comes before it is removed.
        if (parts_thread.joinable()) {
            if (!parts_done.load()) {
                set_stage("Installing prerequisites");
                set_busy(true);
                std::string shown = "-";  // so the first pass always says what is happening
                while (!parts_done.load()) {
                    if (cancel_.load()) {
                        parts_stop = true;  // closing: let the running setup finish, start no more
                    }
                    std::string running;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        running = parts_now_;
                    }
                    if (running != shown) {
                        shown = running;
                        const std::string detail = tr("detail.part_slow");
                        set_status(running.empty() ? tr("status.checking_parts")
                                                   : tr("status.installing_part", {running}),
                                   Tone::Normal, &detail);
                    }
                    touch();
                    Sleep(100);
                }
                set_busy(false);
            }
            parts_thread.join();
            ctx.check_cancel();
        }

        // From here on a stopped install only needs its files checked.
        remove_tree(work_dir);

        set_stage("Verifying launcher executable");
        if (!file_exists(join_path(dest, kLauncherExe))) {
            throw InstallError(InstallError::LauncherMissing,
                               "The game files are in place, but the launcher was not found at:\n\n" +
                                   join_path(dest, kLauncherExe));
        }
        set_stage("Creating shortcuts");
        std::string shortcut_error;
        if (!create_shortcuts(dest, shortcut, shortcut_error)) {
            log("Warning: " + shortcut_error + ".");
        }

        // 4. Latest files.
        set_step(StepFinish, StepState::Active);
        std::string version;
        int applied = 0;
        const bool update_ok = catch_up(ctx, dest, position, finish_span, version, applied, false, &known);
        set_step(StepFinish, update_ok ? StepState::Done : StepState::Failed);
        remember_install_dir(dest);
        register_app(ctx, dest, version, unpacked);
        set_progress(100, Tone::Good);
        const std::string took = player_duration(now_seconds() - started);
        const std::string detail =
            update_ok ? tr("detail.installed", {version.empty() ? tr("version.unknown") : version, took}) +
                            (applied ? " " + tr_count("detail.newer_added", applied) : std::string())
                      : tr("detail.installed_no_check");
        set_status(tr("status.installed"), Tone::Good, &detail);
        send_install_report("finish", "install", "");
        ok = true;
        if (!missing_parts.empty()) {
            std::string names;
            for (const std::string& name : missing_parts) {
                names += "\n  \xE2\x80\xA2  " + name;
            }
            push({Message::Warning, install_title(),
                  tr("message.parts_missing", {names}),
                  false});
        }
    } catch (const InstallError& error) {
        set_busy(false);
        if (error.kind == InstallError::Cancelled) {
            std::lock_guard<std::mutex> lock(mutex_);
            view_.working = false;
            view_.can_pause = false;
            if (pause_requested_ && !closing_) {
                view_.paused = true;
                view_.primary_enabled = true;
                view_.primary_label = tr("button.resume");
                view_.status = tr("status.paused");
                view_.status_tone = Tone::Normal;
                view_.detail = tr("detail.paused");
                view_.busy = false;
                if (active_step_ >= 0) {
                    view_.steps[active_step_] = StepState::Waiting;
                    active_step_ = -1;
                }
                log("Paused.");
            }
            clear_pause_signal();
            changed();
            return;
        }
        send_install_report("fail", "install", stage());
        log(std::string("ERROR: ") + error.what());
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (active_step_ >= 0) {
                view_.steps[active_step_] = StepState::Failed;
                active_step_ = -1;
            }
        }
        std::string path;
        record_failure("install", error,
                       {{"install_dir", dest},
                        {"patch_base_url", patch_base_url()}},
                       &path);
        std::vector<std::string> what, fix;
        diagnose(error, what, fix);
        const std::string summary = what.empty() ? tr("failure.install_stopped") : what.front();
        set_status(tr("status.install_stopped"), Tone::Bad, &summary);
        const std::string message = failure_message(summary, fix) + "\n\n" + tr("failure.kept");
        {
            std::lock_guard<std::mutex> lock(mutex_);
            view_.can_pause = false;
            changed();
        }
        Message m{Message::Error, install_title(), message, false};
        m.offer_report = true;
        push(m);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    view_.working = false;
    view_.finished = ok;
    view_.primary_enabled = true;
    view_.primary_label = ok ? tr("button.play") : idle_label_;
    if (ok) {
        // Installed here: from now on this folder is an install to update.
        view_.mode = Mode::Update;
        view_.subtitle = tr("subtitle.installer");
        view_.show_prereq_option = true;
    }
    view_.can_pause = false;
    clear_pause_signal();
    changed();
}

// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------
void Controller::start_update_check()
{
    // Lock held by the caller.
    const unsigned generation = ++check_generation_;
    const std::string dest = view_.path;
    run([this, dest, generation]() { check_job(dest, generation); });
}

// Checks an install that is already there against the newest release.
void Controller::check_job(std::string dest, unsigned generation)
{
    Context ctx;
    ctx.log = [this](const std::string& line) { log(line); };
    ctx.cancel = &cancel_;
    auto current = [&]() {
        // A check whose folder or mode changed while it ran is thrown away.
        return generation == check_generation_ && view_.mode == Mode::Update && view_.path == dest;
    };
    auto fail = [&](const std::string& text) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!current()) {
            return;
        }
        update_checked_ = false;
        update_check_failed_ = true;
        view_.check_failed = true;
        view_.update_summary = text;
        view_.update_tone = Tone::Bad;
        view_.primary_label = tr("button.try_again");
        view_.primary_enabled = true;
        view_.status = tr("status.check_failed");
        view_.status_tone = Tone::Bad;
        changed();
    };
    Manifest local;
    if (!load_local_manifest(dest, local)) {
        if (!file_exists(join_path(dest, kLauncherExe))) {
            fail(tr("check.no_record"));
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (!current()) {
            return;
        }
        pending_repair_ = true;
        update_checked_ = true;
        view_.update_ready = true;
        view_.update_summary = tr("check.unfinished");
        view_.update_tone = Tone::Normal;
        view_.primary_label = tr("button.check_files");
        view_.primary_enabled = true;
        view_.status = tr("status.ready_check");
        view_.status_tone = Tone::Normal;
        changed();
        return;
    }
    try {
        const Manifest remote = fetch_manifest(ctx);
        std::vector<FileEntry> to_download;
        std::vector<std::string> to_delete;
        diff_manifests(remote, &local, to_download, to_delete, dest);
        long long total = 0;
        for (const FileEntry& entry : to_download) {
            total += entry.size;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (!current()) {
            return;
        }
        pending_download_ = to_download;
        pending_delete_ = to_delete;
        pending_manifest_ = remote;
        update_checked_ = true;
        view_.up_to_date = to_download.empty() && to_delete.empty();
        view_.update_ready = !view_.up_to_date;
        if (to_download.empty() && to_delete.empty()) {
            view_.update_summary = tr("check.newest", {remote.version()});
            view_.update_tone = Tone::Quiet;
            view_.primary_label = tr("button.up_to_date");
            view_.primary_enabled = false;
            view_.status = tr("status.nothing");
            view_.status_tone = Tone::Normal;
            view_.steps[StepFinish] = StepState::Done;
            view_.progress = 100;
            view_.progress_tone = Tone::Good;
        } else {
            view_.update_summary =
                tr("check.ready", {remote.version(), local.version()}) + "\n" +
                tr_count("check.to_download", static_cast<long long>(to_download.size())) + " (" +
                human_size(static_cast<double>(total)) + ")" +
                (to_delete.empty() ? std::string()
                                   : "  \xC2\xB7  " + tr_count("check.to_remove", static_cast<long long>(to_delete.size())));
            view_.update_tone = Tone::Normal;
            view_.primary_label = tr("button.update");
            view_.primary_enabled = true;
            view_.status = tr("status.ready_update");
            view_.status_tone = Tone::Normal;
        }
        changed();
    } catch (const InstallError& error) {
        if (error.kind == InstallError::Cancelled) {
            return;
        }
        record_failure("update", error, {{"install_dir", dest}, {"manifest_url", manifest_url()}}, nullptr);
        std::vector<std::string> what, fix;
        diagnose(error, what, fix);
        fail(what.empty() ? tr("check.failed") : what.front());
    }
}

// Downloads only what changed and puts it in place.
void Controller::update_job(std::string dest, bool shortcut)
{
    Context ctx;
    ctx.log = [this](const std::string& line) { log(line); };
    ctx.cancel = &cancel_;
    set_stage("Starting update");
    send_install_report("start", "update", "");
    std::vector<FileEntry> to_download;
    std::vector<std::string> to_delete;
    Manifest remote;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        to_download = pending_download_;
        to_delete = pending_delete_;
        remote = pending_manifest_;
    }
    bool ok = false;
    try {
        set_step(StepFinish, StepState::Active);
        FileCheckCache known;
        load_file_check(dest, known);
        struct SaveKnown {
            const std::string& dest;
            const FileCheckCache& known;
            ~SaveKnown() { save_file_check(dest, known); }
        } save_known{dest, known};
        if (!to_download.empty()) {
            // 7 Oct 2026: an update that was stopped or failed part
            // way used to download every file again. Files already in place
            // with the right checksum are now left out. A missing file or
            // one of a different size is settled without reading it, and the
            // checksums saved by the stopped run are used for the rest.
            set_stage("Checking which update files are already in place");
            const std::string none;
            set_status(tr("status.checking_files"), Tone::Normal, &none);
            const size_t asked = to_download.size();
            to_download = find_stale_files(ctx, dest, to_download, [&](long long, long long, int files, int count) {
                touch();
                set_detail(tr("detail.checked_files", {with_commas(files), with_commas(count)}));
            }, &known);
            if (to_download.size() < asked) {
                log(with_commas(static_cast<long long>(asked - to_download.size())) +
                    " update file(s) were already in place from an earlier run.");
            }
        }
        const valve_files::Split parts = valve_files::split(to_download);
        to_download = parts.ours;
        if (!to_download.empty()) {
            set_stage("Downloading update files");
            const std::string empty;
            set_status(tr_count("status.downloading_updated", static_cast<long long>(to_download.size())), Tone::Normal,
                       &empty);
            SpeedEstimator speed;
            double last = 0;
            apply_files(ctx, to_download, dest, [&](long long done, long long total, int files, int count) {
                speed.update(done);
                touch();
                const double now = now_seconds();
                if (now - last < 0.25 && files < count) {
                    return;
                }
                last = now;
                set_progress(97.0 * static_cast<double>(done) / total);
                std::string text = tr("progress.files", {with_commas(files), with_commas(count)}) + "  \xC2\xB7  " +
                                   tr("progress.of", {human_size(static_cast<double>(done)),
                                                      human_size(static_cast<double>(total))});
                if (speed.speed() > 0) {
                    text += "  \xC2\xB7  " + human_size(speed.speed()) + "/s";
                }
                set_detail(text);
            }, &known);
        }
        // Hardly ever: a file that is exactly Valve's from this release on.
        bring_valve_files(ctx, remote, parts.valve, dest, known, true);
        if (!to_delete.empty()) {
            set_stage("Removing files no longer part of the release");
            const std::string text = tr("detail.tidying");
            set_status(tr("status.tidying"), Tone::Normal, &text);
            apply_deletions(ctx, dest, to_delete);
        }
        set_stage("Saving update baseline");
        save_local_manifest(dest, remote);
        // Half-finished update files left by a run that was cut short.
        remove_stray_parts(ctx, dest, manifest_files(remote));
        // A download left behind by an earlier reinstall that was cut short.
        remove_tree(staging_dir(dest, false));
        std::string shortcut_error;
        if (!create_shortcuts(dest, shortcut, shortcut_error)) {
            log("Warning: " + shortcut_error + ".");
        }
        remember_install_dir(dest);
        register_app(ctx, dest, remote.version(), folder_size(dest, kStagingName));
        set_step(StepFinish, StepState::Done);
        set_progress(100, Tone::Good);
        const std::string detail = tr("detail.version", {remote.version()});
        set_status(tr("status.up_to_date"), Tone::Good, &detail);
        send_install_report("finish", "update", "");
        ok = true;
    } catch (const InstallError& error) {
        if (error.kind == InstallError::Cancelled) {
            set_working(false);
            return;
        }
        send_install_report("fail", "update", stage());
        set_step(StepFinish, StepState::Failed);
        log(std::string("ERROR: ") + error.what());
        std::string path;
        record_failure("update", error, {{"install_dir", dest}}, &path);
        std::vector<std::string> what, fix;
        diagnose(error, what, fix);
        const std::string summary = what.empty() ? tr("failure.update_stopped") : what.front();
        set_status(tr("status.update_stopped"), Tone::Bad, &summary);
        const std::string message = failure_message(summary, fix);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            view_.log_open = true;
        }
        Message m{Message::Error, update_title(), message, false};
        m.offer_report = true;
        push(m);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    view_.working = false;
    view_.primary_enabled = true;
    if (ok) {
        view_.finished = true;
        view_.primary_label = tr("button.play");
        view_.update_summary = tr("check.newest", {remote.version()});
        view_.update_tone = Tone::Quiet;
        pending_download_.clear();
        pending_delete_.clear();
    } else {
        view_.primary_label = idle_label_.empty() ? tr("button.update") : idle_label_;
    }
    changed();
}

// Checks every file and fetches the wrong ones again.
void Controller::repair_job(std::string dest, bool shortcut)
{
    Context ctx;
    ctx.log = [this](const std::string& line) { log(line); };
    ctx.cancel = &cancel_;
    set_stage("Checking installed files");
    send_install_report("start", "repair", "");
    bool ok = false;
    std::string version;
    int applied = 0;
    try {
        set_step(StepFinish, StepState::Active);
        // What the record said before, so files the newest release no longer
        // has are removed too (as an update would), not left behind for good.
        Manifest before;
        const bool had_record = load_local_manifest(dest, before);
        // "Check files" reads every file. It starts from an EMPTY checksum
        // list rather than the saved one, so a file damaged without its size
        // or times changing is still caught. What it reads is still saved, so
        // the next update after a check is quick.
        FileCheckCache fresh;
        catch_up(ctx, dest, 0, 100, version, applied, true, &fresh);
        Manifest after;
        if (had_record && load_local_manifest(dest, after)) {
            std::vector<FileEntry> unused;
            std::vector<std::string> gone;
            diff_manifests(after, &before, unused, gone);
            if (!gone.empty()) {
                set_stage("Removing files no longer part of the release");
                apply_deletions(ctx, dest, gone);
            }
        }
        // Half-finished update files left by a run that was cut short.
        Manifest current;
        if (load_local_manifest(dest, current)) {
            remove_stray_parts(ctx, dest, manifest_files(current));
        }
        remove_tree(staging_dir(dest, false));
        std::string shortcut_error;
        if (!create_shortcuts(dest, shortcut, shortcut_error)) {
            log("Warning: " + shortcut_error + ".");
        }
        remember_install_dir(dest);
        register_app(ctx, dest, version, folder_size(dest, kStagingName));
        set_step(StepFinish, StepState::Done);
        set_progress(100, Tone::Good);
        const std::string detail = tr("detail.version", {version}) + " " +
                                   (applied ? tr_count("detail.fixed", applied) : tr("detail.all_fine"));
        set_status(tr("status.up_to_date"), Tone::Good, &detail);
        send_install_report("finish", "repair", "");
        ok = true;
    } catch (const InstallError& error) {
        set_busy(false);
        if (error.kind == InstallError::Cancelled) {
            set_working(false);
            return;
        }
        send_install_report("fail", "repair", stage());
        set_step(StepFinish, StepState::Failed);
        log(std::string("ERROR: ") + error.what());
        std::string path;
        record_failure("update", error, {{"install_dir", dest}}, &path);
        std::vector<std::string> what, fix;
        diagnose(error, what, fix);
        const std::string summary = what.empty() ? tr("failure.check_stopped") : what.front();
        set_status(tr("status.check_stopped"), Tone::Bad, &summary);
        const std::string message = failure_message(summary, fix);
        Message m{Message::Error, update_title(), message, false};
        m.offer_report = true;
        push(m);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    view_.working = false;
    view_.primary_enabled = true;
    if (ok) {
        pending_repair_ = false;
        pending_download_.clear();
        pending_delete_.clear();
        view_.finished = true;
        view_.primary_label = tr("button.play");
        view_.update_summary = tr("check.newest", {version});
        view_.update_tone = Tone::Quiet;
    } else {
        // Files can still be missing: the main button checks them again. "Up to
        // date" stood there before, and pressing it did nothing.
        pending_repair_ = true;
        update_checked_ = true;
        update_check_failed_ = false;
        view_.check_failed = false;
        view_.update_summary = tr("status.check_stopped");
        view_.update_tone = Tone::Bad;
        view_.primary_label = tr("button.check_files");
    }
    changed();
}

// ---------------------------------------------------------------------------
// Uninstall
// ---------------------------------------------------------------------------
bool Controller::uninstall_request(std::string& question)
{
    std::string dest;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (view_.working) {
            return false;
        }
        dest = view_.path;
    }
    if (dest.empty() || !dir_exists(dest) || !looks_like_install(dest)) {
        push({Message::Error, uninstall_title(), tr("uninstall.not_found", {dest}), false});
        return false;
    }
    if (!is_writable_dir(dest)) {
        push({Message::Error, uninstall_title(), tr("uninstall.not_writable", {dest}), false});
        return false;
    }
    const std::string bullet = "  \xE2\x80\xA2  ";
    // 7 Oct 2026: said plainly, because the whole game folder goes
    // and these are in it. (In a folder with another name only the game's
    // own files are removed, so they stay and the line is left out.)
    const bool whole_folder = lower(file_name(absolute_path(dest))) == lower(kInstallFolderName);
    question = tr("uninstall.intro") + "\n\n" + bullet + tr("uninstall.files") + "\n        " + dest + "\n" +
               (whole_folder ? bullet + tr("uninstall.clips") + "\n" : std::string()) + bullet +
               tr("uninstall.shortcuts") + "\n" + bullet + tr("uninstall.temporary") + "\n" + bullet +
               tr("uninstall.installer") + "\n\n" + tr("uninstall.not_affected") + "\n\n" + tr("uninstall.question");
    return true;
}

void Controller::uninstall_confirmed()
{
    std::string dest;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (view_.working) {
            return;
        }
        dest = view_.path;
        view_.primary_label = tr("button.please_wait");
    }
    set_working(true);
    run([this, dest]() { uninstall_job(dest); });
}

// Takes everything away again.
void Controller::uninstall_job(std::string dest)
{
    Context ctx;
    ctx.log = [this](const std::string& line) { log(line); };
    set_stage("Starting uninstall");
    try {
        const std::string text = tr("detail.removing");
        set_status(tr("status.removing"), Tone::Bad, &text);
        set_busy(true);
        set_stage("Removing game files and launcher");
        remove_install_dir(ctx, dest);
        set_stage("Removing shortcuts");
        remove_shortcut(ctx);
        set_stage("Removing temporary data");
        remove_temp_data(ctx);
        if (saved_install_dir().empty() || lower(saved_install_dir()) == lower(dest)) {
            remember_install_dir(std::string());
        }
        unregister_app(dest);
        set_stage("Removing the installer");
        // Started from the game folder's own copy: that folder goes too, once
        // the installer has closed.
        const bool inside = lower(exe_dir()) == lower(absolute_path(dest));
        const bool removed = schedule_self_delete(ctx, inside ? absolute_path(dest) : std::string(),
                                                  lower(file_name(dest)) == lower(kInstallFolderName));
        set_busy(false);
        set_progress(100, Tone::Good);
        const std::string empty;
        set_status(tr("status.removed"), Tone::Good, &empty);
        push({Message::Info, uninstall_title(),
              removed ? tr("uninstall.done") + "\n\n" + tr("uninstall.closing") : tr("uninstall.done"), true});
        std::lock_guard<std::mutex> lock(mutex_);
        view_.working = false;
        view_.primary_enabled = false;
        view_.primary_label = tr("button.removed");
        view_.show_uninstall = false;
        view_.show_reinstall = false;
        changed();
    } catch (const InstallError& error) {
        set_busy(false);
        log(std::string("ERROR: ") + error.what());
        record_failure("uninstall", error, {{"install_dir", dest}}, nullptr);
        const std::string detail = error.what();
        set_status(tr("status.uninstall_failed"), Tone::Bad, &detail);
        Message m{Message::Error, uninstall_title(), tr("uninstall.failed", {error.what()}), false};
        m.offer_report = true;
        push(m);
        std::lock_guard<std::mutex> lock(mutex_);
        view_.working = false;
        view_.primary_enabled = true;
        view_.primary_label = tr("button.update");
        changed();
    }
}

}  // namespace csi
