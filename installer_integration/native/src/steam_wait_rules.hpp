// Waiting for CS:GO in Steam: what to show and what to do next (28 Dec 2026).
// No files, no windows, so the whole wait can be checked with made-up looks.
// app_csgo_from_steam.cpp takes a look every two seconds and does what this says.
//
// Everything runs by itself but the presses inside Steam:
//   no Steam            its page opens, and this goes on once Steam is there
//   Steam closed        it is opened, a few times at most, then the player does it
//   not signed in       wait
//   signed in           its install window is asked for
//   nothing comes       after our game ran: Steam has to be opened again.
//                       Else: the shop page, where CS:GO goes into the library
//   paused, or queued   say so, and what to press
#pragma once

#include "steam_game_rules.hpp"

namespace csi {
namespace steam_wait {

enum class Shown { Nothing, GetSteam, OpenSteam, OpenItYourself, Ask, OpenAgain, AddToLibrary, Loading, Queued, Paused, Checking, Ready };

struct Look {
    double now = 0;                 // seconds, from any start
    bool steam = false;             // Steam is on this PC
    bool running = false;
    bool signed_in = false;
    bool counts_as_installed = false;  // steam_log::counts_as_installed
    bool queued = false;            // steam_log::Work::queued
    bool paused = false;            // steam_log::Work::paused
    long long library = 0;          // steam_client::library_stamp
    steam_game::Progress state;
};

struct Next {
    Shown show = Shown::Nothing;
    bool changed = false;     // other words than at the last look
    bool open_site = false;
    bool open_steam = false;
    bool ask = false;         // Steam's install window
    bool open_shop = false;   // CS:GO's page inside Steam
    bool offer_other = false; // it takes very long: offer another way (other_way.hpp)
};

constexpr double kNothingCame = 10;    // after our game ran, no window ever comes
constexpr double kOpenShopAfter = 60;  // the real test took 39 seconds from the window to the press
constexpr double kOpenSteamAgain = 60;
constexpr int kMostOpens = 3;          // somebody who closes it again and again doesn't want it open
constexpr double kOpensWithin = 20;    // from opening Steam until its program runs
constexpr int kMostAsks = 3;           // while CS:GO's page is open
constexpr int kQueuedLooks = 5;        // Steam puts everything in its queue for a moment
constexpr int kPausedLooks = 3;        // it also "pauses" when it closes
constexpr double kOfferAfter = 120;    // of waiting for a press in Steam
constexpr double kOfferLate = 600;     // of getting, opening or restarting Steam, or of a download that stands still

class Waiting {
public:
    // `checking`: Steam was asked to check its copy, so it has the game already.
    explicit Waiting(bool checking) : checking_(checking) {}

    Next look(const Look& at)
    {
        Next out;
        if (at.state.ready) {
            return say(out, Shown::Ready, at);
        }
        if (!at.steam) {
            out.open_site = shown_ != Shown::GetSteam;
            return say(out, Shown::GetSteam, at);
        }
        closed_ = at.running ? 0 : closed_ + 1;
        if (closed_ > 0) {
            asked_ = false;  // a Steam that starts again is asked again
            if (closed_ < 3) {
                return same(out, at);  // it may be putting an update of its own in
            }
            if (shown_ == Shown::OpenAgain && opens_ >= kMostOpens) {
                opens_ = kMostOpens - 1;  // closed because we asked for it: that one we owe
            }
            const double since = opened_at_ < 0 ? kOpenSteamAgain : at.now - opened_at_;
            if (opens_ >= kMostOpens) {
                return since < kOpensWithin && shown_ == Shown::OpenSteam ? same(out, at) : say(out, Shown::OpenItYourself, at);
            }
            if (since >= kOpenSteamAgain) {
                out.open_steam = true;
                opened_at_ = at.now;
                ++opens_;
            }
            return say(out, Shown::OpenSteam, at);
        }
        if (!at.signed_in) {
            asked_ = false;
            return say(out, Shown::OpenSteam, at);
        }
        opened_at_ = -1;
        queued_ = at.state.known && at.queued ? queued_ + 1 : 0;
        paused_ = at.state.known && at.paused ? paused_ + 1 : 0;
        const bool at_it = steam_game::steam_is_at_it(at.state, checking_);
        const bool ask_now = ask_.look(at.state.known, at_it);
        // Its note about the game (state 1538) comes when Steam stops by itself,
        // the player's own Pause is only in its log.
        if ((at.state.known && at.state.paused) || paused_ >= kPausedLooks) {
            return say(out, Shown::Paused, at);
        }
        if (queued_ >= kQueuedLooks) {
            asked_ = false;
            return say(out, Shown::Queued, at);
        }
        if (at_it) {
            asked_ = false;
            return say(out, checking_ ? Shown::Checking : Shown::Loading, at);
        }
        if (!asked_) {
            if (!ask_now) {
                return same(out, at);  // Steam may only be writing its notes
            }
            asked_ = out.ask = true;
            asked_at_ = at.now;
            shop_opened_ = false;
            asks_ = 0;
            library_ = at.library;
            return say(out, Shown::Ask, at);
        }
        if (at.state.known) {
            return same(out, at);
        }
        if (at.counts_as_installed) {
            return at.now - asked_at_ >= kNothingCame ? say(out, Shown::OpenAgain, at) : same(out, at);
        }
        if (shown_ == Shown::OpenAgain) {
            asked_ = false;  // Steam was opened again so quickly that no look saw it closed
            return same(out, at);
        }
        if (!shop_opened_ && at.now - asked_at_ >= kOpenShopAfter) {
            shop_opened_ = out.open_shop = true;
            library_ = at.library;
            return say(out, Shown::AddToLibrary, at);
        }
        if (shop_opened_ && at.library != library_ && asks_ < kMostAsks) {
            // Something new in the library: the install window can come now.
            library_ = at.library;
            out.ask = true;
            ++asks_;
            return say(out, Shown::Ask, at);
        }
        return same(out, at);
    }

    // The player keeps waiting: the same question comes back later, not at once.
    void ask_later(double now)
    {
        offered_ = false;
        quiet_until_ = now + kOfferLate;
    }

private:
    Next say(Next out, Shown show, const Look& at)
    {
        out.changed = show != shown_;
        if (out.changed && !(show == Shown::Ask && shown_ == Shown::AddToLibrary) && !(show == Shown::AddToLibrary && shown_ == Shown::Ask)) {
            since_ = at.now;
            offered_ = false;
        }
        shown_ = show;
        return same(out, at);
    }

    Next same(Next out, const Look& at)
    {
        out.show = shown_;
        const bool press = shown_ == Shown::Ask || shown_ == Shown::AddToLibrary;
        const bool other = shown_ == Shown::GetSteam || shown_ == Shown::OpenSteam || shown_ == Shown::OpenAgain ||
                           shown_ == Shown::Paused || shown_ == Shown::Queued;
        if (!offered_ && at.now >= quiet_until_ && (shown_ == Shown::OpenItYourself || (press && at.now - since_ >= kOfferAfter) || (other && at.now - since_ >= kOfferLate))) {
            offered_ = out.offer_other = true;
        }
        return out;
    }

    double quiet_until_ = 0;
    bool checking_;
    steam_game::AskSteam ask_;
    Shown shown_ = Shown::Nothing;
    double since_ = 0;
    double asked_at_ = 0;
    double opened_at_ = -1;
    long long library_ = 0;
    int closed_ = 0;
    int opens_ = 0;
    int asks_ = 0;
    int queued_ = 0;
    int paused_ = 0;
    bool asked_ = false;
    bool shop_opened_ = false;
    bool offered_ = false;
};

}  // namespace steam_wait
}  // namespace csi
