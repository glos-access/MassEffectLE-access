// Text that cinematics put on screen outside the subtitle panel, read out when it appears.
// Part of plugin.cpp's translation unit (needs the SDK and GameUI::StringRef).
//
// BioSeqAct_ShowIntroText: the opening's text card ("In the year 2148, explorers on Mars ...",
// strref 153106 in BIOA_NOR10_13_LAY). The text comes from the game's own string table, so it is
// read in the game's language. The audio description of that clip leaves the card to this reader.

namespace CinematicText {

namespace {
ULONGLONG gIntroSpokenAt = 0;  // GetTickCount64 when the intro card was read, 0 = not pending
constexpr ULONGLONG kIntroCardMs = 25000;  // the card stays ~20 s
} // namespace

/// A skipped cinematic closes the card (BioSeqAct_ShowIntroText.UpdateOp): stop reading it too.
void OnSkipped()
{
    if (gIntroSpokenAt && GetTickCount64() - gIntroSpokenAt < kIntroCardMs) {
        LOG_INFO("CinematicText: skipped, intro text silenced");
        Speech::Silence();
    }
    gIntroSpokenAt = 0;
}

void ObserveEvent(UObject* object, UFunction* function)
{
    static UFunction* sIntroActivated = nullptr;
    if (!sIntroActivated)
        sIntroActivated = UObject::FindObject<UFunction>(
            const_cast<char*>("Function SFXGame.BioSeqAct_ShowIntroText.Activated"));
    if (!function || function != sIntroActivated || !object)
        return;
    auto* action = static_cast<UBioSeqAct_ShowIntroText*>(object);
    std::string text = GameUI::StringRef(action->srText);
    LOG_INFO("CinematicText: intro text $%d (%zu bytes)", action->srText, text.size());
    if (!text.empty()) {
        Speech::Speak(text);
        gIntroSpokenAt = GetTickCount64();
    }
}

} // namespace CinematicText
