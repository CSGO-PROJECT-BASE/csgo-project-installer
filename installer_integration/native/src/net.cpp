// winsock2 has to come before anything that pulls in windows.h.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "net.hpp"

#include "json.hpp"
#include "util.hpp"

#include <winhttp.h>

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace csi {

namespace {

HINTERNET g_session = nullptr;
std::wstring g_agent = L"CS:GO Project Installer";
HANDLE g_job = nullptr;
std::mutex g_session_mutex;

constexpr long long kChunkBytes = 32LL * 1024 * 1024;

// The player's speed limit, shared by every connection (0 = none).
std::atomic<long long> g_speed_limit{0};
std::mutex g_bucket_mutex;
double g_bucket_time = 0;
double g_bucket_bytes = 0;

// Waits as long as needed so that, all connections together, no more than the
// limit arrives each second. Takes effect at once when the limit changes.
void throttle(DWORD bytes, const std::atomic<bool>* cancel)
{
    const long long limit = g_speed_limit.load();
    if (limit <= 0) {
        return;
    }
    double wait = 0;
    {
        std::lock_guard<std::mutex> lock(g_bucket_mutex);
        const double now = now_seconds();
        if (g_bucket_time == 0) {
            g_bucket_time = now;
            g_bucket_bytes = static_cast<double>(limit);
        }
        // At most one second's worth saved up, so a pause is not followed by a burst.
        g_bucket_bytes = std::min(static_cast<double>(limit), g_bucket_bytes + (now - g_bucket_time) * limit);
        g_bucket_time = now;
        g_bucket_bytes -= bytes;
        if (g_bucket_bytes < 0) {
            wait = -g_bucket_bytes / limit;
        }
    }
    const double until = now_seconds() + wait;
    while (now_seconds() < until) {
        if ((cancel && cancel->load()) || g_speed_limit.load() != limit) {
            return;
        }
        Sleep(static_cast<DWORD>(std::min(50.0, std::max(1.0, (until - now_seconds()) * 1000))));
    }
}
constexpr int kConnections = 8;
constexpr int kChunkAttempts = 6;

// 7 Oct 2026: the newer way of talking to the server (HTTP/2) for
// small files, where many requests share one connection instead of each
// waiting its turn. It is only asked for on the first try of a file, never
// for the big download in pieces (eight separate connections are faster for
// that), and Windows goes back to the old way by itself when the server or
// the network in between does not do it. If it fails three times running
// with no answer at all, it is left off for the rest of this run.
std::atomic<int> g_http2_strikes{0};

bool http2_wanted()
{
    return g_http2_strikes.load() < 3;
}

void http2_result(bool answered)
{
    if (answered) {
        g_http2_strikes = 0;
    } else {
        ++g_http2_strikes;
    }
}

struct Url {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 443;
    bool https = true;
};

// Takes a web address apart.
bool crack(const std::string& url, Url& out)
{
    std::wstring wide = widen(url);
    URL_COMPONENTS parts = {};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[512] = {0};
    std::vector<wchar_t> path(8192), extra(8192);
    parts.lpszHostName = host;
    parts.dwHostNameLength = 512;
    parts.lpszUrlPath = path.data();
    parts.dwUrlPathLength = static_cast<DWORD>(path.size());
    parts.lpszExtraInfo = extra.data();
    parts.dwExtraInfoLength = static_cast<DWORD>(extra.size());
    if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) {
        return false;
    }
    out.host.assign(host, parts.dwHostNameLength);
    out.path.assign(path.data(), parts.dwUrlPathLength);
    out.path.append(extra.data(), parts.dwExtraInfoLength);
    if (out.path.empty()) {
        out.path = L"/";
    }
    out.port = parts.nPort;
    out.https = parts.nScheme == INTERNET_SCHEME_HTTPS;
    return !out.host.empty();
}

// Says a Windows network error in plain words.
std::string explain_winhttp(DWORD code)
{
    switch (code) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return "the download server's name could not be found (a DNS problem)";
    case ERROR_WINHTTP_CANNOT_CONNECT:
        return "the download server could not be reached";
    case ERROR_WINHTTP_TIMEOUT:
        return "the connection timed out";
    case ERROR_WINHTTP_CONNECTION_ERROR:
        return "the connection was dropped";
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_INVALID_CA:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
    case ERROR_WINHTTP_SECURE_CERT_REV_FAILED:
        return "the secure connection was refused (often antivirus or a network filter)";
    case ERROR_WINHTTP_OPERATION_CANCELLED:
        return "the download was stopped";
    default:
        return windows_error(code);
    }
}

// The one connection every download shares.
HINTERNET session()
{
    std::lock_guard<std::mutex> lock(g_session_mutex);
    if (g_session) {
        return g_session;
    }
    // Windows 8.1 and later: the system's proxy settings, including
    // automatic proxy scripts.
    g_session = WinHttpOpen(g_agent.c_str(), 4 /* WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY */, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0);
    if (!g_session) {
        g_session = WinHttpOpen(g_agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
        // Older fallback: a fixed proxy set in Windows' Internet Options.
        WINHTTP_CURRENT_USER_IE_PROXY_CONFIG ie = {};
        if (g_session && WinHttpGetIEProxyConfigForCurrentUser(&ie)) {
            if (ie.lpszProxy) {
                WINHTTP_PROXY_INFO proxy = {};
                proxy.dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
                proxy.lpszProxy = ie.lpszProxy;
                proxy.lpszProxyBypass = ie.lpszProxyBypass;
                WinHttpSetOption(g_session, WINHTTP_OPTION_PROXY, &proxy, sizeof(proxy));
            }
            if (ie.lpszAutoConfigUrl) GlobalFree(ie.lpszAutoConfigUrl);
            if (ie.lpszProxy) GlobalFree(ie.lpszProxy);
            if (ie.lpszProxyBypass) GlobalFree(ie.lpszProxyBypass);
        }
    }
    if (g_session) {
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | 0x00002000 /* TLS 1.3 */;
        if (!WinHttpSetOption(g_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1;
            WinHttpSetOption(g_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
        }
        DWORD connections = 16;
        WinHttpSetOption(g_session, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &connections, sizeof(connections));
        // Try IPv4 alongside IPv6 ("fast fallback", as browsers do). On a PC
        // whose IPv6 is switched on but goes nowhere, Windows otherwise waits
        // about 21 seconds on each IPv6 address before it tries IPv4, and the
        // installer opens many connections. Measured on 23 September 2026:
        // 0.7 seconds over IPv4, 21.3 over IPv6, same PC, same file.
        // Windows 11 and Server 2022 and later; older Windows ignores it.
        BOOL fast_fallback = TRUE;
        WinHttpSetOption(g_session, 140 /* WINHTTP_OPTION_IPV6_FAST_FALLBACK */, &fast_fallback,
                         sizeof(fast_fallback));
    }
    return g_session;
}

struct Reply {
    DWORD status = 0;
    long long content_length = -1;
    std::string content_range;
};

std::string query_header(HINTERNET request, DWORD level, const wchar_t* name)
{
    DWORD size = 0;
    WinHttpQueryHeaders(request, level, name, WINHTTP_NO_OUTPUT_BUFFER, &size, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) {
        return std::string();
    }
    std::vector<wchar_t> buffer(size / sizeof(wchar_t) + 1);
    if (!WinHttpQueryHeaders(request, level, name, buffer.data(), &size, WINHTTP_NO_HEADER_INDEX)) {
        return std::string();
    }
    return narrow(std::wstring(buffer.data(), size / sizeof(wchar_t)));
}

// One HTTP exchange. The body is handed to `sink` as it arrives; the sink
// returns false to stop early.
bool request(const std::wstring& method, const std::string& url, const std::wstring& headers,
             const std::string& body, Reply& reply, const std::function<bool(const char*, DWORD)>& sink,
             NetError& error, int receive_timeout_ms = 60000, const std::atomic<bool>* cancel = nullptr,
             int connect_timeout_ms = 30000, bool http2 = false)
{
    reply = Reply();
    error = NetError();
    Url u;
    if (!crack(url, u)) {
        error.text = "the download address is not valid: " + url;
        error.fatal = true;
        return false;
    }
    HINTERNET s = session();
    if (!s) {
        error.text = "Windows' internet component could not start: " + windows_error(GetLastError());
        return false;
    }
    HINTERNET connect = WinHttpConnect(s, u.host.c_str(), u.port, 0);
    if (!connect) {
        error.text = explain_winhttp(GetLastError());
        return false;
    }
    HINTERNET req = WinHttpOpenRequest(connect, method.c_str(), u.path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, u.https ? WINHTTP_FLAG_SECURE : 0);
    bool ok = false;
    if (req) {
        WinHttpSetTimeouts(req, connect_timeout_ms, connect_timeout_ms, 30000, receive_timeout_ms);
        if (http2 && u.https) {
            // WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL with WINHTTP_PROTOCOL_FLAG_HTTP2,
            // spelt out so any Windows SDK builds it. A Windows that does not
            // know the option refuses it, and the request goes the old way.
            DWORD protocols = 0x1;
            WinHttpSetOption(req, 133, &protocols, sizeof(protocols));
        }
        std::wstring all_headers = L"Accept-Encoding: identity\r\n" + headers;
        ok = WinHttpSendRequest(req, all_headers.c_str(), static_cast<DWORD>(all_headers.size()),
                                body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
                                static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) &&
             WinHttpReceiveResponse(req, nullptr);
        if (ok) {
            DWORD status = 0;
            DWORD size = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &size, WINHTTP_NO_HEADER_INDEX);
            reply.status = status;
            const std::string length = query_header(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX);
            if (!length.empty()) {
                reply.content_length = std::strtoll(length.c_str(), nullptr, 10);
            }
            reply.content_range = query_header(req, WINHTTP_QUERY_CUSTOM, L"Content-Range");
            std::vector<char> buffer(256 * 1024);
            while (true) {
                if (cancel && cancel->load()) {
                    error.text = "the download was stopped";
                    ok = false;
                    break;
                }
                DWORD got = 0;
                if (!WinHttpReadData(req, buffer.data(), static_cast<DWORD>(buffer.size()), &got)) {
                    error.text = explain_winhttp(GetLastError());
                    ok = false;
                    break;
                }
                if (got == 0) {
                    break;
                }
                throttle(got, cancel);
                if (sink && !sink(buffer.data(), got)) {
                    break;
                }
            }
        } else {
            const DWORD code = GetLastError();
            error.text = explain_winhttp(code);
            error.dns = code == ERROR_WINHTTP_NAME_NOT_RESOLVED;
        }
        WinHttpCloseHandle(req);
    } else {
        error.text = explain_winhttp(GetLastError());
    }
    WinHttpCloseHandle(connect);
    if (ok && reply.status >= 400) {
        error.http_status = static_cast<int>(reply.status);
        error.fatal = reply.status == 401 || reply.status == 403 || reply.status == 404 || reply.status == 410;
        error.text = "the server answered " + std::to_string(reply.status) +
                     (reply.status == 404 ? " (the file was not found)" : "");
    }
    return ok;
}

bool parse_content_range(const std::string& value, long long& start, long long& end, long long& total)
{
    // "bytes 0-99/1234" (or "bytes */1234" on a 416)
    start = end = total = -1;
    const std::string v = lower(trim(value));
    if (!starts_with(v, "bytes ")) {
        return false;
    }
    const size_t slash = v.find('/');
    if (slash == std::string::npos) {
        return false;
    }
    const std::string range = v.substr(6, slash - 6);
    const std::string size = v.substr(slash + 1);
    if (size != "*") {
        total = std::strtoll(size.c_str(), nullptr, 10);
    }
    if (range == "*") {
        return true;
    }
    const size_t dash = range.find('-');
    if (dash == std::string::npos) {
        return false;
    }
    start = std::strtoll(range.substr(0, dash).c_str(), nullptr, 10);
    end = std::strtoll(range.substr(dash + 1).c_str(), nullptr, 10);
    return true;
}

std::string object_key(const std::string& url)
{
    std::string path = url;
    const size_t query = path.find('?');
    if (query != std::string::npos) {
        path = path.substr(0, query);
    }
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

void sleep_ms(int ms, const std::atomic<bool>* cancel)
{
    for (int waited = 0; waited < ms; waited += 100) {
        if (cancel && cancel->load()) {
            return;
        }
        Sleep(100);
    }
}

// Which pieces of a big download are on disk (see download_big).
class ChunkState {
public:
    ChunkState(const std::string& dest, const std::string& key, long long total)
        : path_(dest + ".parts.json"), data_path_(dest + ".download"), key_(key), total_(total)
    {
        std::string text;
        if (read_file(path_, text)) {
            const Json saved = Json::parse(text);
            if (saved["total"].integer() == total && saved["chunk"].integer() == kChunkBytes &&
                saved["object"].str() == key && file_size(data_path_) == total) {
                for (const Json& index : saved["done"].items()) {
                    done_.insert(index.integer());
                }
                // Pieces part way through when the download stopped.
                for (const auto& item : saved["partial"].members()) {
                    const long long index = std::strtoll(item.first.c_str(), nullptr, 10);
                    const long long bytes = item.second.integer(0);
                    if (bytes > 0 && bytes < kChunkBytes && !done_.count(index)) {
                        partial_[index] = bytes;
                    }
                }
            }
        }
    }

    bool resuming() const { return !done_.empty() || !partial_.empty(); }

    long long partial(long long index)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = partial_.find(index);
        return found == partial_.end() ? 0 : found->second;
    }

    void set_partial(long long index, long long bytes)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (bytes > 0) {
            partial_[index] = bytes;
        } else {
            partial_.erase(index);
        }
    }
    bool is_done(long long index) const { return done_.count(index) != 0; }
    size_t count() const { return done_.size(); }
    // is_done() for use while the download runs (other threads mark pieces).
    bool done_now(long long index)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return done_.count(index) != 0;
    }

    void mark(long long index)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        done_.insert(index);
        partial_.erase(index);
        const double now = now_seconds();
        if (now - last_save_ >= 1.0) {
            last_save_ = now;
            save_locked();
        }
    }

    void save()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        save_locked();
    }

    void remove() { remove_file(path_); }

private:
    void save_locked()
    {
        std::string text = "{\"total\":" + std::to_string(total_) + ",\"chunk\":" + std::to_string(kChunkBytes) +
                           ",\"object\":" + Json::quote(key_) + ",\"done\":[";
        bool first = true;
        for (const long long index : done_) {
            text += (first ? "" : ",") + std::to_string(index);
            first = false;
        }
        text += "],\"partial\":{";
        first = true;
        for (const auto& item : partial_) {
            text += (first ? "\"" : ",\"") + std::to_string(item.first) + "\":" + std::to_string(item.second);
            first = false;
        }
        text += "}}";
        write_file_atomic(path_, text);
    }

    std::string path_;
    std::string data_path_;
    std::string key_;
    long long total_;
    std::set<long long> done_;
    std::map<long long, long long> partial_;
    std::mutex mutex_;
    double last_save_ = 0;
};

// Works out the SHA-256 of a download in pieces while it runs. It
// follows the pieces in order as they are finished, reading each back from
// the file just after it was written, while Windows usually still has it in
// memory. So the whole download (many GB) is not read again at the end.
class ChunkHasher {
public:
    ChunkHasher(const std::string& path, ChunkState& state, long long total, long long count)
        : path_(path), state_(state), total_(total), count_(count)
    {
        thread_ = std::thread([this]() { run(); });
    }
    ~ChunkHasher() { stop(); }

    // How much is left to read.
    long long behind() const { return total_ - hashed_.load(); }

    // Waits for it to reach the end. The checksum, or "" if it could not.
    std::string finish()
    {
        if (thread_.joinable()) {
            thread_.join();
        }
        return result_;
    }

    // Stops without a checksum (a download that did not finish, or one it
    // is too far behind on).
    void stop()
    {
        stop_ = true;
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    void run()
    {
        // Anything unexpected: no checksum, and the file is checked afterwards as before.
        try {
            HANDLE file = CreateFileW(widen(path_).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (file == INVALID_HANDLE_VALUE) {
                return;
            }
            const DWORD piece = 4 * 1024 * 1024;
            std::unique_ptr<char[]> buffer(new char[piece]);
            Sha256Stream hasher;
            long long index = 0;
            bool failed = false;
            while (index < count_ && !failed && !stop_.load()) {
                if (!state_.done_now(index)) {
                    Sleep(20);
                    continue;
                }
                const long long start = index * kChunkBytes;
                const long long end = std::min(total_, start + kChunkBytes);
                for (long long at = start; at < end && !stop_.load();) {
                    const DWORD want = static_cast<DWORD>(std::min<long long>(piece, end - at));
                    OVERLAPPED where = {};
                    where.Offset = static_cast<DWORD>(at & 0xffffffff);
                    where.OffsetHigh = static_cast<DWORD>(at >> 32);
                    DWORD got = 0;
                    if (!ReadFile(file, buffer.get(), want, &got, &where) || got != want) {
                        failed = true;
                        break;
                    }
                    hasher.update(buffer.get(), got);
                    at += got;
                    hashed_ = at;
                }
                ++index;
            }
            CloseHandle(file);
            if (!failed && !stop_.load() && index == count_ && hashed_.load() == total_) {
                result_ = hasher.finish();
            }
        } catch (...) {
            result_.clear();
        }
    }

    std::string path_;
    ChunkState& state_;
    long long total_;
    long long count_;
    std::atomic<bool> stop_{false};
    std::atomic<long long> hashed_{0};
    std::string result_;
    std::thread thread_;
};

// Downloads a big file in pieces, several at a time, and goes on where it
// stopped.
bool download_chunks(const std::string& url, const std::string& dest, long long total, const Progress& progress,
                     const std::atomic<bool>* cancel, NetError& error, std::string* sha256 = nullptr)
{
    const std::string part_path = dest + ".download";
    ChunkState state(dest, object_key(url), total);
    const long long count = (total + kChunkBytes - 1) / kChunkBytes;

    if (!state.resuming()) {
        HANDLE file = CreateFileW(widen(part_path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            error.text = "the download could not be saved: " + windows_error(GetLastError());
            return false;
        }
        LARGE_INTEGER size;
        size.QuadPart = total;
        const bool sized = SetFilePointerEx(file, size, nullptr, FILE_BEGIN) && SetEndOfFile(file);
        const DWORD code = GetLastError();
        CloseHandle(file);
        if (!sized) {
            error.text = "there is not room for the download on this drive: " + windows_error(code);
            return false;
        }
    }

    std::deque<long long> pending;
    long long already = 0;
    for (long long i = 0; i < count; ++i) {
        if (state.is_done(i)) {
            already += std::min(kChunkBytes, total - i * kChunkBytes);
        } else {
            already += state.partial(i);
            pending.push_back(i);
        }
    }
    std::mutex lock;
    std::map<long long, int> failures;
    std::vector<NetError> fatal;
    long long done_bytes = already;
    if (progress) {
        progress(done_bytes, total);
    }
    // Stopped (and waited for) on every way out of here.
    std::unique_ptr<ChunkHasher> hasher;
    if (sha256) {
        hasher.reset(new ChunkHasher(part_path, state, total, count));
    }

    auto add_progress = [&](long long delta) {
        std::lock_guard<std::mutex> guard(lock);
        done_bytes += delta;
        if (progress) {
            progress(done_bytes, total);
        }
    };

    auto worker = [&]() {
        HANDLE file = CreateFileW(widen(part_path).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            std::lock_guard<std::mutex> guard(lock);
            NetError e;
            e.text = "the download file could not be opened: " + windows_error(GetLastError());
            fatal.push_back(e);
            return;
        }
        // An exception leaving this thread would end the installer at once:
        // anything unexpected stops the download with a message instead.
        try {
        while (true) {
            long long index = -1;
            {
                std::lock_guard<std::mutex> guard(lock);
                if (!fatal.empty() || pending.empty() || (cancel && cancel->load())) {
                    break;
                }
                index = pending.front();
                pending.pop_front();
            }
            const long long chunk_start = index * kChunkBytes;
            const long long end = std::min(total, chunk_start + kChunkBytes) - 1;
            // A piece stopped part way carries on from where it got to.
            long long have = state.partial(index);
            if (have >= end - chunk_start + 1) {
                have = 0;  // a record that says the whole piece: fetch it again rather than trust it
                state.set_partial(index, 0);
            }
            const long long start = chunk_start + have;
            const long long expected = end - start + 1;
            long long received = 0;
            bool wrong_part = false;
            Reply reply;
            NetError e;
            const std::wstring range = L"Range: bytes=" + std::to_wstring(start) + L"-" + std::to_wstring(end) + L"\r\n";
            bool checked = false;
            const bool ok = request(L"GET", url, range, std::string(), reply,
                [&](const char* data, DWORD size) {
                    if (!checked) {
                        checked = true;
                        long long s = -1, en = -1, t = -1;
                        if (reply.status >= 400) {
                            return false;  // an error page: a failed try, and what is on disk stays good
                        }
                        if (reply.status != 206 || !parse_content_range(reply.content_range, s, en, t) ||
                            s != start || en != end || t != total) {
                            wrong_part = true;
                            return false;
                        }
                    }
                    const long long room = expected - received;
                    const DWORD take = static_cast<DWORD>(std::min<long long>(room, size));
                    if (take == 0) {
                        return false;
                    }
                    OVERLAPPED at = {};
                    at.Offset = static_cast<DWORD>((start + received) & 0xffffffff);
                    at.OffsetHigh = static_cast<DWORD>((start + received) >> 32);
                    DWORD written = 0;
                    if (!WriteFile(file, data, take, &written, &at) || written != take) {
                        return false;
                    }
                    received += take;
                    add_progress(take);
                    return true;
                },
                e, 30000, cancel);
            if (ok && !wrong_part && received == expected && e.http_status == 0) {
                state.mark(index);
                continue;
            }
            if (wrong_part) {
                // Nothing of what came can be trusted: this piece starts again.
                add_progress(-(received + have));
                state.set_partial(index, 0);
            } else {
                // What arrived is written in place and kept.
                state.set_partial(index, have + received);
            }
            std::unique_lock<std::mutex> guard(lock);
            if (cancel && cancel->load()) {
                break;
            }
            if (e.fatal) {
                fatal.push_back(e);
                break;
            }
            if (wrong_part) {
                e.text = "the server sent the wrong part of the file";
            } else if (e.text.empty()) {
                e.text = "a part of the download ended early";
            }
            const int attempts = ++failures[index];
            if (attempts >= kChunkAttempts) {
                fatal.push_back(e);
                break;
            }
            pending.push_back(index);
            guard.unlock();
            sleep_ms(std::min(10000, 1500 * attempts), cancel);
        }
        } catch (const std::exception& unexpected) {
            std::lock_guard<std::mutex> guard(lock);
            NetError e;
            e.text = std::string("the download stopped unexpectedly (") + unexpected.what() + ")";
            fatal.push_back(e);
        }
        CloseHandle(file);
    };

    std::vector<std::thread> threads;
    const long long workers = std::min<long long>(kConnections, std::max<long long>(1, count));
    for (long long i = 0; i < workers; ++i) {
        threads.emplace_back(worker);
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    state.save();

    if (cancel && cancel->load()) {
        error.text = "the download was stopped";
        return false;
    }
    if (!fatal.empty()) {
        error = fatal.front();
        return false;
    }
    if (static_cast<long long>(state.count()) != count || file_size(part_path) != total) {
        error.text = "the download is incomplete";
        return false;
    }
    if (hasher) {
        // Usually only the last few pieces are left to read. When it is far
        // behind (a download carried on from an earlier run, say), the normal
        // check afterwards does it instead, with its progress on screen.
        if (hasher->behind() > 1024LL * 1024 * 1024) {
            hasher->stop();
        } else {
            *sha256 = hasher->finish();
        }
        hasher.reset();  // its handle on the file must be closed before the file is moved
    }
    remove_file(dest);
    if (!replace_file(part_path, dest)) {
        error.text = "the finished download could not be moved into place: " + windows_error(GetLastError());
        return false;
    }
    state.remove();
    if (progress) {
        progress(total, total);
    }
    return true;
}

// Starts a program without a window and catches what it says.
HANDLE start_hidden_process(const std::wstring& command_line, HANDLE output_write)
{
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    if (output_write) {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = output_write;
        startup.hStdError = output_write;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }
    PROCESS_INFORMATION info = {};
    std::wstring mutable_line = command_line;
    if (!CreateProcessW(nullptr, &mutable_line[0], nullptr, nullptr, output_write ? TRUE : FALSE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup, &info)) {
        return nullptr;
    }
    if (g_job) {
        AssignProcessToJobObject(g_job, info.hProcess);
    }
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    return info.hProcess;
}

std::string curl_path()
{
    const std::string path = join_path(system_dir(false), "curl.exe");
    return file_exists(path) ? path : std::string();
}

// Which version of curl is on this PC.
std::pair<int, int> curl_version(const std::string& curl)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) {
        return {0, 0};
    }
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    HANDLE process = start_hidden_process(quote_arg(curl) + L" --version", write_end);
    CloseHandle(write_end);
    std::string output;
    if (process) {
        char buffer[4096];
        DWORD got = 0;
        while (ReadFile(read_end, buffer, sizeof(buffer), &got, nullptr) && got) {
            output.append(buffer, got);
        }
        WaitForSingleObject(process, 10000);
        CloseHandle(process);
    }
    CloseHandle(read_end);
    int major = 0, minor = 0;
    if (std::sscanf(output.c_str(), "curl %d.%d", &major, &minor) != 2) {
        return {0, 0};
    }
    return {major, minor};
}

// Winsock is started once, whichever of the two callers below comes first.
void start_winsock()
{
    static std::once_flag started;
    std::call_once(started, []() {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    });
}

bool blocked_address(const in_addr& address)
{
    const unsigned char* b = reinterpret_cast<const unsigned char*>(&address);
    return b[0] == 0 || b[0] == 10 || b[0] == 127 || (b[0] == 169 && b[1] == 254) ||
           (b[0] == 172 && b[1] >= 16 && b[1] <= 31) || (b[0] == 192 && b[1] == 168) || b[0] >= 224;
}

}  // namespace

void net_init(const std::string& user_agent)
{
    g_agent = widen(user_agent);
}

void net_set_speed_limit(long long bytes_per_second)
{
    g_speed_limit = std::max(0LL, bytes_per_second);
}

long long net_speed_limit()
{
    return g_speed_limit.load();
}

void net_set_job(void* job_handle)
{
    g_job = static_cast<HANDLE>(job_handle);
}

// A small file (release_config.json, manifest.json): the whole body.
bool http_get_text(const std::string& url, std::string& body, NetError& error, int attempts)
{
    for (int attempt = 0; attempt < attempts; ++attempt) {
        body.clear();
        Reply reply;
        const bool http2 = attempt == 0 && http2_wanted();
        const bool ok = request(L"GET", url, std::wstring(), std::string(), reply,
                                [&](const char* data, DWORD size) {
                                    body.append(data, size);
                                    return body.size() < 256u * 1024 * 1024;
                                },
                                error, 30000, nullptr, 30000, http2);
        if (http2) {
            http2_result(reply.status != 0);
        }
        if (ok && reply.status == 200) {
            return true;
        }
        if (error.fatal) {
            return false;
        }
        if (attempt + 1 < attempts) {
            Sleep(1000 * (attempt + 1));  // not after the last try: nothing follows it
        }
    }
    return false;
}

// The object's size and whether the server hands out parts of it.
bool probe_size(const std::string& url, long long& total, bool& ranges, NetError& error)
{
    total = 0;
    ranges = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        Reply reply;
        const bool ok = request(L"GET", url, L"Range: bytes=0-0\r\n", std::string(), reply,
                                // Stop at once: a server that ignores Range would
                                // otherwise send the whole file here.
                                [](const char*, DWORD) { return false; }, error, 30000);
        if (ok && (reply.status == 206 || reply.status == 200)) {
            long long start = -1, end = -1, size = -1;
            if (reply.status == 206 && parse_content_range(reply.content_range, start, end, size) && size > 0) {
                total = size;
                ranges = true;
            } else {
                total = reply.content_length;
                ranges = false;
            }
            return true;
        }
        if (error.fatal) {
            return false;
        }
        if (attempt < 2) {
            Sleep(1000 * (attempt + 1));
        }
    }
    return false;
}

// One file, one connection, carrying on from what is already in `path`.
bool download_sequential(const std::string& url, const std::string& path, const Progress& progress,
                         const std::atomic<bool>* cancel, NetError& error)
{
    for (int attempt = 0; attempt <= 6; ++attempt) {
        long long done = std::max(0LL, file_size(path));
        long long expected = -1;
        const std::wstring headers = done > 0 ? L"Range: bytes=" + std::to_wstring(done) + L"-\r\n" : std::wstring();
        HANDLE file = INVALID_HANDLE_VALUE;
        bool bad = false;
        bool checked = false;
        Reply reply;
        const bool http2 = attempt == 0 && http2_wanted();
        const bool ok = request(L"GET", url, headers, std::string(), reply,
            [&](const char* data, DWORD size) {
                if (!checked) {
                    checked = true;
                    long long s = -1, e = -1, t = -1;
                    if (done > 0 && reply.status == 206 && parse_content_range(reply.content_range, s, e, t) &&
                        s == done) {
                        expected = t;
                        file = CreateFileW(widen(path).c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_ALWAYS,
                                           FILE_ATTRIBUTE_NORMAL, nullptr);
                    } else if (reply.status == 200 || reply.status == 206) {
                        if (reply.status == 206 && (!parse_content_range(reply.content_range, s, e, t) || s != 0)) {
                            bad = true;
                            return false;
                        }
                        done = 0;  // the server started from the beginning
                        expected = reply.status == 206 ? t : reply.content_length;
                        file = CreateFileW(widen(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                           FILE_ATTRIBUTE_NORMAL, nullptr);
                    } else {
                        return false;
                    }
                    if (file == INVALID_HANDLE_VALUE) {
                        bad = true;
                        return false;
                    }
                }
                DWORD written = 0;
                if (!WriteFile(file, data, size, &written, nullptr) || written != size) {
                    bad = true;
                    return false;
                }
                done += size;
                if (progress) {
                    progress(done, expected > 0 ? expected : 0);
                }
                return true;
            },
            error, 30000, cancel, 30000, http2);
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
        }
        if (cancel && cancel->load()) {
            error.text = "the download was stopped";
            return false;
        }
        if (http2) {
            http2_result(reply.status != 0);
        }
        if (ok && !checked && reply.status == 200 && reply.content_length == 0) {
            // An empty file: nothing arrived, so nothing was written yet.
            write_file(path, std::string());
            error = NetError();
            return true;
        }
        if (ok && reply.status == 416) {
            // Asked to carry on from the end: done already if the sizes agree.
            long long s = -1, e = -1, t = -1;
            if (parse_content_range(reply.content_range, s, e, t) && t == file_size(path)) {
                error = NetError();
                return true;
            }
            remove_file(path);
            continue;
        }
        if (ok && !bad && (reply.status == 200 || reply.status == 206) && error.http_status == 0) {
            if (expected <= 0 || done == expected) {
                if (done > 0 || expected == 0) {
                    return true;
                }
            }
            error.text = "the download ended early";
        } else if (error.fatal) {
            return false;
        } else if (bad && error.text.empty()) {
            error.text = "the server sent something unexpected";
            remove_file(path);
        }
        sleep_ms(std::min(8000, 1000 * (attempt + 1)), cancel);
    }
    if (error.text.empty()) {
        error.text = "the download did not complete";
    }
    return false;
}

// A big file in pieces over several connections, resumable across runs
// (<path>.download holds the data, <path>.parts.json which pieces are done).
bool download_big(const std::string& url, const std::string& path, const Progress& progress,
                  const std::atomic<bool>* cancel, NetError& error, std::string* sha256)
{
    if (sha256) {
        sha256->clear();
    }
    long long total = 0;
    bool ranges = false;
    if (!probe_size(url, total, ranges, error)) {
        if (error.fatal) {
            return false;
        }
        // The size could not be asked for. A download already part way
        // through knows its size from last time and carries on in pieces.
        std::string text;
        if (read_file(path + ".parts.json", text)) {
            const Json saved = Json::parse(text);
            if (saved["object"].str() == object_key(url) && saved["total"].integer() > 0) {
                total = saved["total"].integer();
                ranges = true;
            }
        }
        if (!ranges) {
            return false;
        }
    }
    if (!ranges || total < 16LL * 1024 * 1024) {
        return download_sequential(url, path, progress, cancel, error);
    }
    return download_chunks(url, path, total, progress, cancel, error, sha256);
}

// Tries each address in turn. `big` picks download_big over download_sequential.
bool download_any(const std::vector<std::string>& urls, const std::string& path, bool big, const Progress& progress,
                  const std::atomic<bool>* cancel, std::string& error, std::string* used_url, std::string* sha256)
{
    if (sha256) {
        sha256->clear();
    }
    std::string details;
    for (const std::string& url : urls) {
        NetError e;
        const bool ok = big ? download_big(url, path, progress, cancel, e, sha256)
                            : download_sequential(url, path, progress, cancel, e);
        if (ok) {
            if (used_url) {
                *used_url = url;
            }
            error.clear();
            return true;
        }
        if (cancel && cancel->load()) {
            error = "the download was stopped";
            return false;
        }
        details += "\n  " + url + " - " + e.text;
    }
    error = "none of the download addresses worked:" + details;
    return false;
}

bool curl_available()
{
    return !curl_path().empty();
}

// Downloads with curl when Windows' own way does not work.
bool download_with_curl(const std::string& url, const std::string& path, const Progress& progress,
                        const std::atomic<bool>* cancel, std::string& error)
{
    const std::string curl = curl_path();
    if (curl.empty()) {
        error = "curl.exe is not on this PC";
        return false;
    }
    const std::string part = path + ".curl";
    // The piece-by-piece file already takes the download's full size; curl
    // cannot use it, so it goes if the drive is short of room.
    const long long chunked = file_size(path + ".download");
    if (chunked > 0 && free_bytes(path) < chunked + chunked / 10) {
        remove_file(path + ".download");
        remove_file(path + ".parts.json");
    }
    std::wstring command = quote_arg(curl) +
                           L" --location --fail --silent --show-error --ssl-no-revoke --retry 8 --retry-delay 3"
                           L" --connect-timeout 30 --speed-limit 1024 --speed-time 60 --continue-at -";
    if (curl_version(curl) >= std::make_pair(7, 71)) {
        command += L" --retry-all-errors";
    }
    if (g_speed_limit.load() > 0) {
        command += L" --limit-rate " + std::to_wstring(g_speed_limit.load());
    }
    command += L" --user-agent " + quote_arg(narrow(g_agent));
    command += L" --output " + quote_arg(part) + L" " + quote_arg(url);
    HANDLE process = start_hidden_process(command, nullptr);
    if (!process) {
        error = "curl could not be started: " + windows_error(GetLastError());
        return false;
    }
    while (WaitForSingleObject(process, 500) == WAIT_TIMEOUT) {
        if (cancel && cancel->load()) {
            TerminateProcess(process, 1);
            break;
        }
        if (progress) {
            progress(std::max(0LL, file_size(part)), 0);
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(process, &code);
    CloseHandle(process);
    if (cancel && cancel->load()) {
        error = "the download was stopped";
        return false;
    }
    if (code != 0) {
        error = "curl could not download it (curl error " + std::to_string(code) + ")";
        return false;
    }
    if (file_size(part) <= 0) {
        error = "curl finished but the file is empty";
        return false;
    }
    remove_file(path);
    if (!replace_file(part, path)) {
        error = "the download could not be moved into place";
        return false;
    }
    return true;
}

// A JSON request that waits for the answer (problem reports).
bool http_post_json(const std::string& url, const std::string& json, std::string& reply_body, int& status,
                    NetError& error)
{
    reply_body.clear();
    Reply reply;
    const bool ok = request(L"POST", url, L"Content-Type: application/json\r\n", json, reply,
                            [&](const char* data, DWORD size) {
                                reply_body.append(data, size);
                                return reply_body.size() < 65536;
                            },
                            error, 30000);
    status = static_cast<int>(reply.status);
    return ok;
}

std::vector<std::string> connection_check(const std::vector<std::string>& urls)
{
    start_winsock();
    // One line per address: whether its name could be looked up, and whether
    // it answered over HTTPS. All at once, a few seconds at most.
    std::vector<std::string> lines(urls.size());
    std::vector<std::thread> threads;
    for (size_t i = 0; i < urls.size(); ++i) {
        threads.emplace_back([&, i]() {
            try {
            const std::string& url = urls[i];
            Url u;
            if (!crack(url, u)) {
                lines[i] = url + ": not a valid address";
                return;
            }
            const std::string host = narrow(u.host);
            std::string lookup;
            {
                addrinfo hints = {};
                hints.ai_family = AF_INET;
                addrinfo* result = nullptr;
                if (getaddrinfo(host.c_str(), nullptr, &hints, &result) != 0 || !result) {
                    lookup = "name NOT found";
                } else {
                    char text[64] = {0};
                    const sockaddr_in* ip = reinterpret_cast<const sockaddr_in*>(result->ai_addr);
                    inet_ntop(AF_INET, &ip->sin_addr, text, sizeof(text));
                    lookup = std::string("name found (") + text + (blocked_address(ip->sin_addr) ? ", looks blocked)" : ")");
                    freeaddrinfo(result);
                }
            }
            Reply reply;
            NetError e;
            const double start = now_seconds();
            const bool ok = request(L"GET", url, L"Range: bytes=0-0\r\n", std::string(), reply,
                                    [](const char*, DWORD) { return false; }, e, 8000, nullptr, 8000);
            char took[32];
            std::snprintf(took, sizeof(took), "%.1f s", now_seconds() - start);
            lines[i] = host + ": " + lookup + ", " +
                       (ok ? "answered " + std::to_string(reply.status) : "no answer (" + e.text + ")") + ", " + took;
            } catch (...) {
                lines[i] = urls[i] + ": could not be checked";
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    return lines;
}

// Fire and forget (install reports). Never blocks, never fails loudly.
void post_json_async(const std::string& url, const std::string& json)
{
    std::thread([url, json]() {
        try {
            Reply reply;
            NetError error;
            request(L"POST", url, L"Content-Type: application/json\r\n", json, reply,
                    [](const char*, DWORD) { return true; }, error, 8000);
        } catch (...) {
            // A report is never worth stopping the installer for.
        }
    }).detach();
}

}  // namespace csi
