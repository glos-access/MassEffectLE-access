// Included inside World by world_impl.inl. Listening Post Theta (UNC24_02_DSG)
// uses the generic Control Panel prompt even for the station exit. Its hidden
// use point runs a loading movie and teleports Shepard to start_unc24_01.
bool StationExitScript(AActor* panel)
{
    for (int i = 0; i < panel->GeneratedEvents.Count; ++i) {
        USequenceEvent* ev = panel->GeneratedEvents.Data[i];
        if (!ev || !ev->bEnabled || !ev->IsA(GAME_CLASS(UBioSeqEvt_ArtPlaceableUsed)) ||
            (ev->MaxTriggerCount > 0 && ev->TriggerCount >= ev->MaxTriggerCount))
            continue;
        // Follow only the linear use sequence. A branch to a different action
        // (e.g. a regular door controller) isn't enough to identify an exit.
        USequenceOp* op = ev;
        bool loading = false;
        for (int step = 0; step < 4; ++step) {
            if (op->OutputLinks.Count != 1 || op->OutputLinks.Data[0].Links.Count != 1)
                break;
            op = op->OutputLinks.Data[0].Links.Data[0].LinkedOp;
            if (!op || !op->Class)
                break;
            const std::string_view type(op->Class->Name.GetName());
            if (loading && type == "SeqAct_Teleport")
                return true;
            loading = type == "BioSeqAct_PlayLoadingMovie";
        }
    }
    return false;
}

void LabelStationExit(UObject* areaMap, const std::vector<AActor*>& proxies, std::vector<Entity>& entities)
{
    if (!areaMap || _stricmp(areaMap->Name.GetName(), "MapSCI10") != 0)
        return;
    for (AActor* panel : proxies) {
        if (_stricmp(panel->Tag.GetName(), "Console_AlwaysGreen") != 0 || !StationExitScript(panel))
            continue;
        // The panel may temporarily fail IsInteractive. Keep the existing
        // physical door discoverable without inventing a usable action.
        const Vec at = ToVec(panel->Location);
        for (Entity& e : entities) {
            if (e.kind == Kind::Door) {
                const float dx = e.pos.x - at.x, dy = e.pos.y - at.y, dz = e.pos.z - at.z;
                if (dx * dx + dy * dy + dz * dz <= 50.f * 50.f) {
                    e.tip = GameUI::StringRef(170982); // Exit Building. Preserve door numbering.
                    static std::unordered_set<int> logged;
                    if (logged.insert(e.index).second)
                        LOG_INFO("World: station exit door at (%.0f, %.0f) '%s' via %s", e.pos.x, e.pos.y,
                                 e.tip.c_str(), panel->GetFullName(false));
                }
            } else if (e.actor == panel && e.kind == Kind::Interactive && e.name == GameUI::StringRef(170841)) {
                const std::string name = GameUI::StringRef(170981); // Exit Console
                if (!name.empty())
                    e.name = name;
            }
        }
    }
}
