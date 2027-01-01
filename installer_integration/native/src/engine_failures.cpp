// ---------------------------------------------------------------------------
// Turning a failure into plain words for the player.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

// ---------------------------------------------------------------------------
// Plain words
// ---------------------------------------------------------------------------
std::string stage_in_plain_terms(const std::string& stage, bool english)
{
    auto say = [english](const char* key, const std::string& value = std::string()) {
        return english ? tr_en(key, {value}) : tr(key, {value});
    };
    const std::string s = lower(stage);
    if (contains(s, "prerequisite") && contains(s, "download")) {
        return say("stage.part_download");
    }
    if (contains(s, "prerequisite") && contains(s, "install")) {
        return say("stage.part_install");
    }
    if (contains(s, "release configuration")) {
        return say("stage.version");
    }
    if (contains(s, "download")) {
        return say("stage.download");
    }
    if (contains(s, "steam")) {
        return say("stage.steam");
    }
    if (contains(s, "launcher")) {
        return say("stage.launcher");
    }
    if (contains(s, "shortcut")) {
        return say("stage.shortcut");
    }
    if (contains_any(s, {"update", "manifest", "baseline", "compar"})) {
        return say("stage.update");
    }
    if (contains(s, "uninstall") || contains(s, "remov")) {
        return say("stage.remove");
    }
    if (contains(s, "starting")) {
        return say("stage.starting");
    }
    return stage.empty() ? say("stage.unknown") : say("stage.other", stage);
}

// What a failure means and what to try, in plain words. In the player's
// language, or English for the details file and reports.
void diagnose(const InstallError& error, std::vector<std::string>& what, std::vector<std::string>& fix, bool english)
{
    auto say = [english](const char* key) { return english ? tr_en(key) : tr(key); };
    what.clear();
    fix.clear();
    const std::string blob = lower(std::string(error.what()));
    auto has = [&](std::initializer_list<const char*> needles) { return contains_any(blob, needles); };

    if (error.kind == InstallError::Integrity) {
        what.push_back(say("diag.mismatch"));
        fix.push_back(say("fix.run_again_fresh"));
        fix.push_back(say("fix.other_network_antivirus"));
        return;
    }
    if (error.kind == InstallError::Network) {
        if (has({"answered 404", "answered 410"})) {
            what.push_back(say("diag.not_found"));
            fix.push_back(say("fix.try_minutes"));
        } else if (has({"answered 401", "answered 403"})) {
            what.push_back(say("diag.refused"));
            fix.push_back(say("fix.try_shortly"));
        } else {
            // 10 Nov 2026: the update files were stopped early.
            what.push_back(say(error.stopped_early ? "diag.stopped_connection" : "diag.unreachable"));
            fix.push_back(say("fix.check_connection"));
            fix.push_back(say("fix.vpn"));
            fix.push_back(say("fix.public_wifi"));
        }
        return;
    }
    if (!error.plain.empty() && (!english || error.kind == InstallError::FromSteam)) {
        what.push_back(english ? std::string(error.what()) : error.plain);
        fix.push_back(say(error.kind == InstallError::Disk ? "fix.free_space" : "fix.ask_for_help"));
        return;
    }
    if (error.kind == InstallError::Disk && error.stopped_early) {
        // 10 Nov 2026: the update files were stopped as soon as one
        // could not be written because the drive is full.
        what.push_back(say("diag.stopped_disk"));
        fix.push_back(say("fix.free_space_update"));
        return;
    }
    if (error.kind == InstallError::Disk || has({"not enough free disk space", "not enough space", "no space left"})) {
        what.push_back(say("diag.no_space"));
        fix.push_back(say("fix.free_space"));
        return;
    }
    if (error.kind == InstallError::Permission || has({"access is denied", "permission"})) {
        what.push_back(say("diag.permission"));
        fix.push_back(say("fix.close_if_open"));
        fix.push_back(say("fix.other_folder"));
        return;
    }
    if (error.kind == InstallError::LauncherMissing) {
        what.push_back(say("diag.launcher_missing"));
        fix.push_back(say("fix.try_again_send"));
        return;
    }
    what.push_back(say("diag.unexpected"));
    fix.push_back(say("fix.run_again"));
    fix.push_back(say("fix.send_details"));
}

}  // namespace csi
