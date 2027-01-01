// ---------------------------------------------------------------------------
// Updating file by file: the manifest, comparing files, replacing what changed, deleting what went,
// never touching the player's own files.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

namespace {

// ---------------------------------------------------------------------------
// Update files
// ---------------------------------------------------------------------------
// 7 Oct 2026: files and folders that are the player's own. Before,
// anything that dropped off the published file list was removed from every
// player's PC by the next update, and anything on the list was written over
// the player's copy. If the owner's own inventory or video settings ever got
// into a published list by mistake, players lost theirs. Whole path parts,
// lower case, forward slashes; a folder covers everything inside it.
const char* const kPlayerOwned[] = {
    "csgo_gc/inventory.txt",
    "csgo_gc/inventory_ack.txt",
    "csgo_gc/inventory_seq.txt",
    "csgo_gc/cloud",
    "csgo_gc/mint_bridge.txt",
    "csgo_gc/mint_outbox.txt",
    "csgo/cfg/video.txt",
    "csgo/cfg/autoexec.cfg",
    "csgo/cfg/config.cfg",
    "csgo/cs_clips",
    "csgo/cs_recordings",
    "csgo_project_state.tsv",
    "csgo_project_remember.cfg",
    "csgo_project_controller.cfg",
    "csgo_project_install_cache.txt",
    "logs",
    // Added later on 7 Oct 2026. The Manifest Builder now leaves these out of
    // every release by name, and some of them were in the last published
    // list, so without these lines the next update would have deleted each
    // player's own copy once: their mute list, their screenshots and their
    // game logs.
    "csgo/voice_ban.dt",
    "csgo/screenshots",
    "csgo/logs",
    "csgo/console.log",
    // Added 31 Oct 2026. More files the launcher writes on each
    // player's PC: the old next-to-the-launcher sign-in file (kept so a
    // launcher that has not moved it yet does not lose it), when the queue
    // started, the price cache, and the settings file the launcher writes
    // before every game start. Some of these were in the published list, so
    // without these lines the next update would have written over or
    // removed each player's own copy.
    "csgo_project_identity.cfg",
    "csgo_project_queue.cfg",
    "price_cache.tsv",
    "csgo/cfg/csgo_project_launch.cfg",
    // The servers a player blocked in the game's server browser.
    "csgo/cfg/server_blacklist.txt",
    // Added 10 Nov 2026. The launcher's note of the host it last
    // used. The Manifest Builder leaves it out of every release, so if an old
    // list ever had it, an update would have removed each player's copy.
    "coordinator_runtime_last.json",
    // Added 5 Dec 2026. The Warm-up page's routines and past
    // results. The launcher keeps them in %APPDATA%\CsgoProject, but an
    // admin launcher kept them in the game folder and An update once shipped
    // that file, so an update must never write over or remove a copy here.
    "warmup_routines.json",
    "warmup_routines.json.new",
    "warmup_routines_tidied.txt",
};

bool ends_with_text(const std::string& text, const char* ending)
{
    const size_t length = std::strlen(ending);
    return text.size() >= length && text.compare(text.size() - length, length, ending) == 0;
}

// Player-owned files that are known by the shape of their name, not by one
// fixed path. `key` is already lower case with forward slashes.
//   csgo/backup_round00.txt and so on: the game's own backups of a match.
//   anything ending .dmp or .mdmp: a crash report made on this PC.
bool player_owned_by_name(const std::string& key)
{
    static const char kBackupRound[] = "csgo/backup_round";
    const size_t prefix = sizeof(kBackupRound) - 1;
    if (key.compare(0, prefix, kBackupRound) == 0 && key.find('/', prefix) == std::string::npos &&
        ends_with_text(key, ".txt")) {
        return true;
    }
    return ends_with_text(key, ".dmp") || ends_with_text(key, ".mdmp");
}

// A path part Windows would quietly turn into something else: one that ends
// in a dot or a space (Windows drops those, so ".. " can become ".."), one
// that is a device name (CON, NUL, COM1 and so on, with or without an
// ending), or one with a control character in it.
bool unsafe_part(const std::string& piece)
{
    if (piece.empty()) {
        return false;
    }
    if (piece.back() == '.' || piece.back() == ' ') {
        return true;
    }
    for (const char c : piece) {
        if (static_cast<unsigned char>(c) < 32) {
            return true;
        }
    }
    std::string base = lower(piece.substr(0, piece.find('.')));
    while (!base.empty() && base.back() == ' ') {
        base.pop_back();
    }
    static const char* const reserved[] = {"con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4",
                                           "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3",
                                           "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
    for (const char* name : reserved) {
        if (base == name) {
            return true;
        }
    }
    return false;
}

}  // namespace

// 7 Oct 2026: files that are the player's own (inventory, video settings,
// autoexec, clips, recordings, the launcher's saved state).
bool is_player_owned(const std::string& relative)
{
    const std::string key = path_key(relative);
    if (player_owned_by_name(key)) {
        return true;
    }
    for (const char* owned : kPlayerOwned) {
        const size_t length = std::strlen(owned);
        if (key.compare(0, length, owned) == 0 && (key.size() == length || key[length] == '/')) {
            return true;
        }
    }
    return false;
}

// Fetches the list of files of the newest release and checks it.
Manifest fetch_manifest(Context& ctx)
{
    Manifest manifest;
    try {
        manifest.raw = fetch_small_json(ctx, manifest_url(), "manifest.json", "update list", manifest.data);
    } catch (const InstallError& error) {
        throw;
    }
    if (!manifest.data["files"].is_array()) {
        throw InstallError(InstallError::Network, "The update list has no file list in it.");
    }
    if (!manifest.data["valve_marked"].boolean(false)) {
        // Then nobody could tell which files must not come from us.
        InstallError error(InstallError::FromSteam, "The update list does not say which files are Valve's.");
        error.plain = tr("valve.list_not_ready");
        throw error;
    }
    // The update list can name more places its files are kept.
    std::vector<std::string> listed;
    for (const Json& item : manifest.data["public_base_urls"].items()) {
        const std::string url = strip_slash(item.str());
        if (!url.empty() && allowed_address(url)) {
            listed.push_back(url);
        }
    }
    if (!listed.empty()) {
        std::lock_guard<std::mutex> lock(g_mirror_mutex);
        std::vector<std::string> merged = listed;
        for (const std::string& url : g_patch_mirrors) {
            if (std::find(merged.begin(), merged.end(), url) == merged.end()) {
                merged.push_back(url);
            }
        }
        g_patch_mirrors = merged;
    }
    return manifest;
}

bool load_local_manifest(const std::string& install_dir, Manifest& out)
{
    std::string text;
    if (install_dir.empty() || !read_file(join_path(install_dir, kLocalManifestName), text)) {
        return false;
    }
    std::string error;
    Json data = Json::parse(text, &error);
    if (!error.empty() || !data["files"].is_array()) {
        return false;
    }
    out.data = data;
    out.raw = text;
    return true;
}

void save_local_manifest(const std::string& install_dir, const Manifest& manifest)
{
    const std::string path = join_path(install_dir, kLocalManifestName);
    if (!write_file_atomic(path, manifest.raw)) {
        throw InstallError(InstallError::Permission,
                           "the record of what is installed could not be saved: " + windows_error(GetLastError()));
    }
}

// Reads the files out of that list.
std::vector<FileEntry> manifest_files(const Manifest& manifest)
{
    std::vector<FileEntry> out;
    std::set<std::string> valves;  // fingerprints: content counts, not the name
    for (const Json& item : manifest.data["files"].items()) {
        FileEntry entry;
        entry.path = item["path"].str();
        if (entry.path.empty() || entry.path == kLocalManifestName || entry.path == kFileCheckName) {
            continue;  // the installer's own records are never downloaded
        }
        entry.sha256 = lower_hex(item["sha256"].str());
        entry.size = item["size"].integer(0);
        entry.r2_key = item["r2_key"].str();
        entry.url = trim(item["public_url"].str());
        if (entry.url.empty()) {
            entry.url = trim(item["url"].str());
        }
        if (!entry.url.empty() && !allowed_address(entry.url)) {
            entry.url.clear();  // not https: the file's normal address is used instead
        }
        entry.valve = item["from_csgo"].boolean(false);
        entry.only_if_there = item["only_if_there"].boolean(false);
        for (const Json& part : item["made_from"].items()) {
            entry.made_from.push_back({part["file"].str(), part["at"].integer(-1), part["size"].integer(0)});
        }
        if (entry.valve && entry.size > 0) {
            valves.insert(entry.sha256);
        }
        out.push_back(entry);
    }
    for (FileEntry& entry : out) {
        entry.valve = entry.valve || valves.count(entry.sha256) > 0;
    }
    return out;
}

// With `install_dir`, a player-owned file (see is_player_owned) that is already
// on the drive is never put on the download list.
void diff_manifests(const Manifest& remote, const Manifest* local, std::vector<FileEntry>& to_download,
                    std::vector<std::string>& to_delete, const std::string& install_dir)
{
    to_download.clear();
    to_delete.clear();
    std::map<std::string, std::string> local_hashes;
    if (local) {
        for (const FileEntry& entry : manifest_files(*local)) {
            local_hashes[entry.path] = entry.sha256;
        }
    }
    std::set<std::string> remote_paths;
    // 7 Oct 2026: the same paths as Windows sees them (lower case, forward
    // slashes). A file whose name only changed its capital letters or its
    // slashes between two releases ("Maps/x.bsp" to "maps/x.bsp") used to be
    // downloaded under the new spelling and then removed under the old one,
    // which on Windows is the same file: the update finished with the file
    // missing. A file the new release still has is never removed.
    std::set<std::string> remote_keys;
    for (const FileEntry& entry : manifest_files(remote)) {
        remote_paths.insert(entry.path);
        remote_keys.insert(path_key(entry.path));
        const auto found = local_hashes.find(entry.path);
        if (found == local_hashes.end() || found->second != entry.sha256) {
            if (entry.only_if_there && !install_dir.empty() && !file_exists(safe_join(install_dir, entry.path))) {
                continue;  // nobody gets it new (valve_files.hpp)
            }
            // 7 Oct 2026: a player-owned file that is already there
            // is never written over (a first copy may still be put in place).
            if (!install_dir.empty() && is_player_owned(entry.path)) {
                const std::string there = safe_join(install_dir, entry.path);
                if (!there.empty() && file_exists(there)) {
                    continue;
                }
            }
            to_download.push_back(entry);
        }
    }
    for (const auto& item : local_hashes) {
        // 7 Oct 2026: and a player-owned file is never removed.
        if (!remote_paths.count(item.first) && !remote_keys.count(path_key(item.first)) &&
            !is_player_owned(item.first)) {
            to_delete.push_back(item.first);
        }
    }
}

std::string safe_join(const std::string& install_dir, const std::string& relative)
{
    // Refuses anything that would leave the install folder ("..", a drive,
    // an absolute path) whatever the update list says.
    if (relative.empty() || relative.find(':') != std::string::npos || relative[0] == '/' || relative[0] == '\\') {
        return std::string();
    }
    std::string out = install_dir;
    std::string part;
    auto add = [&](const std::string& piece) {
        if (piece.empty() || piece == ".") {
            return true;
        }
        if (piece == "..") {
            return false;
        }
        if (unsafe_part(piece)) {
            return false;  // 7 Oct 2026: see unsafe_part
        }
        out = join_path(out, piece);
        return true;
    };
    for (const char c : relative) {
        if (c == '/' || c == '\\') {
            if (!add(part)) {
                return std::string();
            }
            part.clear();
        } else {
            part.push_back(c);
        }
    }
    if (!add(part) || out == install_dir) {
        return std::string();
    }
    return out;
}

void load_file_check(const std::string& install_dir, FileCheckCache& known)
{
    std::string text;
    if (!install_dir.empty() && read_file(join_path(install_dir, kFileCheckName), text)) {
        known.load_text(text, unix_now());
    }
}

void save_file_check(const std::string& install_dir, const FileCheckCache& known)
{
    // Only a help for next time: if it cannot be saved, the files are read again then.
    try {
        if (!install_dir.empty() && dir_exists(install_dir)) {
            write_file_atomic(join_path(install_dir, kFileCheckName), known.save_text());
        }
    } catch (...) {
    }
}

// `known`: files read a moment ago and unchanged since are not read again, and
// every file read is added to it.
std::vector<FileEntry> find_stale_files(Context& ctx, const std::string& install_dir, const std::vector<FileEntry>& entries,
                                        const std::function<void(long long, long long, int, int)>& progress,
                                        FileCheckCache* known)
{
    long long total = 0;
    for (const FileEntry& entry : entries) {
        total += entry.size;
    }
    total = std::max(1LL, total);
    std::mutex lock;
    std::vector<char> stale(entries.size(), 0);
    size_t next = 0;
    long long done_bytes = 0;
    int done_files = 0;
    auto worker = [&]() {
        while (!ctx.cancelled()) {
            size_t index;
            {
                std::lock_guard<std::mutex> guard(lock);
                if (next >= entries.size()) {
                    return;
                }
                index = next++;
            }
            const FileEntry& entry = entries[index];
            const std::string path = safe_join(install_dir, entry.path);
            bool is_stale = false;
            if (!path.empty()) {
                try {
                    FileStamp stamp;
                    std::string recorded;
                    if (is_player_owned(entry.path) && file_exists(path)) {
                        is_stale = false;  // the player's own file: never fetched over theirs
                    } else if (entry.only_if_there && !file_exists(path)) {
                        is_stale = false;  // nobody gets it new (valve_files.hpp)
                    } else if (!file_stamp(path, stamp) || (entry.size > 0 && stamp.size != entry.size)) {
                        is_stale = true;  // missing, or a different size: settled without reading the file
                    } else if (known && known->lookup(entry.path, stamp, recorded)) {
                        is_stale = recorded != entry.sha256;  // read a moment ago, and unchanged since
                    } else {
                        const std::string got = sha256_file(path, nullptr, ctx.cancel);
                        is_stale = got != entry.sha256;
                        FileStamp after;
                        if (known && !got.empty() && file_stamp(path, after) && after == stamp) {
                            known->record(entry.path, stamp, got, unix_now());
                        }
                    }
                } catch (const std::exception&) {
                    is_stale = true;  // could not be checked: fetched again, never an exception leaving the thread
                }
            }
            std::lock_guard<std::mutex> guard(lock);
            stale[index] = is_stale ? 1 : 0;
            done_bytes += entry.size;
            ++done_files;
            if (progress) {
                progress(done_bytes, total, done_files, static_cast<int>(entries.size()));
            }
        }
    };
    // Two at once before; now more on an SSD, where reading several
    // files at once is faster (still two on a spinning disk).
    std::vector<std::thread> threads;
    const size_t count = std::min<size_t>(static_cast<size_t>(std::max(1, reader_threads(install_dir))),
                                          std::max<size_t>(1, entries.size()));
    for (size_t i = 0; i < count; ++i) {
        threads.emplace_back(worker);
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    ctx.check_cancel();
    std::vector<FileEntry> out;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (stale[i]) {
            out.push_back(entries[i]);
        }
    }
    return out;
}

// Puts one file in place, from the first address that gives the right one.
void apply_file(Context& ctx, const FileEntry& entry, const std::string& install_dir, const ProgressFn& progress,
                FileCheckCache* known)
{
    const std::string dest = safe_join(install_dir, entry.path);
    if (dest.empty()) {
        throw InstallError(InstallError::Other, "the update list names a file outside the install folder: " + entry.path);
    }
    // 28 Dec 2026, THE STOP: what is exactly Valve's never comes from us, whoever asks (valve_files.hpp).
    if (entry.valve) {
        throw InstallError(InstallError::FromSteam, "Valve's own file only comes from Steam: " + entry.path);
    }
    // 7 Oct 2026: the last line of defence for player-owned files.
    if (is_player_owned(entry.path) && file_exists(dest)) {
        ctx.log("Kept your own copy of " + entry.path + ".");
        return;
    }
    make_dirs(parent_path(dest));
    const std::string gz = dest + ".part.gz";
    const std::string raw = dest + ".part";
    std::vector<std::string> urls;
    if (!entry.url.empty()) {
        urls.push_back(entry.url);
    } else {
        std::string key = entry.r2_key;
        while (!key.empty() && key.front() == '/') key.erase(key.begin());
        if (key.empty()) {
            throw InstallError(InstallError::Other, "the update list gives no address for " + entry.path);
        }
        urls = url_candidates(patch_base_url() + "/" + key, patch_mirrors(), key);
    }
    auto cleanup = [&]() {
        for (const std::string& path : {gz, raw, gz + ".download", gz + ".parts.json"}) {
            remove_file(path);
        }
    };
    // A failure with the drive nearly full is a drive problem, whatever it
    // looked like: it used to read as a damaged download.
    auto low_on_space = [&]() {
        const long long free = free_bytes(install_dir);
        return free >= 0 && free < entry.size + 16LL * 1024 * 1024;
    };
    const std::string no_room = "Not enough free disk space to update " + entry.path + ".";
    // 7 Oct 2026: a file that does not check out is fetched once
    // more from the start. A half-finished download left by a run that was
    // cut short (a crash, a power cut) is carried on from, and when the
    // release had changed in between, the two halves did not belong together:
    // the update stopped, and only worked when run a second time.
    for (int attempt = 0;; ++attempt) {
        std::string error;
        // Only a big file is worth splitting into pieces.
        if (!download_any(urls, gz, entry.size > 64LL * 1024 * 1024, progress, ctx.cancel, error)) {
            // 10 Nov 2026: cut short because apply_files is stopping
            // the update early (the connection is gone): what arrived stays,
            // and the next run carries on from it. With the drive full, the
            // space is given back instead.
            if (ctx.cancelled() && ctx.stopping_early && ctx.stopping_early->load() && !low_on_space()) {
                ctx.check_cancel();
            }
            cleanup();
            ctx.check_cancel();
            if (low_on_space()) {
                throw InstallError(InstallError::Disk, no_room);
            }
            throw InstallError(InstallError::Network, error);
        }
        std::string got;
        std::string problem;  // why this try cannot be used
        // The checksum is worked out as the file is unpacked, instead of
        // reading the unpacked file back afterwards.
        const std::string unpack_error = gunzip_file(gz, raw, &got);
        if (unpack_error.empty()) {
            if (got.empty()) {
                got = sha256_file(raw, nullptr, ctx.cancel);
            }
        } else {
            // Stored with "Content-Encoding: gzip" (build_manifest_cli.py did
            // that before 27 September 2026), a file can arrive already unpacked,
            // because Cloudflare unpacks it for a download that did not ask for
            // gzip. It is used as it is only when it is exactly the file the
            // update list names.
            got = is_sha256(entry.sha256) ? sha256_file(gz, nullptr, ctx.cancel) : std::string();
            if (got.empty() || got != entry.sha256 || !replace_file(gz, raw)) {
                problem = entry.path + ": " + unpack_error;
            } else {
                ctx.log("Note: " + entry.path + " arrived already unpacked and matches its checksum.");
            }
        }
        if (problem.empty() && got != entry.sha256) {
            problem = entry.path + " did not match its checksum (expected " + entry.sha256 + ", got " + got + ")";
        }
        if (problem.empty()) {
            break;
        }
        cleanup();
        ctx.check_cancel();
        if (low_on_space()) {
            throw InstallError(InstallError::Disk, no_room);
        }
        if (attempt == 0) {
            ctx.log("Note: " + entry.path + " did not check out; fetching it again from the start.");
            continue;
        }
        throw InstallError(InstallError::Integrity, problem);
    }
    if (!replace_file(raw, dest)) {
        const DWORD code = GetLastError();
        cleanup();
        throw InstallError(InstallError::Permission, entry.path + " could not be replaced (" + windows_error(code) +
                                                         "). Close the game and the launcher, then try again.");
    }
    if (known) {
        FileStamp stamp;
        if (file_stamp(dest, stamp)) {
            known->record(entry.path, stamp, entry.sha256, unix_now());
        }
    }
    cleanup();
}

namespace {

// 7 Oct 2026: stops an update that cannot fit before it starts,
// with a message that says so. Before, each file failed on its own part way
// through and the player was told the download was damaged. Counted: how
// much bigger the files get in all, and room to hold the biggest one twice
// (its download and its unpacked copy sit beside the old file for a moment).
void check_update_space(const std::string& install_dir, const std::vector<FileEntry>& entries)
{
    long long growth = 0;
    long long largest = 0;
    for (const FileEntry& entry : entries) {
        largest = std::max(largest, entry.size);
        const std::string path = safe_join(install_dir, entry.path);
        const long long there = path.empty() ? -1 : file_size(path);
        growth += entry.size - std::max(0LL, there);
    }
    const long long needed = std::max(0LL, growth) + 2 * largest + 32LL * 1024 * 1024;
    const long long free = free_bytes(install_dir);
    if (free >= 0 && free < needed) {
        throw InstallError(InstallError::Disk, "Not enough free disk space to update. Needed: about " +
                                                   human_size(static_cast<double>(needed)) + ". Available: " +
                                                   human_size(static_cast<double>(free)) + ".");
    }
}

}  // namespace

// Several at once. progress(done bytes, total bytes, files done, files).
void apply_files(Context& ctx, const std::vector<FileEntry>& entries, const std::string& install_dir,
                 const std::function<void(long long, long long, int, int)>& progress, FileCheckCache* known)
{
    long long total = 0;
    for (const FileEntry& entry : entries) {
        total += entry.size;
    }
    total = std::max(1LL, total);
    if (!entries.empty()) {
        check_update_space(install_dir, entries);
    }
    std::mutex lock;
    std::vector<long long> share(entries.size(), 0);
    long long done = 0;
    int completed = 0;
    std::vector<std::pair<std::string, std::string>> errors;
    // 7 Oct 2026: what kind of problem the first failed file had. Every
    // failure used to be reported as a connection problem, so a file held
    // open by the running game or a damaged download told the player to
    // check their internet. A full drive comes first, then a connection
    // problem whenever any file failed for that reason.
    InstallError::Kind first_kind = InstallError::Network;
    bool any_network = false;
    bool any_disk = false;
    // 10 Nov 2026: giving up sooner. When the internet dropped or the
    // drive filled, every file was still tried seven times on every address
    // before it counted as failed, so a big update could look frozen for a
    // quarter of an hour, or for hours. Now the update stops once
    // kNetworkFailuresInARow files in a row fail with a connection problem,
    // and at once when a file fails because the drive is full: no new file
    // is started and the downloads still going are stopped. Files already in
    // place stay where they are, so running the installer again carries on
    // from where this one stopped.
    const int kNetworkFailuresInARow = 20;
    int network_failures_in_a_row = 0;
    bool stopped_for_space = false;
    std::atomic<bool> halt(false);            // the player closed it, or stopping early
    std::atomic<bool> stopping_early(false);  // stopping early, see above
    Context inner = ctx;
    inner.cancel = &halt;
    inner.stopping_early = &stopping_early;
    auto stop_early = [&](const std::string& why) {
        // Called with the lock held.
        if (!stopping_early.load()) {
            ctx.log("Stopping the update early: " + why +
                    ". Files already in place are kept; running the installer again carries on from here.");
            stopping_early.store(true);
            halt.store(true);
        }
    };
    auto report = [&]() {
        // Called with the lock held.
        if (progress) {
            progress(std::min(done, total), total, completed, static_cast<int>(entries.size()));
        }
    };
    // 7 Oct 2026: small files first, sixteen at once, then the big
    // ones, eight at once as before. Nearly all update files are small (under
    // 1 MB), and for those the time goes on waiting for the server to answer,
    // not on the download itself.
    const long long small_file = 1024LL * 1024;
    std::vector<size_t> small_ones, big_ones;
    for (size_t i = 0; i < entries.size(); ++i) {
        (entries[i].size < small_file ? small_ones : big_ones).push_back(i);
    }
    auto run = [&](const std::vector<size_t>& order, size_t at_once) {
        size_t next = 0;
        auto worker = [&]() {
            while (!halt.load()) {
                size_t index;
                {
                    std::lock_guard<std::mutex> guard(lock);
                    if (next >= order.size()) {
                        return;
                    }
                    index = order[next++];
                }
                const FileEntry& entry = entries[index];
                try {
                    apply_file(inner, entry, install_dir, [&](long long got, long long size) {
                        std::lock_guard<std::mutex> guard(lock);
                        const long long now =
                            size > 0 ? static_cast<long long>(static_cast<double>(entry.size) * got / size) : 0;
                        done += now - share[index];
                        share[index] = now;
                        report();
                    }, known);
                } catch (const InstallError& error) {
                    std::lock_guard<std::mutex> guard(lock);
                    if (error.kind != InstallError::Cancelled) {
                        if (errors.empty()) {
                            first_kind = error.kind;
                        }
                        any_network = any_network || error.kind == InstallError::Network;
                        any_disk = any_disk || error.kind == InstallError::Disk;
                        errors.emplace_back(entry.path, error.what());
                        if (error.kind == InstallError::Disk) {
                            stopped_for_space = true;
                            stop_early("the drive is full");
                        } else if (error.kind == InstallError::Network &&
                                   ++network_failures_in_a_row >= kNetworkFailuresInARow) {
                            stop_early(std::to_string(network_failures_in_a_row) +
                                       " files in a row could not be downloaded");
                        }
                    }
                    done -= share[index];
                    share[index] = 0;
                    continue;
                } catch (const std::exception& error) {
                    // Anything else (out of memory, say) must not leave the
                    // thread, which would end the installer at once.
                    std::lock_guard<std::mutex> guard(lock);
                    if (errors.empty()) {
                        first_kind = InstallError::Other;
                    }
                    errors.emplace_back(entry.path, std::string("unexpected problem: ") + error.what());
                    done -= share[index];
                    share[index] = 0;
                    continue;
                }
                std::lock_guard<std::mutex> guard(lock);
                done += entry.size - share[index];
                share[index] = entry.size;
                ++completed;
                network_failures_in_a_row = 0;
                report();
                ctx.log("Updated: " + entry.path);
            }
        };
        std::vector<std::thread> threads;
        const size_t count = std::min<size_t>(at_once, order.size());
        std::atomic<size_t> running(count);
        for (size_t i = 0; i < count; ++i) {
            threads.emplace_back([&]() {
                worker();
                --running;
            });
        }
        // The downloads listen to `halt`, so the player closing the
        // installer is passed on to it here.
        while (running.load() > 0) {
            if (ctx.cancelled()) {
                halt.store(true);
            }
            Sleep(50);
        }
        for (std::thread& thread : threads) {
            thread.join();
        }
    };
    run(small_ones, 16);
    run(big_ones, 8);
    ctx.check_cancel();
    if (!errors.empty()) {
        const InstallError::Kind kind = any_disk ? InstallError::Disk : any_network ? InstallError::Network : first_kind;
        std::string text = std::to_string(errors.size()) + " file(s) could not be downloaded. The first was " +
                           errors.front().first + ": " + errors.front().second;
        if (stopping_early.load()) {
            text += " (Stopped early because " +
                    std::string(stopped_for_space ? "the drive is full" : "the connection was lost") + "; " +
                    std::to_string(entries.size() - static_cast<size_t>(completed)) +
                    " file(s) are left for the next run.)";
        }
        InstallError error(kind, text);
        error.stopped_early = stopping_early.load();
        throw error;
    }
}

// Removes files the release no longer has, and only those.
void apply_deletions(Context& ctx, const std::string& install_dir, const std::vector<std::string>& paths)
{
    std::set<std::string> emptied;
    for (const std::string& relative : paths) {
        if (relative == kLocalManifestName || relative == kFileCheckName) {
            continue;
        }
        const std::string target = safe_join(install_dir, relative);
        if (target.empty() || !file_exists(target)) {
            continue;
        }
        emptied.insert(parent_path(target));
        if (remove_file(target)) {
            ctx.log("Removed: " + relative);
        } else {
            ctx.log("Warning: could not remove " + relative + " (" + windows_error(GetLastError()) + ")");
        }
    }
    // Only folders these removals left empty, and only inside the install folder.
    std::vector<std::string> folders(emptied.begin(), emptied.end());
    std::sort(folders.begin(), folders.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    const std::string root = lower(install_dir) + "\\";
    for (std::string folder : folders) {
        while (starts_with(lower(folder) + "\\", root) && lower(folder) + "\\" != root) {
            if (!RemoveDirectoryW(widen(folder).c_str())) {
                break;  // not empty (or cannot be removed): leave it and its parents
            }
            folder = parent_path(folder);
        }
    }
}

}  // namespace csi
