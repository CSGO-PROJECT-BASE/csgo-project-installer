// ---------------------------------------------------------------------------
// Where things are downloaded from: the addresses, the mirrors, the order they are tried in, and the
// release config.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

// ---------------------------------------------------------------------------
// Addresses
// ---------------------------------------------------------------------------
std::string patch_base_url()
{
    const std::string over = test_mode() ? strip_slash(env("CS_PATCH_BASE_URL")) : std::string();
    return over.empty() ? "https://updatedownloads.example.com" : over;
}

std::string manifest_url() { return patch_base_url() + "/manifest.json"; }

std::string release_config_url() { return patch_base_url() + "/release_config.json"; }

// ---------------------------------------------------------------------------
// URLs
// ---------------------------------------------------------------------------
std::string url_quote(const std::string& text)
{
    static const char* digits = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : text) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(digits[c >> 4]);
            out.push_back(digits[c & 15]);
        }
    }
    return out;
}

std::string url_unquote(const std::string& text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && isxdigit(static_cast<unsigned char>(text[i + 1])) &&
            isxdigit(static_cast<unsigned char>(text[i + 2]))) {
            out.push_back(static_cast<char>(std::strtol(text.substr(i + 1, 2).c_str(), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

// last path part, decoded.
std::string url_object_name(const std::string& url)
{
    std::string path = url;
    const size_t cut = path.find_first_of("?#");
    if (cut != std::string::npos) {
        path = path.substr(0, cut);
    }
    const size_t scheme = path.find("://");
    if (scheme != std::string::npos) {
        const size_t slash = path.find('/', scheme + 3);
        path = slash == std::string::npos ? std::string() : path.substr(slash);
    }
    const size_t last = path.find_last_of('/');
    return url_unquote(last == std::string::npos ? path : path.substr(last + 1));
}

// Every address a file can be fetched from, in the order they are tried.
std::vector<std::string> url_candidates(const std::string& primary, const std::vector<std::string>& mirrors,
                                        const std::string& object_key)
{
    std::vector<std::string> list = {primary};
    for (const std::string& base : mirrors) {
        if (!object_key.empty()) {
            std::string key = object_key;
            while (!key.empty() && key.front() == '/') {
                key.erase(key.begin());
            }
            list.push_back(strip_slash(base) + "/" + key);
        } else {
            list.push_back(trim(base));
        }
    }
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (std::string candidate : list) {
        candidate = strip_slash(candidate);
        if (!candidate.empty() && seen.insert(candidate).second) {
            out.push_back(candidate);
        }
    }
    return out;
}

std::vector<std::string> prioritise(const std::vector<std::string>& urls)
{
    // Cloudflare's r2.dev addresses are rate limited, so they go last.
    std::vector<std::string> preferred, fallback;
    std::set<std::string> seen;
    for (const std::string& url : urls) {
        if (url.empty() || !seen.insert(url).second) {
            continue;
        }
        std::string host = lower(url);
        const size_t scheme = host.find("://");
        host = scheme == std::string::npos ? host : host.substr(scheme + 3);
        host = host.substr(0, host.find('/'));
        (contains(host, ".r2.dev") ? fallback : preferred).push_back(url);
    }
    preferred.insert(preferred.end(), fallback.begin(), fallback.end());
    return preferred;
}

}  // namespace csi
