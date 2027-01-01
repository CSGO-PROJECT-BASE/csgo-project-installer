// Reads and writes JSON, the text format of the update list and the settings.

#include "json.hpp"

#include <cstdio>
#include <cstdlib>

namespace csi {

namespace {
const Json& null_json()
{
    static const Json value;
    return value;
}
const std::vector<Json>& empty_array()
{
    static const std::vector<Json> value;
    return value;
}
const std::map<std::string, Json>& empty_object()
{
    static const std::map<std::string, Json> value;
    return value;
}
}  // namespace

class JsonParser {
public:
    JsonParser(const std::string& text) : s_(text) {}

    bool parse(Json& out, std::string& error)
    {
        skip();
        if (!value(out, 0)) {
            error = error_.empty() ? "unreadable JSON" : error_;
            return false;
        }
        skip();
        if (pos_ != s_.size()) {
            error = "unexpected text after the JSON value";
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;
    std::string error_;

    void skip()
    {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\n' || s_[pos_] == '\r' || s_[pos_] == '\t')) {
            ++pos_;
        }
    }

    bool fail(const char* message)
    {
        error_ = std::string(message) + " at position " + std::to_string(pos_);
        return false;
    }

    bool value(Json& out, int depth)
    {
        if (depth > 64) {
            return fail("too deeply nested");
        }
        if (pos_ >= s_.size()) {
            return fail("unexpected end");
        }
        const char c = s_[pos_];
        if (c == '{') {
            return object(out, depth);
        }
        if (c == '[') {
            return array(out, depth);
        }
        if (c == '"') {
            out.type_ = Json::Type::String;
            return string(out.text_);
        }
        if (s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.type_ = Json::Type::Bool;
            out.bool_ = true;
            return true;
        }
        if (s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.type_ = Json::Type::Bool;
            out.bool_ = false;
            return true;
        }
        if (s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.type_ = Json::Type::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t start = pos_;
            ++pos_;
            while (pos_ < s_.size() &&
                   ((s_[pos_] >= '0' && s_[pos_] <= '9') || s_[pos_] == '.' || s_[pos_] == 'e' ||
                    s_[pos_] == 'E' || s_[pos_] == '+' || s_[pos_] == '-')) {
                ++pos_;
            }
            out.type_ = Json::Type::Number;
            out.text_ = s_.substr(start, pos_ - start);
            return true;
        }
        return fail("unexpected character");
    }

    bool object(Json& out, int depth)
    {
        out.type_ = Json::Type::Object;
        out.object_ = std::make_shared<std::map<std::string, Json>>();
        ++pos_;
        skip();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip();
            std::string key;
            if (pos_ >= s_.size() || s_[pos_] != '"' || !string(key)) {
                return fail("expected a key");
            }
            skip();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                return fail("expected ':'");
            }
            ++pos_;
            skip();
            Json child;
            if (!value(child, depth + 1)) {
                return false;
            }
            (*out.object_)[key] = std::move(child);
            skip();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    bool array(Json& out, int depth)
    {
        out.type_ = Json::Type::Array;
        out.array_ = std::make_shared<std::vector<Json>>();
        ++pos_;
        skip();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            skip();
            Json child;
            if (!value(child, depth + 1)) {
                return false;
            }
            out.array_->push_back(std::move(child));
            skip();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    static void append_utf8(std::string& out, unsigned code)
    {
        if (code < 0x80) {
            out.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }

    bool hex4(unsigned& out)
    {
        if (pos_ + 4 > s_.size()) {
            return false;
        }
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') {
                out |= static_cast<unsigned>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                out |= static_cast<unsigned>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                out |= static_cast<unsigned>(c - 'A' + 10);
            } else {
                return false;
            }
        }
        return true;
    }

    bool string(std::string& out)
    {
        ++pos_;  // opening quote
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') {
                return true;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= s_.size()) {
                break;
            }
            const char e = s_[pos_++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned code = 0;
                if (!hex4(code)) {
                    return fail("bad \\u escape");
                }
                if (code >= 0xD800 && code <= 0xDBFF && pos_ + 6 <= s_.size() && s_[pos_] == '\\' &&
                    s_[pos_ + 1] == 'u') {
                    pos_ += 2;
                    unsigned low = 0;
                    if (!hex4(low)) {
                        return fail("bad \\u escape");
                    }
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
                append_utf8(out, code);
                break;
            }
            default:
                return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }
};

Json Json::parse(const std::string& text, std::string* error)
{
    Json out;
    std::string message;
    JsonParser parser(text);
    if (!parser.parse(out, message)) {
        if (error) {
            *error = message;
        }
        return Json();
    }
    if (error) {
        error->clear();
    }
    return out;
}

const Json& Json::operator[](const std::string& key) const
{
    if (type_ != Type::Object || !object_) {
        return null_json();
    }
    const auto found = object_->find(key);
    return found == object_->end() ? null_json() : found->second;
}

const Json& Json::operator[](size_t index) const
{
    if (type_ != Type::Array || !array_ || index >= array_->size()) {
        return null_json();
    }
    return (*array_)[index];
}

size_t Json::size() const
{
    if (type_ == Type::Array && array_) {
        return array_->size();
    }
    if (type_ == Type::Object && object_) {
        return object_->size();
    }
    return 0;
}

bool Json::has(const std::string& key) const
{
    return type_ == Type::Object && object_ && object_->count(key) != 0;
}

std::string Json::str(const std::string& fallback) const
{
    if (type_ == Type::String || type_ == Type::Number) {
        return text_;
    }
    return fallback;
}

long long Json::integer(long long fallback) const
{
    if (type_ == Type::Number || type_ == Type::String) {
        char* end = nullptr;
        const long long value = std::strtoll(text_.c_str(), &end, 10);
        if (end && end != text_.c_str()) {
            return value;
        }
    }
    return fallback;
}

bool Json::boolean(bool fallback) const
{
    return type_ == Type::Bool ? bool_ : fallback;
}

const std::vector<Json>& Json::items() const
{
    return (type_ == Type::Array && array_) ? *array_ : empty_array();
}

const std::map<std::string, Json>& Json::members() const
{
    return (type_ == Type::Object && object_) ? *object_ : empty_object();
}

// Writes a text so it is safe inside JSON.
std::string Json::quote(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                out += buffer;
            } else {
                out.push_back(c);
            }
        }
    }
    out += "\"";
    return out;
}

}  // namespace csi
