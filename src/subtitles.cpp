#include "subtitles.h"

#include "game/game_ui.h"
#include "log.h"
#include "speech.h"

#include <string>

namespace Subtitles {

namespace {

// The last value read from the game, empty included. A line is new when the field changes to a
// non-empty value — so the same text said twice, with the subtitle cleared in between, is spoken
// twice, while a line that just stays up is spoken once.
std::string gLastSeen;

} // namespace

void OnTick()
{
    if (!GameUI::Ready())
        return;
    GameUI::SubtitleInfo sub = GameUI::CurrentSubtitle();
    std::string text = sub.available ? sub.text : std::string();
    if (text == gLastSeen)
        return;
    gLastSeen = text;
    if (text.empty())
        return;

    LOG_INFO("Subtitle (mode %d%s): %s", sub.renderMode, sub.alert ? ", alert" : "", text.c_str());
    Speech::Speak(text);
}

} // namespace Subtitles
