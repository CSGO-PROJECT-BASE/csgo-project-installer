// The installer's work, with no window: what to download and from where,
// the update baseline, shortcuts, uninstalling, reports and the
// details file written when something fails.
#pragma once

#include "file_check_cache.hpp"
#include "json.hpp"

#include <atomic>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace csi {

extern const char* const kInstallerVersion;
extern const char* const kAppName;
extern const char* const kInstallFolderName;
extern const char* const kLauncherExe;
extern const char* const kLocalManifestName;
extern const char* const kFileCheckName;
extern const char* const kStagingName;
extern const char* const kInstallerCopyName;

// Addresses (see "READ ME - addresses and passwords.txt").
std::string patch_base_url();         // manifest.json, release_config.json, update files
std::string manifest_url();
std::string release_config_url();

// Why something stopped. `kind` picks the plain-words explanation.
class InstallError : public std::runtime_error {
public:
    // FromSteam: one of Valve's files is missing or wrong, and only the player's
    // Steam can give it. `plain` says what to do.
    enum Kind { Other, Network, Disk, Permission, LauncherMissing, FromSteam, Integrity, Cancelled };
    InstallError(Kind kind, const std::string& message) : std::runtime_error(message), kind(kind) {}
    Kind kind;
    // 10 Nov 2026: the update files were stopped before the end on
    // purpose, because the connection was gone or the drive was full.
    bool stopped_early = false;
    // What to tell the player instead of the general words, in their language.
    std::string plain;
};

// What a failure means and what to try, in plain words.
// In the player's language, or English for the details file and reports.
void diagnose(const InstallError& error, std::vector<std::string>& what, std::vector<std::string>& fix,
              bool english = false);
std::string stage_in_plain_terms(const std::string& stage, bool english = false);

// Shared by every step: where log lines go and the stop signal.
struct Context {
    std::function<void(const std::string&)> log;
    const std::atomic<bool>* cancel = nullptr;
    // 10 Nov 2026: set by apply_files when it stops the update files
    // early. A download cut short by that keeps what it already has, so the
    // next run carries on from it.
    const std::atomic<bool>* stopping_early = nullptr;
    bool cancelled() const { return cancel && cancel->load(); }
    void check_cancel() const;  // throws InstallError(Cancelled)
};

using ProgressFn = std::function<void(long long done, long long total)>;

// Install location.
std::string default_install_dir();
std::string saved_install_dir();  // the folder used last time, if it still has an install
void remember_install_dir(const std::string& dir);
std::string normalise_install_dir(const std::string& chosen);  // a drive root gets its own folder
std::string staging_dir(const std::string& install_dir, bool create);
// An install that was stopped before its end (the folder it works in is still there).
bool has_unfinished_install(const std::string& install_dir);

// Windows parts the game needs.
struct Prerequisite {
    std::string name;
    std::string url;
    std::wstring args;
    bool slow = false;
    std::function<bool()> installed;
};
std::vector<Prerequisite> prerequisites();
bool prerequisite_exit_ok(unsigned long code);
// Runs one setup program, hidden, and waits. Returns its exit code (or -1).
long run_setup(const std::string& exe, const std::wstring& args);

// URLs.
std::string url_quote(const std::string& text);
std::string url_unquote(const std::string& text);
std::string url_object_name(const std::string& url);  // last path part, decoded
std::vector<std::string> url_candidates(const std::string& primary, const std::vector<std::string>& mirrors,
                                        const std::string& object_key);
std::vector<std::string> prioritise(const std::vector<std::string>& urls);  // r2.dev last

// Update files.
struct Manifest {
    Json data;
    std::string raw;
    std::string version() const { return data["version"].str("unknown"); }
};
// A stretch of one of Valve's files (valve_files.hpp).
struct FilePart {
    std::string file;
    long long at = 0;
    long long size = 0;
};
struct FileEntry {
    std::string path;
    std::string sha256;
    long long size = 0;
    std::string r2_key;
    std::string url;  // public_url or url, when the manifest gives one
    bool valve = false;           // exactly Valve's, so never fetched from us
    bool only_if_there = false;   // kept right where it is, but nobody gets it new
    std::vector<FilePart> made_from;  // a piece of Valve's files, in this order
};
Manifest fetch_manifest(Context& ctx);
bool load_local_manifest(const std::string& install_dir, Manifest& out);
void save_local_manifest(const std::string& install_dir, const Manifest& manifest);
std::vector<FileEntry> manifest_files(const Manifest& manifest);
// With `install_dir`, a player-owned file (see is_player_owned) that is
// already on the drive is never put on the download list.
void diff_manifests(const Manifest& remote, const Manifest* local, std::vector<FileEntry>& to_download,
                    std::vector<std::string>& to_delete, const std::string& install_dir = std::string());
// 7 Oct 2026: files that are the player's own (inventory, video
// settings, autoexec, clips, recordings, the launcher's saved state). An
// update or a check never removes one, and never writes over one that is
// there. `relative` is a path inside the install folder, written any way.
bool is_player_owned(const std::string& relative);
std::string safe_join(const std::string& install_dir, const std::string& relative);  // "" when unsafe
// Checksums already worked out (see file_check_cache.hpp), kept in the
// install folder between runs. Saving never fails loudly.
void load_file_check(const std::string& install_dir, FileCheckCache& known);
void save_file_check(const std::string& install_dir, const FileCheckCache& known);
// `known`: files read a moment ago and unchanged since are not read again,
// and every file read is added to it.
std::vector<FileEntry> find_stale_files(Context& ctx, const std::string& install_dir,
                                        const std::vector<FileEntry>& entries,
                                        const std::function<void(long long, long long, int, int)>& progress,
                                        FileCheckCache* known = nullptr);
void apply_file(Context& ctx, const FileEntry& entry, const std::string& install_dir, const ProgressFn& progress,
                FileCheckCache* known = nullptr);
// Several at once. progress(done bytes, total bytes, files done, files).
void apply_files(Context& ctx, const std::vector<FileEntry>& entries, const std::string& install_dir,
                 const std::function<void(long long, long long, int, int)>& progress,
                 FileCheckCache* known = nullptr);
void apply_deletions(Context& ctx, const std::string& install_dir, const std::vector<std::string>& paths);
// 7 Oct 2026: half-finished update files (name.part, name.part.gz
// and the like) left next to game files by an update that was cut short.
void remove_stray_parts(Context& ctx, const std::string& install_dir, const std::vector<FileEntry>& entries);
// 7 Oct 2026: a new folder only administrators can change, for
// setup programs this installer downloads and then runs ("" if it could not
// be made). hold_file() keeps a file from being changed, replaced or removed
// until release_file().
std::string protected_work_folder();
void* hold_file(const std::string& path);
void release_file(void* held);

// Finishing and removing.
// Start menu always; desktop when asked.
bool create_shortcuts(const std::string& install_dir, bool desktop, std::string& error);
void remove_shortcut(Context& ctx);
bool open_launcher_as_player(const std::string& install_dir);
bool looks_like_install(const std::string& dir);
void remove_install_dir(Context& ctx, const std::string& dir);
void remove_temp_data(Context& ctx);
// Removes this installer once it closes, and `folder` too (only if empty,
// unless whole_folder) when the installer was started from inside it.
bool schedule_self_delete(Context& ctx, const std::string& folder, bool whole_folder);
// Called as the installer closes: starts the removal prepared above, if any.
void start_self_delete();

// Apps and features, and the copy of the installer kept in the game folder.
std::string installer_copy_path(const std::string& install_dir);
void register_app(Context& ctx, const std::string& install_dir, const std::string& version, long long bytes);
void unregister_app(const std::string& install_dir);

// Programs running from the game folder (the launcher, the game).
struct RunningProgram {
    unsigned long pid;
    std::string name;
};
std::vector<RunningProgram> programs_in_use(const std::string& install_dir);
bool close_programs(const std::string& install_dir, const std::vector<RunningProgram>& programs);

// Help for players.
struct HelpInfo {
    std::string base_url;  // the bot's web server
    std::string invite;    // the Discord invite (the website until one is known)
    bool invite_from_config = false;
    bool accepting_reports = false;
    bool reachable = false;
    // A newer installer, when release_config.json lists one.
    std::string installer_version;
    std::vector<std::string> installer_urls;
    std::string installer_sha256;
};
HelpInfo fetch_help_info();

// "0.0.1" is newer than "0.0.0".
bool version_newer(const std::string& candidate, const std::string& current);
// Fetches the newer installer into a folder only administrators can change,
// and checks it against the release's checksum.
bool download_new_installer(const HelpInfo& help, const ProgressFn& progress, const std::atomic<bool>* cancel,
                            std::string& path, std::string& error);

// Settings kept for next time (speed limit, language).
long long load_setting(const char* name, long long fallback);
void save_setting(const char* name, long long value);
std::string load_setting_text(const char* name);
void save_setting_text(const char* name, const std::string& value);
bool send_problem_report(const HelpInfo& help, const std::string& mode, const std::string& stage,
                         const std::string& summary, const std::string& report, std::string& reference,
                         std::string& error_text);
bool open_url_as_player(const std::string& url);
std::string hide_user_folder(std::string text);

// Reports for the team's numbers (never block, never fail loudly).
void send_install_report(const std::string& event, const std::string& kind, const std::string& step);

// The details file, written only when something fails: what was happening,
// what went wrong and what to try in plain words, then the technical part.
// The player's user folder is hidden in it.
std::string build_details_report(const std::string& mode, const std::string& stage, const InstallError& error,
                                 const std::vector<std::pair<std::string, std::string>>& context,
                                 const std::vector<std::string>& recent_log,
                                 const std::vector<std::string>& connection);
// Returns the path written, or "".
std::string write_debug_log(const std::string& mode, const std::string& report);

}  // namespace csi
