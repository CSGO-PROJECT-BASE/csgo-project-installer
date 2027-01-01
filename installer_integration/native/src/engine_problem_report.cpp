// ---------------------------------------------------------------------------
// Install reports, the "send a problem" report and the debug log.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

namespace {

// 8 Oct 2026: install reports go over HTTPS (Caddy in front of the host,
// see launcher\deploy\https). 26 Oct 2026: HTTPS only, the old plain
// address is no longer tried.
const char* const kStatsUrl = "https://api.example.com/v1/stats/install";

std::string timestamp(bool for_file)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), for_file ? "%04d-%02d-%02d_%02d-%02d-%02d" : "%04d-%02d-%02d %02d:%02d:%02d",
                  t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buffer;
}

std::string windows_version_text()
{
    DWORD major = 0, minor = 0, build = 0;
    windows_version(major, minor, build);
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(build);
}

// A random number that names this PC in problem reports. It says nothing about
// the player.
std::string install_id()
{
    const std::string folder = join_path(appdata_dir().empty() ? temp_dir() : appdata_dir(), "CsgoProject");
    const std::string path = join_path(folder, "install_id.txt");
    std::string value;
    if (read_file(path, value)) {
        value = trim(value);
        bool ok = value.size() == 32;
        for (const char c : value) {
            ok = ok && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
        }
        if (ok) {
            return value;
        }
    }
    unsigned char bytes[16] = {0};
    BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    static const char* digits = "0123456789abcdef";
    value.clear();
    for (const unsigned char b : bytes) {
        value.push_back(digits[b >> 4]);
        value.push_back(digits[b & 15]);
    }
    make_dirs(folder);
    write_file(path, value);
    return value;
}

std::string windows_country()
{
    const GEOID id = GetUserGeoID(GEOCLASS_NATION);
    wchar_t buffer[8] = {0};
    if (GetGeoInfoW(id, GEO_ISO2, buffer, 8, 0)) {
        std::string code = trim(narrow(buffer));
        std::transform(code.begin(), code.end(), code.begin(), ::toupper);
        if (code.size() == 2 && isalpha(static_cast<unsigned char>(code[0])) &&
            isalpha(static_cast<unsigned char>(code[1]))) {
            return code;
        }
    }
    return std::string();
}

std::string debug_log_dir()
{
    const std::string beside = join_path(exe_dir(), "logs");
    if (is_writable_dir(beside)) {
        return beside;
    }
    const std::string fallback = join_path(temp_dir(), "CsgoProjectInstaller_logs");
    make_dirs(fallback);
    return fallback;
}

// At most `bytes` bytes, never ending part way through a character.
std::string utf8_cut(const std::string& text, size_t bytes)
{
    if (text.size() <= bytes) {
        return text;
    }
    size_t end = bytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
        --end;
    }
    return text.substr(0, end);
}

}  // namespace

// Sends a problem report when the player agrees.
bool send_problem_report(const HelpInfo& help, const std::string& mode, const std::string& stage,
                         const std::string& summary, const std::string& report, std::string& reference,
                         std::string& error_text)
{
    const std::string json = "{\"installId\":" + Json::quote(install_id()) + ",\"installerVersion\":" +
                             Json::quote(kInstallerVersion) + ",\"windows\":" + Json::quote(windows_version_text()) +
                             ",\"country\":" + Json::quote(windows_country()) + ",\"mode\":" + Json::quote(mode) +
                             ",\"stage\":" + Json::quote(utf8_cut(stage, 200)) + ",\"summary\":" +
                             Json::quote(utf8_cut(summary, 900)) + ",\"report\":" + Json::quote(report) + "}";
    std::string body;
    int status = 0;
    NetError error;
    if (!http_post_json(help.base_url + "/v1/installer/report", json, body, status, error) || status == 0) {
        error_text = error.text.empty() ? "the help server could not be reached" : error.text;
        return false;
    }
    const Json reply = Json::parse(body);
    if (status == 200 && reply["ok"].boolean(false) && !reply["reference"].str().empty()) {
        reference = reply["reference"].str();
        return true;
    }
    const std::string said = reply["error"].str();
    error_text = status == 429 ? "too many reports were sent from here in the last hour"
                 : said == "not set up" ? "the team has not switched reports on yet"
                                        : "the help server answered " + std::to_string(status) +
                                              (said.empty() ? std::string() : " (" + said + ")");
    return false;
}

// ---------------------------------------------------------------------------
// Reports and the details file
// ---------------------------------------------------------------------------
void send_install_report(const std::string& event, const std::string& kind, const std::string& step)
{
    // What is sent: the event, a random id made on this PC, the installer and
    // Windows versions, the country Windows is set to, and the failed step.
    const std::string json = "{\"event\":" + Json::quote(event) + ",\"kind\":" + Json::quote(kind) +
                             ",\"installId\":" + Json::quote(install_id()) + ",\"installerVersion\":" +
                             Json::quote(kInstallerVersion) + ",\"windows\":" + Json::quote(windows_version_text()) +
                             ",\"country\":" + Json::quote(windows_country()) +
                             ",\"step\":" + Json::quote(utf8_cut(step, 96)) + "}";
    if (test_mode() && !env("CS_STATS_URL").empty()) {
        post_json_async(env("CS_STATS_URL"), json);
        return;
    }
    // HTTPS only (26 Oct 2026). Never blocks and never fails loudly, as before.
    std::thread([json]() {
        try {
            std::string body;
            int status = 0;
            NetError error;
            http_post_json(kStatsUrl, json, body, status, error);
        } catch (...) {
            // A report is never worth stopping the installer for.
        }
    }).detach();
}

// The details file, written only when something fails: what was happening, what
// went wrong and what to try in plain words, then the technical part. The
// player's user folder is hidden in it.
std::string build_details_report(const std::string& mode, const std::string& stage, const InstallError& error,
                                 const std::vector<std::pair<std::string, std::string>>& context,
                                 const std::vector<std::string>& recent_log,
                                 const std::vector<std::string>& connection)
{
    const std::string rule(72, '=');
    const std::string thin(72, '-');
    std::vector<std::string> what, fix;
    diagnose(error, what, fix, true);  // the team reads this file: always English
    std::string text;
    auto line = [&](const std::string& value) { text += value + "\r\n"; };
    line(rule);
    line(std::string("CS:GO Project ") + (mode == "update" ? "Updater" : "Installer") + " - details file");
    line(rule);
    line("Time      : " + timestamp(false));
    line("Mode      : " + mode);
    line("Stage     : " + (stage.empty() ? std::string("unknown") : stage));
    line("Windows   : " + windows_version_text());
    line(std::string("Installer : ") + kInstallerVersion);
    line("Language  : " + language());
    line("");
    line(thin);
    line("WHAT THE INSTALLER WAS DOING");
    line(thin);
    line(stage_in_plain_terms(stage, true));
    line("");
    line(thin);
    line("WHAT WENT WRONG");
    line(thin);
    for (const std::string& item : what) {
        line(item);
    }
    line("");
    line(thin);
    line("HOW TO FIX IT");
    line(thin);
    for (const std::string& item : fix) {
        line("  - " + item);
    }
    line("");
    line(thin);
    line("TECHNICAL DETAILS (for the CS:GO Project team)");
    line(thin);
    static const char* kinds[] = {"other", "network", "disk", "permission", "launcher missing", "from steam", "integrity",
                                  "cancelled"};
    // A new kind without a name here ended the installer on the spot (29 Dec 2026).
    static_assert(sizeof(kinds) / sizeof(kinds[0]) == InstallError::Cancelled + 1, "every kind needs a name");
    line(std::string("Kind           : ") + kinds[error.kind]);
    line(std::string("Message        : ") + error.what());
    line("");
    line("Environment:");
    line(std::string("  Running as administrator : ") + (IsUserAnAdmin() ? "yes" : "NO"));
    for (const auto& item : context) {
        if (item.first == "install_dir" && !item.second.empty()) {
            const long long free = free_bytes(item.second);
            line("  Install drive free space : " + (free >= 0 ? human_size(static_cast<double>(free)) : "unknown"));
            line("  Install drive format     : " + drive_filesystem(item.second));
        }
    }
    if (!context.empty()) {
        line("");
        line("Context:");
        for (const auto& item : context) {
            line("  " + item.first + ": " + item.second);
        }
    }
    if (!connection.empty()) {
        line("");
        line("Connection check (made when this failed):");
        for (const std::string& item : connection) {
            line("  " + item);
        }
    }
    line("");
    line("Recent log:");
    const size_t from = recent_log.size() > 60 ? recent_log.size() - 60 : 0;
    for (size_t i = from; i < recent_log.size(); ++i) {
        line("    " + recent_log[i]);
    }
    return hide_user_folder(text);
}

std::string write_debug_log(const std::string& mode, const std::string& report)
{
    const std::string path = join_path(debug_log_dir(), timestamp(true) + "_" + mode + "_details.log");
    return write_file(path, report) ? path : std::string();
}

}  // namespace csi
