// ---------------------------------------------------------------------------
// The help links and messages shown to players.
//
// Split out of engine.cpp on 19 Dec 2026.
// ---------------------------------------------------------------------------

#include "engine_internal.hpp"

namespace csi {

// ---------------------------------------------------------------------------
// Help for players: the Discord invite and problem reports
// ---------------------------------------------------------------------------
HelpInfo fetch_help_info()
{
    HelpInfo info;
    info.base_url = test_mode() && !env("CS_HELP_URL").empty() ? strip_slash(env("CS_HELP_URL"))
                                                               : std::string("https://discord.example.com");
    info.invite = "https://www.example.com";
    // release_config.json can move either without a new installer.
    std::string body;
    NetError error;
    Json config;
    bool have_config = false;
    try {
        Context quiet;
        quiet.log = [](const std::string&) {};
        config = release_config(quiet);  // the copy fetched a moment ago, when there is one
        have_config = true;
    } catch (const InstallError&) {
    }
    if (have_config) {
        const std::string help = strip_slash(config["help_url"].str());
        // HTTPS only (26 Oct 2026): an old http help_url in release_config.json
        // is ignored and the secure address above is used instead.
        if (starts_with(help, "https://")) {
            info.base_url = help;
        }
        const std::string invite = trim(config["discord_invite_url"].str());
        if (starts_with(invite, "https://")) {
            info.invite = invite;
            info.invite_from_config = true;
        }
        // A newer installer, when the release lists one (with its checksum).
        info.installer_version = trim(config["installer_version"].str());
        if (!plain_version(info.installer_version)) {
            info.installer_version.clear();  // only digits and dots: it becomes part of a file name
        }
        info.installer_sha256 = lower_hex(config["installer_sha256"].str());
        if (!is_sha256(info.installer_sha256)) {
            // 7 Oct 2026: no usable checksum means the new installer
            // could never be accepted, so it is not offered at all. Before,
            // the player was offered it and then told it could not be fetched.
            info.installer_version.clear();
        }
        for (const Json& item : config["installer_urls"].items()) {
            const std::string url = trim(item.str());
            if (starts_with(url, "https://")) {
                info.installer_urls.push_back(url);
            }
        }
        const std::string single = trim(config["installer_url"].str());
        if (starts_with(single, "https://") &&
            std::find(info.installer_urls.begin(), info.installer_urls.end(), single) == info.installer_urls.end()) {
            info.installer_urls.insert(info.installer_urls.begin(), single);
        }
        if (test_mode()) {
            for (const Json& item : config["installer_urls"].items()) {
                const std::string url = trim(item.str());
                if (starts_with(url, "http://127.0.0.1")) {
                    info.installer_urls.push_back(url);
                }
            }
        }
    }
    if (http_get_text(info.base_url + "/v1/installer/help", body, error, 1)) {
        const Json reply = Json::parse(body);
        const std::string invite = trim(reply["discordInvite"].str());
        if (!info.invite_from_config && starts_with(invite, "https://")) {
            info.invite = invite;
        }
        info.accepting_reports = reply["acceptingReports"].boolean(false);
        info.reachable = true;
    }
    return info;
}

}  // namespace csi
