// A small JSON reader for the release files (release_config.json,
// manifest.json, the chunk resume record) and an escaper for writing.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace csi {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    static Json parse(const std::string& text, std::string* error = nullptr);

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_object() const { return type_ == Type::Object; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_string() const { return type_ == Type::String; }
    bool is_number() const { return type_ == Type::Number; }

    // Missing keys and wrong types give an empty/zero value, never throw.
    const Json& operator[](const std::string& key) const;
    const Json& operator[](size_t index) const;
    size_t size() const;
    bool has(const std::string& key) const;

    std::string str(const std::string& fallback = std::string()) const;  // numbers as their text
    long long integer(long long fallback = 0) const;
    bool boolean(bool fallback = false) const;
    const std::vector<Json>& items() const;
    const std::map<std::string, Json>& members() const;

    static std::string quote(const std::string& text);  // "..." with escapes

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    std::string text_;  // string value, or the number's source text
    std::shared_ptr<std::vector<Json>> array_;
    std::shared_ptr<std::map<std::string, Json>> object_;

    friend class JsonParser;
};

}  // namespace csi
