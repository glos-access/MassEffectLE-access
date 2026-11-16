#include "subtitles.h"

#include "game/game_ui.h"
#include "log.h"
#include "speech.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace Subtitles {

namespace {

// The last value read from the game, empty included. A line is new when the field changes to a
// non-empty value — so the same text said twice, with the subtitle cleared in between, is spoken
// twice, while a line that just stays up is spoken once.
std::string gLastSeen;

// The speaker of the last spoken line. A line by the same speaker is spoken without the name; a
// long silence forgets the speaker, so the next scene names them again.
std::string gLastSpeaker;
uint64_t gLastLineTick = 0;
constexpr uint64_t kSpeakerMemoryMs = 30000;

// The game writes "Name: line". A colon in the line itself is not a speaker: the prefix must be
// short and free of sentence punctuation. Empty when the line has no speaker.
std::string SpeakerOf(const std::string& text)
{
    const size_t colon = text.find(": ");
    if (colon == std::string::npos || colon == 0 || colon > 64) // bytes: a Cyrillic letter is two
        return {};
    const std::string name = text.substr(0, colon);
    if (name.find_first_of(".!?:;\"") != std::string::npos)
        return {};
    return name;
}

// A line can reach us twice: from its voice-line node and from BioSubtitles.
std::string gLastSpoken;
uint64_t gLastSpokenTick = 0;
constexpr uint64_t kSameLineMs = 5000;

void SpeakLine(const std::string& text)
{
    const uint64_t now = GetTickCount64();
    if (text == gLastSpoken && now - gLastSpokenTick < kSameLineMs)
        return;
    gLastSpoken = text;
    gLastSpokenTick = now;
    if (now - gLastLineTick > kSpeakerMemoryMs)
        gLastSpeaker.clear();
    gLastLineTick = now;

    const std::string speaker = SpeakerOf(text);
    if (!speaker.empty() && speaker == gLastSpeaker) {
        Speech::Speak(text.substr(speaker.size() + 2));
        return;
    }
    gLastSpeaker = speaker;
    Speech::Speak(text);
}

} // namespace

void OnTick()
{
    if (!GameUI::Ready())
        return;
    // Lines whose subtitle the render thread draws (cutscene lines over Bink shots).
    for (const std::string& line : GameUI::NewRenderThreadSubtitles()) {
        LOG_INFO("Subtitle (render thread): %s", line.c_str());
        SpeakLine(line);
    }
    GameUI::SubtitleInfo sub = GameUI::CurrentSubtitle();
    std::string text = sub.available ? sub.text : std::string();
    if (text == gLastSeen)
        return;
    gLastSeen = text;
    if (text.empty())
        return;

    LOG_INFO("Subtitle (mode %d%s): %s", sub.renderMode, sub.alert ? ", alert" : "", text.c_str());
    SpeakLine(text);
}

} // namespace Subtitles
