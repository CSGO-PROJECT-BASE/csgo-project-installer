// See file_check_cache.hpp.
#include "file_check_cache.hpp"

#include <cerrno>
#include <cstdlib>
#include <vector>

namespace csi {

namespace {

const char* const kHeader = "cs-filecheck 1";

bool is_hex64(const std::string& text)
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

bool read_number(const std::string& text, unsigned long long& out)
{
    if (text.empty() || text.size() > 20) {
        return false;
    }
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    errno = 0;
    char* end = nullptr;
    out = std::strtoull(text.c_str(), &end, 10);
    return errno == 0 && end && *end == '\0';
}

std::vector<std::string> split_tabs(const std::string& line)
{
    std::vector<std::string> parts;
    std::string current;
    for (const char c : line) {
        if (c == '\t') {
            parts.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    parts.push_back(current);
    return parts;
}

}  // namespace

// The same file however the path is written: lower case, forward slashes.
std::string FileCheckCache::key(const std::string& relative)
{
    std::string out;
    out.reserve(relative.size());
    for (const char c : relative) {
        if (c == '\\') {
            out.push_back('/');
        } else if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && out.front() == '/') {
        out.erase(out.begin());
    }
    return out;
}

// Reads what save_text() wrote. Anything unreadable, and anything older than a
// day (by `now`, seconds since 1970), is left out.
void FileCheckCache::load_text(const std::string& text, long long now)
{
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    size_t start = 0;
    bool first = true;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (first) {
            first = false;
            if (line != kHeader) {
                return;  // another layout (or not this file at all): start empty
            }
            continue;
        }
        // checksum, size, last change, created, when checked, path
        const std::vector<std::string> parts = split_tabs(line);
        if (parts.size() != 6 || !is_hex64(parts[0]) || parts[5].empty()) {
            continue;
        }
        unsigned long long size = 0, written = 0, created = 0, when = 0;
        if (!read_number(parts[1], size) || !read_number(parts[2], written) || !read_number(parts[3], created) ||
            !read_number(parts[4], when)) {
            continue;
        }
        const long long checked = static_cast<long long>(when);
        // Too old, or dated in the future (the clock was changed): read the file again.
        if (checked <= 0 || now - checked >= kMaxAgeSeconds || checked - now > 60 * 60) {
            continue;
        }
        Entry entry;
        entry.stamp.size = static_cast<long long>(size);
        entry.stamp.written = written;
        entry.stamp.created = created;
        entry.sha256 = parts[0];
        entry.when = checked;
        if (!entry.stamp.known()) {
            continue;
        }
        entries_[key(parts[5])] = entry;
    }
}

std::string FileCheckCache::save_text() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::string out = std::string(kHeader) + "\n";
    for (const auto& item : entries_) {
        const Entry& e = item.second;
        out += e.sha256 + "\t" + std::to_string(e.stamp.size) + "\t" + std::to_string(e.stamp.written) + "\t" +
               std::to_string(e.stamp.created) + "\t" + std::to_string(e.when) + "\t" + item.first + "\n";
    }
    return out;
}

// The checksum recorded for this file, if its stamp is unchanged.
bool FileCheckCache::lookup(const std::string& relative, const FileStamp& stamp, std::string& sha256) const
{
    if (!stamp.known()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = entries_.find(key(relative));
    if (found == entries_.end() || found->second.stamp != stamp) {
        return false;
    }
    sha256 = found->second.sha256;
    return true;
}

void FileCheckCache::record(const std::string& relative, const FileStamp& stamp, const std::string& sha256,
                            long long now)
{
    const std::string name = key(relative);
    std::lock_guard<std::mutex> lock(mutex_);
    // A file that cannot be told apart from a changed one is not kept, and
    // a name that would break the saved layout is never written.
    if (!stamp.known() || !is_hex64(sha256) || name.empty() || name.find('\t') != std::string::npos ||
        name.find('\n') != std::string::npos || name.find('\r') != std::string::npos) {
        entries_.erase(name);
        return;
    }
    Entry entry;
    entry.stamp = stamp;
    entry.sha256 = sha256;
    entry.when = now;
    entries_[name] = entry;
}

void FileCheckCache::forget(const std::string& relative)
{
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.erase(key(relative));
}

size_t FileCheckCache::size() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

}  // namespace csi
