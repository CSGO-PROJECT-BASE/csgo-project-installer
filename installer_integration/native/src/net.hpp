// Downloads, through Windows' own HTTP stack (WinHTTP). That gives the
// installer Windows' certificate store (so antivirus and school or work
// networks that inspect HTTPS are trusted, as in a browser) and Windows'
// proxy settings, with nothing bundled.
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace csi {

using Progress = std::function<void(long long done, long long total)>;

// The result of a failed network call, in plain words, plus whether trying
// again (or another address) could help.
struct NetError {
    std::string text;
    int http_status = 0;  // 0 when the request never got an answer
    bool fatal = false;   // 401/403/404: the address itself is wrong
    bool dns = false;     // the host name could not be found
};

void net_init(const std::string& user_agent);

// A small file (release_config.json, manifest.json): the whole body.
bool http_get_text(const std::string& url, std::string& body, NetError& error, int attempts = 3);

// The object's size and whether the server hands out parts of it.
bool probe_size(const std::string& url, long long& total, bool& ranges, NetError& error);

// One file, one connection, carrying on from what is already in `path`.
bool download_sequential(const std::string& url, const std::string& path, const Progress& progress,
                         const std::atomic<bool>* cancel, NetError& error);

// A big file in pieces over several connections, resumable across runs
// (<path>.download holds the data, <path>.parts.json which pieces are done).
// With `sha256`, the file's SHA-256 is worked out while it downloads, so it
// need not be read again afterwards. It is left empty when that was not
// possible (a download in one piece, say): then check the file as before.
bool download_big(const std::string& url, const std::string& path, const Progress& progress,
                  const std::atomic<bool>* cancel, NetError& error, std::string* sha256 = nullptr);

// Tries each address in turn. `big` picks download_big over download_sequential.
bool download_any(const std::vector<std::string>& urls, const std::string& path, bool big,
                  const Progress& progress, const std::atomic<bool>* cancel, std::string& error,
                  std::string* used_url = nullptr, std::string* sha256 = nullptr);

// Last resort: Windows' own curl.exe (Windows 10 1803 and later). When the
// normal lookup of the server's name fails or looks blocked, the address is
// found through public DNS over HTTPS and handed to curl with --resolve, so
// the certificate is still checked against the real name.
bool curl_available();
bool download_with_curl(const std::string& url, const std::string& path, const Progress& progress,
                        const std::atomic<bool>* cancel, std::string& error);

// A JSON request that waits for the answer (problem reports).
bool http_post_json(const std::string& url, const std::string& json, std::string& reply_body, int& status,
                    NetError& error);

// For the details file: can each address be looked up and reached?
std::vector<std::string> connection_check(const std::vector<std::string>& urls);

// Fire and forget (install reports). Never blocks, never fails loudly.
void post_json_async(const std::string& url, const std::string& json);

// The player's download speed limit in bytes a second, shared by every
// connection; 0 for none. Can be changed while a download runs.
void net_set_speed_limit(long long bytes_per_second);
long long net_speed_limit();

// Helper processes (curl) started by these calls are put in this job so
// they end when the installer does.
void net_set_job(void* job_handle);

}  // namespace csi
