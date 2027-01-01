// The working code of game_rewrites.hpp (28 Dec 2026).

#include "game_rewrites.hpp"

#include "engine_internal.hpp"

namespace csi {
namespace game_rewrites {

namespace {

constexpr const char* kModelSounds = "csgo/modelsounds.cache";
constexpr long long kMostRead = 16LL * 1024 * 1024;  // ours has 0.15 MB

unsigned long number(const std::string& data, size_t at, int bytes)
{
    unsigned long out = 0;
    for (int i = 0; i < bytes; ++i) {
        out |= static_cast<unsigned long>(static_cast<unsigned char>(data[at + i])) << (8 * i);
    }
    return out;
}

// A name with its zero at the end, inside [at, end). Moves `at` behind it.
bool take_name(const std::string& data, size_t& at, size_t end, std::string& name)
{
    const size_t zero = data.find('\0', at);
    if (zero == std::string::npos || zero >= end || zero == at || zero - at > 260) {
        return false;
    }
    name = data.substr(at, zero - at);
    at = zero + 1;
    return std::all_of(name.begin(), name.end(), [](char c) { return c >= 0x20 && c < 0x7F; });
}

}  // namespace

// 2, 5, 0 and the number of models, four bytes each. Then for each model: how
// long its part is, its name, four bytes about its file, two for the number of
// sounds, and their names.
bool good_model_sounds(const std::string& data)
{
    if (data.size() < 16 || number(data, 0, 4) != 2 || number(data, 4, 4) != 5 || number(data, 8, 4) != 0) {
        return false;
    }
    const unsigned long models = number(data, 12, 4);
    size_t at = 16;
    for (unsigned long i = 0; i < models; ++i) {
        if (data.size() - at < 4) {
            return false;
        }
        const unsigned long length = number(data, at, 4);
        at += 4;
        if (length > data.size() - at) {
            return false;
        }
        const size_t end = at + length;
        std::string name;
        if (!take_name(data, at, end, name) || name.compare(0, 6, "models") != 0 || name.size() < 5 ||
            lower(name.substr(name.size() - 4)) != ".mdl" || name.find("..") != std::string::npos || end - at < 6) {
            return false;
        }
        const unsigned long sounds = number(data, at + 4, 2);
        at += 6;
        for (unsigned long s = 0; s < sounds; ++s) {
            if (!take_name(data, at, end, name)) {
                return false;
            }
        }
        if (at != end) {
            return false;
        }
    }
    return models > 0 && at == data.size();
}

// `stale` without those the game only wrote again. `here`: the record of what is
// installed.
std::vector<FileEntry> without_rewritten(Context& ctx, const std::string& install_dir, const std::vector<FileEntry>& stale,
                                         const Manifest& here)
{
    std::vector<FileEntry> out;
    for (const FileEntry& entry : stale) {
        bool fine = false;
        if (path_key(entry.path) == path_key(kModelSounds) && !entry.valve) {
            const std::string path = safe_join(install_dir, entry.path);
            const long long size = path.empty() ? -1 : file_size(path);
            const std::vector<FileEntry> had = manifest_files(here);
            const bool same_version = std::any_of(had.begin(), had.end(), [&](const FileEntry& one) {
                return path_key(one.path) == path_key(entry.path) && one.sha256 == entry.sha256;
            });
            std::string data;
            fine = same_version && size >= entry.size / 10 * 9 && size > 0 && size <= kMostRead && read_file(path, data) && good_model_sounds(data);
        }
        if (fine) {
            ctx.log("Left alone, as the game itself wrote it again: " + entry.path + ".");
        } else {
            out.push_back(entry);
        }
    }
    return out;
}

}  // namespace game_rewrites
}  // namespace csi
