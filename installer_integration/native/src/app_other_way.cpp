// The Controller's half of other_way.hpp (28 Dec 2026), and how the background
// work asks the player anything at all.

#include "app.hpp"

#include "i18n.hpp"
#include "other_way.hpp"

namespace csi {

// Puts a question in the window. Its answer comes back through answer(); the work
// can go on in the meantime. A new question makes an older one worthless.
unsigned Controller::ask(const std::string& text, const std::vector<std::pair<int, std::string>>& choices, int safe)
{
    Message m{Message::Info, tr("title.installer"), text, false};
    m.choices = choices;
    m.safe = safe;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        m.question = ++question_;
        answer_ = 0;
    }
    push(m);
    return m.question;
}

void Controller::answer(unsigned question, int choice)
{
    if (removal_answered(question, choice)) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (question == question_) {
        answer_ = choice;
    }
}

int Controller::answer_to(unsigned question)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const int out = question == question_ ? answer_ : 0;
    if (out != 0) {
        answer_ = 0;
    }
    return out;
}

// Waits for a yes or a no. Closing the question is a no.
bool Controller::ask_yes(Context& ctx, const std::string& text, const std::string& yes, const std::string& no)
{
    const unsigned question = ask(text, {{1, yes}, {2, no}}, 2);
    while (true) {
        ctx.check_cancel();
        const int said = answer_to(question);
        if (said != 0) {
            return said == 1;
        }
        touch();
        Sleep(100);
    }
}

unsigned Controller::offer_other_way()
{
    log("CS:GO still isn't coming from Steam.");
    return ask(tr("steam.no_luck") + "\n\n" + tr("steam.no_luck_detail"),
               {{other_way::SteamAgain, tr("steam.again")},
                {other_way::Wait, tr("steam.keep_waiting")},
                {other_way::GetHelp, tr("dialog.open_discord")}},
               other_way::Wait);
}

}  // namespace csi
