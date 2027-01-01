// The installer's words in the player's language: the ten the launcher
// speaks. The text lives in i18n/installer_strings.json (carried inside the
// installer as a resource). Anything missing in a language falls back to
// English. The details file for the team always stays in English.
#pragma once

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace csi {

// Loads the text and picks the language: the one chosen last time, or
// Windows' own if it is one of the ten, or English.
void i18n_init();

// The current language: "en", "de", "zh" ...
std::string language();
// Chosen by the player: used from now on, and kept for next time.
void choose_language(const std::string& code);
// Every language: its code and its own name for itself ("Deutsch").
std::vector<std::pair<std::string, std::string>> languages();
bool language_right_to_left();
// The launcher's font (Fraunces Soft) has Latin letters, including Turkish,
// but no Cyrillic, Arabic or Chinese.
bool language_uses_brand_font();

// The text for `key` in the current language. {1}, {2} ... are filled from
// `values`.
std::string tr(const char* key);
std::string tr(const char* key, std::initializer_list<std::string> values);
// Always English (for the details file the team reads).
std::string tr_en(const char* key);
std::string tr_en(const char* key, std::initializer_list<std::string> values);
// "1 file" / "3 files": `key` has ".one" and ".other" forms, each with {1}.
std::string tr_count(const char* key, long long count);

}  // namespace csi
