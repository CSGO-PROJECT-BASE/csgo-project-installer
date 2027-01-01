// The words of the installer in every language, and which language to start
// in.

#include <windows.h>

#include "i18n.hpp"

#include "engine.hpp"
#include "json.hpp"
#include "resource_ids.h"
#include "util.hpp"

#include <map>
#include <mutex>

namespace csi {

namespace {

struct Language {
    const char* code;
    const char* own_name;
    WORD windows_id;  // PRIMARYLANGID of Windows' language
};

// The launcher's ten, each named in itself.
const Language kLanguages[] = {
    {"en", "English", LANG_ENGLISH},
    {"ar", "\xD8\xA7\xD9\x84\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A\xD8\xA9", LANG_ARABIC},
    {"zh", "\xE4\xB8\xAD\xE6\x96\x87", LANG_CHINESE},
    {"fr", "Fran\xC3\xA7" "ais", LANG_FRENCH},
    {"de", "Deutsch", LANG_GERMAN},
    {"it", "Italiano", LANG_ITALIAN},
    {"pt", "Portugu\xC3\xAAs", LANG_PORTUGUESE},
    {"ru", "\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9", LANG_RUSSIAN},
    {"es", "Espa\xC3\xB1ol", LANG_SPANISH},
    {"tr", "T\xC3\xBCrk\xC3\xA7" "e", LANG_TURKISH},
};

std::mutex g_mutex;
Json g_entries;
bool g_loaded = false;
std::string g_language = "en";

bool known(const std::string& code)
{
    for (const Language& language : kLanguages) {
        if (code == language.code) {
            return true;
        }
    }
    return false;
}

std::string load_text()
{
    // Inside the installer; a file next to it for test builds.
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(IDR_STRINGS), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (found) {
        HGLOBAL loaded = LoadResource(module, found);
        const DWORD size = SizeofResource(module, found);
        const void* data = loaded ? LockResource(loaded) : nullptr;
        if (data && size) {
            return std::string(static_cast<const char*>(data), size);
        }
    }
    wchar_t buffer[1024];
    const DWORD length = GetEnvironmentVariableW(L"CS_STRINGS_FILE", buffer, 1024);
    std::string text;
    if (length > 0 && length < 1024 && read_file(narrow(std::wstring(buffer, length)), text)) {
        return text;
    }
    for (const char* relative : {"i18n\\installer_strings.json", "..\\i18n\\installer_strings.json"}) {
        if (read_file(join_path(exe_dir(), relative), text)) {
            return text;
        }
    }
    return std::string();
}

std::string lookup(const char* key, const std::string& code)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    const Json& entry = g_entries[key];
    std::string text = entry[code].str();
    if (text.empty() && code != "en") {
        text = entry["en"].str();
    }
    return text.empty() ? std::string(key) : text;
}

// One pass through the text, so a value that itself contains "{2}" (a
// version string from the server, say) is never filled in again.
std::string fill(const std::string& text, std::initializer_list<std::string> values)
{
    const std::vector<std::string> list(values);
    std::string out;
    out.reserve(text.size() + 32);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{' && i + 2 < text.size() && text[i + 1] >= '1' && text[i + 1] <= '9' && text[i + 2] == '}') {
            const size_t index = static_cast<size_t>(text[i + 1] - '1');
            if (index < list.size()) {
                out += list[index];
                i += 2;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

}  // namespace

// Loads the text and picks the language: the one chosen last time, or Windows'
// own if it is one of the ten, or English.
void i18n_init()
{
    std::string error;
    const Json root = Json::parse(load_text(), &error);
    std::string code = load_setting_text("Language");
    wchar_t buffer[16];
    const DWORD length = GetEnvironmentVariableW(L"CS_LANGUAGE", buffer, 16);
    if (length > 0 && length < 16) {
        code = narrow(std::wstring(buffer, length));
    }
    if (!known(code)) {
        const WORD windows = PRIMARYLANGID(GetUserDefaultUILanguage());
        code = "en";
        for (const Language& language : kLanguages) {
            if (language.windows_id == windows) {
                code = language.code;
            }
        }
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    g_entries = root["entries"];
    g_loaded = g_entries.is_object();
    g_language = code;
}

std::string language()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_language;
}

void choose_language(const std::string& code)
{
    if (!known(code)) {
        return;
    }
    save_setting_text("Language", code);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_language = code;
}

std::vector<std::pair<std::string, std::string>> languages()
{
    std::vector<std::pair<std::string, std::string>> out;
    for (const Language& language : kLanguages) {
        out.emplace_back(language.code, language.own_name);
    }
    return out;
}

bool language_right_to_left()
{
    return language() == "ar";
}

bool language_uses_brand_font()
{
    const std::string code = language();
    return code == "en" || code == "fr" || code == "de" || code == "it" || code == "pt" || code == "es" || code == "tr";
}

std::string tr(const char* key)
{
    return lookup(key, language());
}

std::string tr(const char* key, std::initializer_list<std::string> values)
{
    return fill(lookup(key, language()), values);
}

std::string tr_en(const char* key)
{
    return lookup(key, "en");
}

std::string tr_en(const char* key, std::initializer_list<std::string> values)
{
    return fill(lookup(key, "en"), values);
}

std::string tr_count(const char* key, long long count)
{
    const std::string form = std::string(key) + (count == 1 ? ".one" : ".other");
    return tr(form.c_str(), {with_commas(count)});
}

}  // namespace csi
