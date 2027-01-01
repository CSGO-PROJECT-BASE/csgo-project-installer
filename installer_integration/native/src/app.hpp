// The installer's state: what the window shows, what each button does, and
// the background work. The window (ui.cpp) only draws a copy of View and
// passes clicks here, so the whole flow can be tested without a window.
#pragma once

#include "csgo_from_steam.hpp"
#include "engine.hpp"
#include "steam_check_rules.hpp"
#include "util.hpp"

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace csi {

enum class Mode { Install, Update };
enum class Tone { Normal, Quiet, Good, Bad };
enum class StepState { Waiting, Active, Done, Skipped, Failed };
enum Step { StepRuntimes = 0, StepDownload, StepUnpack, StepFinish, StepCount };

struct Message {
    enum Kind { Info, Warning, Error };
    Kind kind = Info;
    std::string title;
    std::string text;
    bool close_after = false;  // close the installer once it is read
    bool offer_report = false; // a failure: offer to send or copy the details
    // A question from the background work: buttons, and where the answer goes
    // (app_other_way.cpp). The first is what helps most.
    std::vector<std::pair<int, std::string>> choices;
    unsigned question = 0;
    int safe = 0;              // the careful choice: what the Enter key presses
};

enum class ReportState { None, Sending, Sent, Failed };

struct View {
    unsigned long long version = 0;
    Mode mode = Mode::Install;
    std::string subtitle;       // INSTALLER, UPDATER
    std::string path;
    std::string location_note;
    std::string drive_note;
    bool drive_warn = false;    // not enough room, or a drive that cannot hold the game
    bool show_prereq_option = true;
    bool show_update_panel = false;
    std::string update_summary;
    Tone update_tone = Tone::Quiet;
    std::string status;
    Tone status_tone = Tone::Normal;
    std::string detail;
    double progress = 0;        // 0 to 100
    Tone progress_tone = Tone::Normal;
    bool busy = false;          // progress unknown: the bar animates
    StepState steps[StepCount] = {};
    std::string primary_label;
    bool primary_enabled = true;
    bool show_uninstall = false;
    bool show_reinstall = false;
    bool working = false;       // a job is running: inputs are locked
    bool finished = false;      // installed or updated: the button says Play
    bool log_open = false;
    std::vector<std::string> log;
    // After a failure: the details can be copied or sent to the team.
    bool failed = false;
    ReportState report_state = ReportState::None;
    std::string report_reference;  // CS-7K4QX, once sent
    std::string report_error;
    // Pausing (the first install's download and unpack only).
    bool can_pause = false;
    bool paused = false;
    std::string help_invite;       // where "Get help on Discord" goes
    bool info_ready = false;       // the release details and help links are known
    // A newer installer is out (its version), and once fetched, where it is.
    std::string installer_update;
    bool installer_downloading = false;
    std::string relaunch_path;     // the window starts this and closes
    int speed_limit_mbps = 0;      // 0: no limit
    bool auto_update = false;      // started by the launcher: update, then play
    // Where the update check got to (for the launcher's one-click update).
    bool update_ready = false;     // an update or a file check is waiting for the button
    bool up_to_date = false;
    bool check_failed = false;
};

// How the installer was started.
struct StartOptions {
    bool uninstall = false;   // --uninstall (Apps and features)
    bool update = false;      // --update (the launcher's Update button)
    bool then_play = false;   // --then-play: open the launcher when done
    bool repair = false;      // --repair: the launcher's Check and fix files button (22 Dec 2026)
    bool just_updated = false;  // started by an older installer it has just replaced
};

class Controller {
public:
    Controller();
    void set_start_options(const StartOptions& options);
    // The player picked another language: every sentence is made again.
    void language_changed();
    ~Controller();

    // Everything below is called from the window's thread.
    View view() const;
    unsigned long long version() const;
    std::vector<Message> take_messages();

    void set_shortcut(bool on) { shortcut_ = on; }
    void set_prerequisites(bool on) { prereqs_ = on; }
    bool shortcut() const { return shortcut_; }
    bool prerequisites_on() const { return prereqs_; }

    void path_edited(const std::string& path);   // the box lost focus or Enter was pressed
    void folder_chosen(const std::string& folder);  // from Browse
    // The main button. Returns true when the window should close (Play).
    bool primary();
    void reinstall();
    void toggle_log();
    // Uninstall: false when it cannot go ahead (a message says why);
    // otherwise `question` is what to ask before uninstall_confirmed().
    bool uninstall_request(std::string& question);
    void uninstall_confirmed();
    // Closing while a job runs asks first; after that the process ends.
    bool busy() const;
    void closing();
    bool abandoned() const { return abandoned_; }

    // Help after a failure.
    std::string report_text() const;        // the details, for the clipboard
    void send_report();                     // to the team's Discord, in the background
    std::string help_url() const;
    // Pause the first install; the main button then says Resume.
    void pause();
    // The answer to a Message with choices.
    void answer(unsigned question, int choice);
    // Check every file against the newest release and fix any that differ.
    void check_files();
    // Download limit in megabits a second (what internet plans are sold in); 0 for none.
    void set_speed_limit(int mbps);
    // Fetch the newer installer; when ready, view().relaunch_path says what to start.
    void update_installer();
    void relaunch_started();
    // Opens the launcher (as the player, not as administrator).
    bool play();
    // Programs running from the folder that the next job would change
    // (the launcher or the game); the window offers to close them.
    std::vector<RunningProgram> programs_in_the_way() const;
    std::string destination() const;  // where an install into the chosen folder really goes
    // Started from Apps and features ("--uninstall").
    bool started_from_install() const { return started_from_install_; }
    bool then_play() const { return auto_then_play_; }

    // For tests: waits until no background work is running.
    void wait_idle();

private:
    void detect_mode(Mode mode);  // lock held
    void apply_mode();
    void apply_install_mode(bool reinstall);
    void reset_steps();
    void refresh_drive_note(const std::string& note, bool warn);  // lock held
    void start_update_check();
    void set_working(bool on);
    void push(const Message& message);
    void log(const std::string& line);
    ProgressFn progress_for(double base, double span, const std::string& label);
    // Writes the details file and keeps its text for Copy and Send. `offer`
    // is false for a problem that did not stop the job.
    void record_failure(const std::string& mode, const InstallError& error,
                        std::vector<std::pair<std::string, std::string>> context, std::string* path_out,
                        bool offer = true);
    void info_job();
    void clear_pause_signal();
    void refresh_folder_note();
    void run(std::function<void()> job);

    // Background work.
    void install_job(std::string dest, bool shortcut, bool prereqs);
    void update_job(std::string dest, bool shortcut);
    void uninstall_job(std::string dest);
    void check_job(std::string dest, unsigned generation);
    // Returns the names of any Windows parts that could not be installed.
    // `alongside`: running next to the game download, so it only writes to
    // the log and leaves the status line and progress bar alone.
    std::vector<std::string> install_prerequisites(Context& ctx, const std::string& work_dir, double base, double span,
                                                   bool alongside = false);
    // `known`: checksums already worked out (loaded from the install folder when not given).
    bool catch_up(Context& ctx, const std::string& dest, double base, double span, std::string& version, int& applied,
                  bool rethrow = false, FileCheckCache* known = nullptr);
    void repair_job(std::string dest, bool shortcut);
    // Questions to the player from the background work (app_other_way.cpp).
    unsigned question_ = 0;
    int answer_ = 0;
    unsigned ask(const std::string& text, const std::vector<std::pair<int, std::string>>& choices, int safe);
    int answer_to(unsigned question);  // 0: none yet
    bool ask_yes(Context& ctx, const std::string& text, const std::string& yes, const std::string& no);
    unsigned offer_other_way();
    // CS:GO from the player's own Steam (app_csgo_from_steam.cpp).
    static steam_game::Room check_steam_room(const csgo_from_steam::Found& steam, const std::string& dest, const std::vector<FileEntry>& todo);
    std::string wait_for_steam(Context& ctx, double base, double span, const std::string& drive, bool checking = false);
    steam_check::End wait_for_steam_check(Context& ctx, const std::string& app);
    // Steam's copy may go, once ours is complete (app_steam_removal.cpp).
    unsigned removal_question_ = 0;
    void offer_to_remove_steams_copy();
    bool removal_answered(unsigned question, int choice);
    long long install_from_steam(Context& ctx, const std::string& dest, double base, double span, FileCheckCache& known);
    // Valve's files that are missing or wrong (app_valve_files.cpp).
    std::vector<FileEntry> take_valve_files(Context& ctx, const csgo_from_steam::Found& steam, std::vector<FileEntry> todo,
                                            const std::string& dest, FileCheckCache& known, bool share, const ProgressFn& progress);
    void bring_valve_files(Context& ctx, const Manifest& release, std::vector<FileEntry> todo, const std::string& dest,
                           FileCheckCache& known, bool offer_removal);

    // The view, and the state behind it.
    mutable std::mutex mutex_;
    View view_;
    std::deque<Message> messages_;
    std::vector<std::string> history_;
    std::string last_path_;
    std::string idle_label_;  // the main button's words before a job started
    std::string stage_;
    int active_step_ = -1;
    double last_activity_ = 0;
    bool watching_download_ = false;

    // Update mode.
    bool update_checked_ = false;
    bool update_check_failed_ = false;
    bool pending_repair_ = false;  // installed, but with no record of which version
    std::vector<FileEntry> pending_download_;
    std::vector<std::string> pending_delete_;
    Manifest pending_manifest_;
    unsigned check_generation_ = 0;

    std::atomic<bool> shortcut_{true};
    std::atomic<bool> prereqs_{true};
    std::atomic<bool> cancel_{false};
    std::atomic<bool> abandoned_{false};
    std::atomic<int> running_{0};
    std::atomic<bool> pause_requested_{false};
    std::atomic<bool> closing_{false};
    unsigned failure_generation_ = 0;   // so a slow send never lands on a newer failure
    bool started_from_install_ = false;
    bool auto_then_play_ = false;
    bool just_updated_ = false;
    std::string parts_now_;             // the Windows part whose setup is running alongside the download
    HelpInfo help_;
    bool help_known_ = false;
    std::string last_report_;
    std::string last_report_mode_;
    std::string last_report_stage_;
    std::string last_report_summary_;

    // Setters used by the background work (they take the lock).
    void set_status(const std::string& text, Tone tone, const std::string* detail = nullptr);
    void set_detail(const std::string& text);
    void set_progress(double value, Tone tone = Tone::Normal);
    void set_busy(bool on);
    void set_step(Step step, StepState state);
    void set_stage(const std::string& stage);
    std::string stage() const;
    void touch();
    void changed();  // lock held
};

}  // namespace csi
