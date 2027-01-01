#pragma once

// ---------------------------------------------------------------------------
// Constants and small helpers shared by engine.cpp and the files in
// src. Not for anyone else to include.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include <winsock2.h>
#include <windows.h>

#include "engine.hpp"
#include "i18n.hpp"

#include "inflate.hpp"
#include "net.hpp"
#include "resource_ids.h"
#include "util.hpp"

#include <bcrypt.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace csi {
namespace engine_detail {

inline const char* const kRegistryKey = "Software\\CSGO Project\\Installer";

inline bool test_mode()
{
    wchar_t buffer[8];
    return GetEnvironmentVariableW(L"CS_INSTALLER_TEST", buffer, 8) > 0 && buffer[0] == L'1';
}

// 7 Oct 2026: addresses that come from the release files (extra
// places to download from) are only used when they are https. The files
// themselves are checked against their checksums either way, but a plain
// http address can be read and changed by anyone on the way. Test runs
// against a local test server are the one exception.
inline bool allowed_address(const std::string& url)
{
    if (url.size() >= 8) {
        std::string start = url.substr(0, 8);
        for (char& c : start) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        if (start == "https://") {
            return true;
        }
    }
    return test_mode();
}

inline std::string env(const char* name)
{
    wchar_t buffer[4096];
    const DWORD length = GetEnvironmentVariableW(widen(name).c_str(), buffer, 4096);
    return (length > 0 && length < 4096) ? narrow(std::wstring(buffer, length)) : std::string();
}

inline std::string strip_slash(std::string text)
{
    text = trim(text);
    while (!text.empty() && text.back() == '/') {
        text.pop_back();
    }
    return text;
}

inline std::vector<std::string> env_list(const char* name)
{
    std::vector<std::string> out;
    for (const std::string& part : split(env(name), ',')) {
        const std::string value = strip_slash(part);
        if (!value.empty()) {
            out.push_back(value);
        }
    }
    return out;
}

// Update-file mirrors: from the environment, then whatever manifest.json
// lists in "public_base_urls" (those go first).
inline std::mutex g_mirror_mutex;
inline std::vector<std::string> g_patch_mirrors = env_list("CS_PATCH_PUBLIC_MIRRORS");

inline std::vector<std::string> patch_mirrors()
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    return g_patch_mirrors;
}

inline std::string lower_hex(const std::string& text)
{
    return lower(trim(text));
}

inline bool is_sha256(const std::string& text)
{
    if (text.size() != 64) {
        return false;
    }
    for (const char c : text) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

inline bool registry_dword(HKEY hive, const std::wstring& path, REGSAM view, const wchar_t* name, DWORD& value)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(hive, path.c_str(), 0, KEY_READ | view, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD size = sizeof(value);
    DWORD type = 0;
    const bool ok = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(&value), &size) ==
                        ERROR_SUCCESS &&
                    type == REG_DWORD;
    RegCloseKey(key);
    return ok;
}

// Reads one text from the Windows registry.
inline bool registry_string(HKEY hive, const std::wstring& path, REGSAM view, const wchar_t* name, std::wstring& value)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(hive, path.c_str(), 0, KEY_READ | view, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buffer[1024] = {0};
    DWORD size = sizeof(buffer) - sizeof(wchar_t);
    DWORD type = 0;
    const bool ok = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(buffer), &size) ==
                        ERROR_SUCCESS &&
                    (type == REG_SZ || type == REG_EXPAND_SZ);
    RegCloseKey(key);
    if (ok) {
        value.assign(buffer, size / sizeof(wchar_t));
        while (!value.empty() && value.back() == L'\0') {
            value.pop_back();
        }
    }
    return ok;
}

inline bool contains(const std::string& haystack, const char* needle)
{
    return haystack.find(needle) != std::string::npos;
}

inline bool contains_any(const std::string& haystack, std::initializer_list<const char*> needles)
{
    for (const char* needle : needles) {
        if (contains(haystack, needle)) {
            return true;
        }
    }
    return false;
}

inline long long unix_now()
{
    return static_cast<long long>(std::time(nullptr));
}

// release_config.json and manifest.json: tries the patch bucket and its mirrors.
inline std::string fetch_small_json(Context& ctx, const std::string& url, const std::string& key, const char* what, Json& out)
{
    std::string last_error;
    for (const std::string& candidate : url_candidates(url, patch_mirrors(), key)) {
        ctx.check_cancel();
        std::string body;
        NetError error;
        if (!http_get_text(candidate, body, error)) {
            last_error = error.text;
            continue;
        }
        std::string parse_error;
        Json parsed = Json::parse(body, &parse_error);
        if (!parse_error.empty() || !parsed.is_object()) {
            last_error = std::string(what) + " could not be read (" + (parse_error.empty() ? "not an object" : parse_error) + ")";
            continue;
        }
        out = parsed;
        return body;
    }
    throw InstallError(InstallError::Network,
                       std::string("Could not read the ") + what + ": " + (last_error.empty() ? "no answer" : last_error));
}

// 7 Oct 2026: release_config.json is fetched once and used again for
// two minutes. At start-up it used to be fetched up to three times (for the
// help links, for the download's size, and again when Install was pressed).
// Whoever asks second waits for the first answer instead of asking again.
inline std::mutex g_config_mutex;
inline Json g_config;
inline double g_config_time = 0;
inline bool g_config_known = false;
// A failure is remembered for ten seconds, so whoever was waiting for the
// answer does not go through the same wait again straight away.
inline double g_config_failed_time = 0;
inline std::string g_config_failure;

inline Json release_config(Context& ctx)
{
    std::lock_guard<std::mutex> lock(g_config_mutex);
    // Never in a test run: the test server changes the file between steps.
    if (g_config_known && !test_mode() && now_seconds() - g_config_time < 120.0) {
        return g_config;
    }
    if (!g_config_failure.empty() && !test_mode() && now_seconds() - g_config_failed_time < 10.0) {
        throw InstallError(InstallError::Network, g_config_failure);
    }
    Json config;
    try {
        fetch_small_json(ctx, release_config_url(), "release_config.json", "release configuration", config);
    } catch (const InstallError& error) {
        if (error.kind == InstallError::Network) {
            g_config_failure = error.what();
            g_config_failed_time = now_seconds();
        }
        throw;
    }
    g_config_failure.clear();
    g_config = config;
    g_config_time = now_seconds();
    g_config_known = true;
    return config;
}

// The same file however its path is written: lower case, forward slashes,
// no empty or "." parts.
inline std::string path_key(const std::string& relative)
{
    std::string out;
    std::string part;
    auto add = [&]() {
        if (!part.empty() && part != ".") {
            if (!out.empty()) {
                out.push_back('/');
            }
            out += part;
        }
        part.clear();
    };
    for (const char c : FileCheckCache::key(relative)) {
        if (c == '/') {
            add();
        } else {
            part.push_back(c);
        }
    }
    add();
    return out;
}

inline bool plain_version(const std::string& text)
{
    if (text.empty() || text.size() > 20) {
        return false;
    }
    for (const char c : text) {
        if (!(c == '.' || (c >= '0' && c <= '9'))) {
            return false;
        }
    }
    return true;
}

}  // namespace engine_detail

using namespace engine_detail;

}  // namespace csi
