// "Steam can take its CS:GO away again" (28 Dec 2026): the Controller's part of
// what happens once everything is in our folder and checked.
//
// Steam asks in a window of its own, and that one covered our explanation (real
// test of that day). So ours comes first, and Steam is only asked after the
// player's press: as many presses as before, and the install never waits for it.
// Steam takes its copy away itself. A no, here or there, changes nothing for us.

#include "app.hpp"

#include "csgo_from_steam.hpp"
#include "i18n.hpp"
#include "steam_settings_copy.hpp"

namespace csi {

void Controller::offer_to_remove_steams_copy()
{
    csgo_from_steam::forget_asked();
    // removal_question_ is set before the window can see the question.
    Message m{Message::Info, tr("title.installer"), tr("steam.remove") + "\n\n" + tr("steam.remove_detail"), false};
    m.choices = {{1, tr("steam.remove_yes")}, {2, tr("valve.not_now")}};
    m.safe = 2;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        m.question = removal_question_ = ++question_;
        answer_ = 0;
    }
    push(m);
}

// True: it was the answer to that question, and is dealt with here.
bool Controller::removal_answered(unsigned question, int choice)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (question == 0 || question != removal_question_) {
            return false;
        }
        removal_question_ = 0;
    }
    if (choice != 1) {
        log("Steam keeps its CS:GO.");
        return true;
    }
    run([this]() {
        const steam_settings::Say line = [this](const std::string& text) { log(text); };
        // The settings as they are now, not as they were when the question came.
        if (!steam_settings::keep_before_asking(line)) {
            push({Message::Warning, tr("title.installer"), tr("steam.remove_unsafe"), false});
            return;  // Steam keeps its copy, which harms nothing
        }
        log("Asked Steam to uninstall its CS:GO.");
        csgo_from_steam::ask_steam_to_remove();
        steam_settings::watch_removal(line);
    });
    return true;
}

}  // namespace csi
