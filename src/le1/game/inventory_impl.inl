// Inventory reads that need live field offsets (FIELD_GET). Included by plugin.cpp ONLY, after
// fields_impl.inl. docs/surfaces/inventory.md.

namespace GameUI {

std::vector<int> InventoryEquippedUpgradeTypes()
{
    std::vector<int> types;
    PanelInfo p = FindPanelByHandler("BioSFHandler_PCInventory");
    if (!p.handler)
        return types;
    UObject* inv = FIELD_GET(p.handler, UBioSFHandler_Inventory, m_oInvInterface);
    if (!inv || !inv->Class || !inv->IsA(GAME_CLASS(UBioInventoryView)))
        return types;
    // BioInventoryGuiInterface.GetEquippedItem's own source: the item in the shown slot.
    UBioInventoryView_execGetSelectedItem_Parms selected{};
    if (!Call(inv, "Function SFXGame.BioInventoryView.GetSelectedItem", &selected) || !selected.ReturnValue)
        return types;
    UObject* item = selected.ReturnValue;
    if (!item->Class || !item->IsA(GAME_CLASS(UBioItemXModdable)))
        return types;
    // RetrieveXModAtVirtualSlot's walk: each spec contributes m_xMods.Count slots of its m_type.
    // FBioItemXModdableSlotSpec matches the game (20 bytes: m_xMods at 0, m_type at 0x10).
    const auto* specs = FIELD_PTR(item, UBioItemXModdable, m_slotSpecs);
    if (!specs)
        return types;
    for (int i = 0; i < specs->Count && i < 16; i++) {
        const FBioItemXModdableSlotSpec& spec = specs->Data[i];
        for (int j = 0; j < spec.m_xMods.Count && types.size() < 8; j++)
            types.push_back(spec.m_type);
    }
    return types;
}

} // namespace GameUI
