// Valve's files that are missing or wrong, put right from the player's own PC
// (28 Dec 2026). The install, updates and Repair all come here, after our own
// files are in place. Only the files named are touched.
//
//   1. a piece of a Valve file: cut out of our own folder, which mostly has it
//   2. CS:GO is in Steam: copied from there, each one checked. A real copy, never
//      shared with Steam's, so a broken shared file gets its own again
//   3. Steam's copy has them wrong too: Steam checks its copy. If that is the
//      player's own CS:GO he is asked first, as a check undoes what he changed
//   4. no CS:GO in Steam: he is asked first, as Steam then downloads all of it
//
// A no, or no luck: it stops with the names and what to do. What is right already
// stays, and the next try goes on from there.

#include "app.hpp"

#include "csgo_from_steam.hpp"
#include "i18n.hpp"
#include "steam_settings_copy.hpp"
#include "valve_files.hpp"

#include <algorithm>

namespace csi {

namespace {

InstallError stopped(const char* words, const std::vector<FileEntry>& left, const std::string& why)
{
    InstallError error(InstallError::FromSteam, why + " " + std::to_string(left.size()) + " of CS:GO's own files are left: " + valve_files::names(left, 30));
    error.plain = tr(words, {valve_files::names(left, 5)});
    return error;
}

}  // namespace

// Valve's files that are missing or wrong (app_valve_files.cpp).
std::vector<FileEntry> Controller::take_valve_files(Context& ctx, const csgo_from_steam::Found& steam, std::vector<FileEntry> todo,
                                                    const std::string& dest, FileCheckCache& known, bool share, const ProgressFn& progress)
{
    if (steam.state.ready) {
        todo = csgo_from_steam::copy_files(ctx, steam.folder, todo, dest, share, progress, known);
    }
    todo = valve_files::cut_out(ctx, dest, todo, dest, known);
    if (steam.state.ready) {
        todo = valve_files::cut_out(ctx, steam.folder, todo, dest, known);
    }
    save_file_check(dest, known);
    return todo;
}

// Fetches the files that are exactly Valve's from the player's own Steam, never
// from us.
void Controller::bring_valve_files(Context& ctx, const Manifest& release, std::vector<FileEntry> todo, const std::string& dest,
                                   FileCheckCache& known, bool offer_removal)
{
    if (todo.empty()) {
        return;
    }
    static const char* const kStage = "Putting CS:GO's own files right from Steam";
    set_stage(kStage);
    log("CS:GO's own files to put right: " + valve_files::names(todo, 30));
    const steam_settings::Say line = [this](const std::string& text) { log(text); };
    const auto show = [this](const char* title, const std::string& detail) { set_status(tr(title), Tone::Normal, &detail); };
    const ProgressFn progress = [this](long long done, long long total) {
        touch();
        set_detail(tr("progress.of", {human_size(static_cast<double>(done)), human_size(static_cast<double>(total))}));
    };
    show("steam.copying", std::string());
    todo = take_valve_files(ctx, csgo_from_steam::look(), todo, dest, known, false, progress);

    steam_check::End check = steam_check::End::Done;
    csgo_from_steam::Found steam = csgo_from_steam::look();
    if (!todo.empty() && steam.state.ready) {
        // Steam's copy has them wrong, or not at all.
        const bool fetched = csgo_from_steam::fetched_by_us(steam);
        if (steam.app != steam_game::kCsgo) {
            throw stopped("valve.check_yourself", todo, "They are wrong in Steam's copy too, and that is a branch of app 730.");
        }
        if (!fetched && !ask_yes(ctx, tr("valve.ask_check") + "\n\n" + tr("valve.ask_check_detail"), tr("valve.yes_check"), tr("valve.not_now"))) {
            throw stopped("valve.refused", todo, "The player doesn't want Steam to check CS:GO.");
        }
        if (!steam_settings::keep_before_asking(line)) {
            throw stopped("steam.settings_unsafe", todo, "Steam was not asked, as the game's settings could not be made safe first.");
        }
        // Steam may write into files that both folders share.
        const std::vector<FileEntry> shared = valve_files::shared_with_steam(dest, manifest_files(release));
        show("steam.checking", tr("steam.checking_detail"));
        set_busy(true);
        check = wait_for_steam_check(ctx, steam.app);
        if (check != steam_check::End::Offline) {  // offline, Steam's copy can't get any better
            wait_for_steam(ctx, 0, 0, std::string(), true);
        }
        set_busy(false);
        steam = csgo_from_steam::look();
        set_stage(kStage);
        for (const FileEntry& entry : find_stale_files(ctx, dest, shared, nullptr, &known)) {
            const bool there = std::any_of(todo.begin(), todo.end(), [&](const FileEntry& one) { return one.path == entry.path; });
            if (!there) {
                todo.push_back(entry);
            }
        }
        show("steam.copying", std::string());
        todo = take_valve_files(ctx, steam, todo, dest, known, false, progress);
    } else if (!todo.empty()) {
        const std::string size = human_size(static_cast<double>(steam_game::kSteamDownload));
        if (!ask_yes(ctx, tr("valve.ask_download") + "\n\n" + tr("valve.ask_download_detail", {size, human_size(static_cast<double>(steam_game::kSteamSize))}),
                     tr("valve.yes_download"), tr("valve.not_now"))) {
            throw stopped("valve.refused", todo, "The player doesn't want Steam to download CS:GO.");
        }
        const steam_game::Room room = check_steam_room(steam, dest, todo);
        wait_for_steam(ctx, 0, 0, room.one_drive ? dest.substr(0, 2) : std::string());
        steam = csgo_from_steam::look();
        set_stage(kStage);
        show("steam.copying", std::string());
        todo = take_valve_files(ctx, steam, todo, dest, known, false, progress);
    }
    if (!todo.empty() && check != steam_check::End::Done) {
        // Says nothing about CS:GO itself, only that Steam has not looked at all of it.
        const bool begun = check == steam_check::End::Unfinished;
        set_stage(begun ? "Steam did not finish checking its CS:GO" : "Steam did not check its CS:GO");
        throw stopped(begun ? "steam.check_unfinished" : check == steam_check::End::Offline ? "steam.offline" : "steam.not_checked", todo,
                      begun ? "Steam's check of its copy was cut off."
                            : check == steam_check::End::Offline ? "Steam is offline or signed out, so it did not check its copy."
                                                                 : "Steam was asked to check its copy, but its log shows no check.");
    }
    if (!todo.empty()) {
        // Our install numbers show this step's name: many of them means Valve
        // changed CS:GO (READ ME - easier downloads, "If Valve changes CS:GO").
        set_stage("Steam's CS:GO is not the one on our list");
        throw stopped("valve.no_luck", todo, "Steam's copy doesn't have them right.");
    }
    if (offer_removal && csgo_from_steam::fetched_by_us(csgo_from_steam::look())) {
        offer_to_remove_steams_copy();
    }
}

}  // namespace csi
