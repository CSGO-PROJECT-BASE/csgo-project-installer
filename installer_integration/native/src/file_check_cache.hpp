// Checksums the installer has already worked out, so a check that follows
// soon after does not read those files again: the check against the newest
// release at the end of an install (the files were checked while they were
// being unpacked), or "Check files" after an install that was cut short.
//
// An entry only counts while the file's size, last-change time and creation
// time are exactly what they were when the file was read, and only for a
// day. A check a day or more later reads every file again, so it also finds
// a file the drive itself has damaged.
//
// No Windows code here, so it can be tested anywhere.
#pragma once

#include <map>
#include <mutex>
#include <string>

namespace csi {

// A file's size and times (Windows file times), to notice that it changed.
struct FileStamp {
    long long size = -1;
    unsigned long long written = 0;  // last change
    unsigned long long created = 0;
    bool known() const { return size >= 0 && written != 0; }
    bool operator==(const FileStamp& other) const
    {
        return size == other.size && written == other.written && created == other.created;
    }
    bool operator!=(const FileStamp& other) const { return !(*this == other); }
};

class FileCheckCache {
public:
    static constexpr long long kMaxAgeSeconds = 24 * 60 * 60;

    // Reads what save_text() wrote. Anything unreadable, and anything older
    // than a day (by `now`, seconds since 1970), is left out.
    void load_text(const std::string& text, long long now);
    std::string save_text() const;

    // The checksum recorded for this file, if its stamp is unchanged.
    bool lookup(const std::string& relative, const FileStamp& stamp, std::string& sha256) const;
    void record(const std::string& relative, const FileStamp& stamp, const std::string& sha256, long long now);
    void forget(const std::string& relative);
    size_t size() const;

    // The same file however the path is written: lower case, forward slashes.
    static std::string key(const std::string& relative);

private:
    struct Entry {
        FileStamp stamp;
        std::string sha256;
        long long when = 0;
    };
    mutable std::mutex mutex_;
    std::map<std::string, Entry> entries_;
};

}  // namespace csi
