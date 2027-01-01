// Taking files out of a made-up Steam folder (28 Dec 2026): Steam's own files
// must be the same afterwards, whatever an earlier try left behind.
//   steam_copy_tests <an empty folder on an NTFS drive>
#include "csgo_from_steam.hpp"
#include "engine_internal.hpp"

#include <cstdio>
#include <fstream>

using namespace csi;

static int failed = 0;
static void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failed += ok ? 0 : 1;
}

static int names_of(const std::string& path)
{
    HANDLE h = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h, &info);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return ok ? static_cast<int>(info.nNumberOfLinks) : -1;
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    const std::string steam = join_path(argv[1], "steam"), ours = join_path(argv[1], "ours");
    std::vector<FileEntry> entries;
    for (const char* name : {"csgo\\big.vpk", "bin\\big.dll", "csgo\\small.cfg", "csgo\\changed.vpk"}) {
        const std::string path = join_path(steam, name);
        make_dirs(parent_path(path));
        make_dirs(parent_path(join_path(ours, name)));
        std::string body(std::string(name).find("big") != std::string::npos ? 2500000 : 3000, 'x');
        body += name;
        std::ofstream(widen(path).c_str(), std::ios::binary) << body;
        FileEntry entry;
        entry.path = name;
        entry.size = static_cast<long long>(body.size());
        entry.sha256 = std::string(name).find("changed") != std::string::npos ? std::string(64, 'a') : sha256_bytes(body);
        entries.push_back(entry);
    }
    const auto whole = [&]() {
        bool ok = true;
        for (size_t i = 0; i + 1 < entries.size(); ++i) {
            ok = ok && sha256_file(join_path(steam, entries[i].path), nullptr, nullptr) == entries[i].sha256;
        }
        return ok && file_size(join_path(steam, entries[3].path)) == entries[3].size;
    };
    Context ctx;
    ctx.log = [](const std::string&) {};
    const auto take = [&](bool share) {
        FileCheckCache known;
        return csgo_from_steam::copy_files(ctx, steam, entries, ours, share, nullptr, known);
    };
    const std::string big = join_path(steam, "csgo\\big.vpk"), our_big = join_path(ours, "csgo\\big.vpk");

    // What a power cut can leave: unfinished files that ARE Steam's own files.
    const auto leave = [&]() {
        bool ok = true;
        for (const FileEntry& entry : entries) {
            const std::string part = join_path(ours, entry.path) + ".part";
            remove_file(part);
            ok = CreateHardLinkW(widen(part).c_str(), widen(join_path(steam, entry.path)).c_str(), nullptr) && ok;
        }
        return ok;
    };
    check(leave(), "leftovers made");
    std::vector<FileEntry> rest = take(false);
    check(rest.size() == 1 && rest[0].path == entries[3].path, "copied, and the changed one is left for us");
    check(whole(), "Steam's files are whole after copying over leftovers");
    check(names_of(our_big) == 1, "the player's own CS:GO is never shared");

    leave();
    rest = take(true);
    check(rest.size() == 1 && whole(), "the same when sharing");
    check(names_of(our_big) == 2 && names_of(join_path(ours, "bin\\big.dll")) == 1 && names_of(join_path(ours, "csgo\\small.cfg")) == 1,
          "only the big file is shared, no program and no small file");

    // Our own update unpacks to the same unfinished name.
    const std::string part = our_big + ".part", gz = our_big + ".part.gz";
    CreateHardLinkW(widen(part).c_str(), widen(big).c_str(), nullptr);
    std::ofstream(widen(gz).c_str(), std::ios::binary) << "not packed at all";
    check(!gunzip_file(gz, part, nullptr).empty() && whole(), "an update never writes into Steam's file");
    remove_file(part);
    remove_file(gz);

    // Steam's uninstall takes its own names away.
    remove_tree(steam);
    check(sha256_file(our_big, nullptr, nullptr) == entries[0].sha256 && names_of(our_big) == 1, "our file is whole after Steam's copy is gone");
    remove_tree(ours);
    std::printf(failed ? "%d WENT WRONG\n" : "ALL GOOD\n", failed);
    return failed ? 1 : 0;
}
