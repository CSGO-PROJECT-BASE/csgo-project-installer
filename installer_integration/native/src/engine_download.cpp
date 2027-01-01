// ---------------------------------------------------------------------------
// Downloading the full game: finding it, fetching it, checking it, carrying on a stopped download.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

// Finds the newest full download.
ReleaseArchive fetch_release_archive(Context& ctx)
{
    ReleaseArchive archive;
    try {
        const Json config = release_config(ctx);
        std::vector<std::string> urls;
        for (const Json& item : config["full_archive_urls"].items()) {
            const std::string url = trim(item.str());
            if (!url.empty() && allowed_address(url)) {
                urls.push_back(url);
            }
        }
        const std::string main = trim(config["full_archive_url"].str());
        if (!main.empty() && allowed_address(main) && std::find(urls.begin(), urls.end(), main) == urls.end()) {
            urls.insert(urls.begin(), main);
        }
        for (const Json& item : config["full_archive_public_mirrors"].items()) {
            const std::string url = trim(item.str());
            if (!url.empty() && allowed_address(url) && std::find(urls.begin(), urls.end(), url) == urls.end()) {
                urls.push_back(url);
            }
        }
        if (!urls.empty()) {
            archive.urls = urls;
            archive.sha256 = lower_hex(config["full_archive_sha256"].str());
            archive.size = config["full_archive_size"].integer(0);
            archive.version = config["version"].str("unknown");
            ctx.log("Newest release: " + archive.version);
        }
    } catch (const InstallError& error) {
        if (error.kind == InstallError::Cancelled) {
            throw;
        }
        ctx.log(std::string("Warning: the release list could not be read (") + error.what() +
                "). Using the built-in address.");
    }
    if (archive.urls.empty()) {
        archive.urls = {full_archive_base_url() + "/" + url_quote("CsgoProject-1.0.0.7z")};
    }
    // Every address: the listed ones, mirrors from the environment, then the
    // same file on our own domain and on r2.dev; r2.dev always last.
    std::vector<std::string> candidates = url_candidates(archive.urls[0], std::vector<std::string>(archive.urls.begin() + 1,
                                                                                                   archive.urls.end()),
                                                         std::string());
    for (const std::string& mirror : env_list("CS_FULL_ARCHIVE_PUBLIC_MIRRORS")) {
        candidates.push_back(mirror);
    }
    const std::string key = url_object_name(archive.urls[0]);
    if (!key.empty()) {
        for (const std::string& base : {full_archive_base_url(), full_archive_dev_url()}) {
            candidates.push_back(strip_slash(base) + "/" + url_quote(key));
        }
    }
    archive.urls = prioritise(candidates);
    archive.filename = key.empty() ? "CsgoProject.7z" : key;
    if (!ends_with(lower(archive.filename), ".7z")) {
        archive.filename += ".7z";
    }
    // Only a plain file name is used on disk.
    for (char& c : archive.filename) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            c = '_';
        }
    }
    return archive;
}

// ---------------------------------------------------------------------------
// The full download
// ---------------------------------------------------------------------------
// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void download_archive(Context& ctx, const std::vector<std::string>& urls, const std::string& dest,
                      const ProgressFn& progress, std::string* sha256)
{
    std::string error;
    std::string used;
    if (sha256) {
        sha256->clear();  // curl, the last resort below, does not work one out
    }
    if (download_any(urls, dest, true, progress, ctx.cancel, error, &used, sha256)) {
        if (used != urls.front()) {
            ctx.log("Downloaded from another address: " + used);
        }
    } else {
        ctx.check_cancel();
        ctx.log("Warning: " + error);
        // Last resort: Windows' own curl.exe, which gets through some
        // networks, proxies and antivirus set-ups that nothing else does.
        std::vector<std::string> curl_errors;
        bool ok = false;
        if (curl_available()) {
            ctx.log("Trying Windows' own downloader (curl) instead.");
            for (const std::string& url : urls) {
                std::string curl_error;
                if (download_with_curl(url, dest, progress, ctx.cancel, curl_error)) {
                    ok = true;
                    break;
                }
                ctx.check_cancel();
                curl_errors.push_back(url + " - " + curl_error);
            }
        }
        if (!ok) {
            std::string message = "Unable to download the game files.\n\n" + error;
            if (!curl_errors.empty()) {
                message += "\n\nWindows' own downloader was also tried:";
                for (const std::string& line : curl_errors) {
                    message += "\n  " + line;
                }
            }
            throw InstallError(InstallError::Network, message);
        }
    }
    if (file_size(dest) <= 0) {
        throw InstallError(InstallError::Integrity, "the download did not save correctly");
    }
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void verify_archive(Context& ctx, const std::string& path, const std::string& sha256, long long size,
                    const ProgressFn& progress, const std::string& streamed)
{
    const long long actual = file_size(path);
    if (actual < 0) {
        throw InstallError(InstallError::Integrity, "the downloaded file is missing");
    }
    if (size > 0 && actual != size) {
        throw InstallError(InstallError::Integrity, "the download is the wrong size (expected " + with_commas(size) +
                                                        " bytes, got " + with_commas(actual) + ")");
    }
    if (!sha256.empty()) {
        if (!is_sha256(sha256)) {
            ctx.log("Warning: the release gives an unreadable checksum, so the download is checked by size only.");
            return;
        }
        if (!streamed.empty()) {
            // Worked out from the same file while it downloaded: the same
            // check, without reading many GB back from the drive.
            if (streamed != sha256) {
                throw InstallError(InstallError::Integrity, "the download's checksum does not match (expected " +
                                                                sha256 + ", got " + streamed + ")");
            }
            ctx.log("The download's checksum was checked while it downloaded.");
            return;
        }
        const std::string got = sha256_file(path, progress, ctx.cancel);
        ctx.check_cancel();
        if (got.empty()) {
            throw InstallError(InstallError::Disk, "the download could not be read back from the drive");
        }
        if (got != sha256) {
            throw InstallError(InstallError::Integrity, "the download's checksum does not match (expected " + sha256 +
                                                            ", got " + got + ")");
        }
    }
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
bool archive_already_downloaded(const std::string& archive_path, const std::string& object_key)
{
    std::string text;
    if (!read_file(archive_path + ".complete", text)) {
        return false;
    }
    const Json marker = Json::parse(text);
    return marker["object"].str() == object_key && marker["size"].integer(-1) == file_size(archive_path) &&
           file_size(archive_path) > 0;
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void mark_archive_downloaded(const std::string& archive_path, const std::string& object_key)
{
    write_file_atomic(archive_path + ".complete", "{\"object\":" + Json::quote(object_key) +
                                                      ",\"size\":" + std::to_string(file_size(archive_path)) + "}");
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void discard_archive(const std::string& archive_path)
{
    for (const char* suffix : {"", ".complete", ".download", ".parts.json", ".curl"}) {
        remove_file(archive_path + suffix);
    }
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
long long pending_download_bytes(const std::string& install_dir)
{
    const std::string folder = staging_dir(install_dir, false);
    long long total = 0;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(widen(join_path(folder, "*")).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return 0;
    }
    do {
        const std::string name = lower(narrow(data.cFileName));
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            (ends_with(name, ".7z") || ends_with(name, ".download") || ends_with(name, ".curl"))) {
            long long size = (static_cast<long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            // A piece-by-piece download is made full size at the start: count
            // only the pieces that have arrived.
            if (ends_with(name, ".download")) {
                std::string text;
                const std::string archive = join_path(folder, narrow(data.cFileName));
                if (read_file(archive.substr(0, archive.size() - 9) + ".parts.json", text)) {
                    const Json parts = Json::parse(text);
                    const long long chunk = parts["chunk"].integer(0);
                    long long have = chunk * static_cast<long long>(parts["done"].size());
                    for (const auto& item : parts["partial"].members()) {
                        have += item.second.integer(0);
                    }
                    size = std::min(size, have);
                } else {
                    size = 0;
                }
            }
            total = std::max(total, size);
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return total;
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
long long release_download_size()
{
    // How big the full download is, for the space note before installing.
    Context quiet;
    quiet.log = [](const std::string&) {};
    try {
        const ReleaseArchive archive = fetch_release_archive(quiet);
        if (archive.size > 0) {
            return archive.size;
        }
        long long total = 0;
        bool ranges = false;
        NetError error;
        for (size_t i = 0; i < archive.urls.size() && i < 2; ++i) {
            if (probe_size(archive.urls[i], total, ranges, error) && total > 0) {
                return total;
            }
        }
    } catch (const InstallError&) {
    }
    return 0;
}

}  // namespace csi
