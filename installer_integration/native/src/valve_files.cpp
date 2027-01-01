// The working code of valve_files.hpp (28 Dec 2026).

#include "engine_internal.hpp"

#include "valve_files.hpp"

namespace csi {
namespace valve_files {

namespace {

struct Closing {
    HANDLE h;
    ~Closing()
    {
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
};

HANDLE open_to_read(const std::string& path)
{
    return CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

// Writes the parts, one after the other, into `out`. False: not to be had there.
bool write_parts(Context& ctx, const std::string& folder, const FileEntry& entry, HANDLE out, Sha256Stream& sum)
{
    std::vector<char> buffer(256 * 1024);
    for (const FilePart& part : entry.made_from) {
        const std::string from = safe_join(folder, part.file);
        const Closing in{from.empty() ? INVALID_HANDLE_VALUE : open_to_read(from)};
        LARGE_INTEGER at{};
        at.QuadPart = part.at;
        if (in.h == INVALID_HANDLE_VALUE || !SetFilePointerEx(in.h, at, nullptr, FILE_BEGIN)) {
            return false;
        }
        for (long long left = part.size; left > 0;) {
            ctx.check_cancel();
            DWORD got = 0, put = 0;
            if (!ReadFile(in.h, buffer.data(), static_cast<DWORD>(std::min<long long>(left, static_cast<long long>(buffer.size()))), &got, nullptr) || got == 0) {
                return false;
            }
            if (!WriteFile(out, buffer.data(), got, &put, nullptr) || put != got) {
                throw InstallError(InstallError::Disk, "Not enough free disk space for " + entry.path + ".");
            }
            sum.update(buffer.data(), got);
            left -= got;
        }
    }
    return true;
}

// Makes one of Valve's files out of the parts it is stored in on the player's
// PC.
bool cut_one(Context& ctx, const std::string& folder, const FileEntry& entry, const std::string& dest)
{
    long long size = 0;
    for (const FilePart& part : entry.made_from) {
        if (part.at < 0 || part.size <= 0) {
            return false;
        }
        size += part.size;
    }
    if (size != entry.size) {
        return false;
    }
    make_dirs(parent_path(dest));
    const std::string made = dest + ".part";
    remove_file(made);  // never write into one left behind: it can be Steam's own file (csgo_from_steam.cpp)
    bool good = false;
    try {
        const Closing out{CreateFileW(widen(made).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (out.h == INVALID_HANDLE_VALUE) {
            throw InstallError(InstallError::Permission, entry.path + " could not be written (" + windows_error(GetLastError()) + ").");
        }
        Sha256Stream sum;
        good = write_parts(ctx, folder, entry, out.h, sum) && sum.finish() == entry.sha256;
    } catch (...) {
        remove_file(made);
        throw;
    }
    if (good && !replace_file(made, dest)) {
        const DWORD code = GetLastError();
        remove_file(made);
        throw InstallError(InstallError::Permission, entry.path + " could not be replaced (" + windows_error(code) +
                                                         "). Close the game and the launcher, then try again.");
    }
    if (!good) {
        remove_file(made);
    }
    return good;
}

}  // namespace

Split split(const std::vector<FileEntry>& entries)
{
    Split out;
    for (const FileEntry& entry : entries) {
        (entry.valve ? out.valve : out.ours).push_back(entry);
    }
    return out;
}

long long bytes(const std::vector<FileEntry>& entries)
{
    long long total = 0;
    for (const FileEntry& entry : entries) {
        total += entry.size;
    }
    return total;
}

// Makes those that are a piece of a file in `folder` (our own install, or CS:GO
// in Steam, which is only read). Gives back the rest.
std::vector<FileEntry> cut_out(Context& ctx, const std::string& folder, const std::vector<FileEntry>& entries,
                               const std::string& install_dir, FileCheckCache& known)
{
    std::vector<FileEntry> rest;
    for (const FileEntry& entry : entries) {
        ctx.check_cancel();
        const std::string dest = safe_join(install_dir, entry.path);
        if (dest.empty() || entry.made_from.empty() || !is_sha256(entry.sha256) || is_player_owned(entry.path) ||
            !cut_one(ctx, folder, entry, dest)) {
            rest.push_back(entry);
            continue;
        }
        FileStamp stamp;
        if (file_stamp(dest, stamp)) {
            known.record(entry.path, stamp, entry.sha256, unix_now());
        }
    }
    return rest;
}

// The Valve files here that are one and the same file as Steam's (see the top of
// csgo_from_steam.hpp). Steam may write into those when it checks its copy.
std::vector<FileEntry> shared_with_steam(const std::string& install_dir, const std::vector<FileEntry>& entries)
{
    std::vector<FileEntry> out;
    for (const FileEntry& entry : entries) {
        const std::string path = entry.valve ? safe_join(install_dir, entry.path) : std::string();
        if (path.empty()) {
            continue;
        }
        const Closing file{CreateFileW(widen(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING, 0, nullptr)};
        BY_HANDLE_FILE_INFORMATION info{};
        if (file.h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file.h, &info) && info.nNumberOfLinks > 1) {
            out.push_back(entry);
        }
    }
    return out;
}

std::string names(const std::vector<FileEntry>& entries, size_t most)
{
    std::string text;
    for (size_t i = 0; i < entries.size() && i < most; ++i) {
        text += (i ? ", " : "") + entries[i].path;
    }
    return entries.size() > most ? text + ", +" + std::to_string(entries.size() - most) : text;
}

}  // namespace valve_files
}  // namespace csi
