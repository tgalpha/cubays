#include "cubase15.h"
#include "update_logic.h"

namespace cucu::cubase15 {

bool matchesFile(const std::wstring& path)
{
    std::string digest;
    return update::sha256File(path, digest) &&
           digest == "1e6e740f20f547f548f1f5571970efda9447de8c240f61db3538c799fc454cac";
}

namespace {
// Cubase 15.0.20.226 x64 only. The names are the keys used by Cubays. Most
// primary tables have a class-name getter at slot 6. Secondary table starts
// and lengths come from the vptr stores in the corresponding constructors.
constexpr Table tables[] = {
    { ".?AVFObject@Steinberg@@", 0, 0x5ec9698, 14 },
    { ".?AVUpdateHandler@Steinberg@@", 0, 0x6415f78, 14 },
    { ".?AVUpdateHandler@Steinberg@@", 0x10, 0x6415fe8, 7 },
    { ".?AVUpdateHandler@Steinberg@@", 0x18, 0x6416020, 5 },
    { ".?AVCmObject@Steinberg@@", 0, 0x5ec9708, 25 },
    { ".?AVFNode@Steinberg@@", 0, 0x5ec0690, 39 },
    { ".?AVFString@Steinberg@@", 0, 0x5ebfbf8, 8 },
    { ".?AVFController@Steinberg@@", 0, 0x5ecd4b8, 25 },
    { ".?AVUValueContainer@Steinberg@@", 0, 0x65b5900, 25 },
    { ".?AVUValueContainer@Steinberg@@", 0x10, 0x65b59c8, 11 },
    { ".?AVUValueContainer@Steinberg@@", 0x18, 0x65b5a20, 4 },
    { ".?AVValue@Binding@Steinberg@@", 0, 0x658d0b0, 70 },
    { ".?AVValue@Binding@Steinberg@@", 0x10, 0x658d2e0, 36 },
    { ".?AVUIWizard@Steinberg@@", 0, 0x62f7748, 27 },
    { ".?AVUIDescription@Steinberg@@", 0, 0x65ba060, 25 },
    { ".?AVUView@Steinberg@@", 0, 0x5ed5e80, 116 },
    { ".?AVUContainer@Steinberg@@", 0, 0x65e7140, 116 },
    { ".?AVUPlugView@Steinberg@@", 0, 0x65e7ba0, 116 },
    { ".?AVUPopupWindow@Steinberg@@", 0, 0x65cc7e0, 163 },
    { ".?AVUDesktop@Steinberg@@", 0x90, 0x65c0bb0, 14 },
    { ".?AVUMenu@Steinberg@@", 0, 0x65b4c98, 40 },
    { ".?AVUMenu@Steinberg@@", 0xc8, 0x65b4e40, 13 },
    { ".?AVWin32PlugView@Platform@UI@Steinberg@@", 0, 0x66477d0, 2 },
    { ".?AVPlugZoneComponentIPlugView@ZoneComponents@Steinberg@@", 0, 0x65a0188, 116 },
    { ".?AUPathEntry@ZoneComponents@Steinberg@@", 0, 0x659fed8, 1 },
    { ".?AVPlugZoneComponentCreator@ZoneComponents@Steinberg@@", 0x18, 0x65a0068, 3 },
    { ".?AVPlugZoneComponentCreator@ZoneComponents@Steinberg@@", 0x28, 0x65a0080, 13 },
    { ".?AUPlugZoneObserverInfo@PlugZoneComponentCreator@ZoneComponents@Steinberg@@", 0, 0x659ff98, 25 },

    { ".?AVMProject@Steinberg@@", 0, 0x61dd530, 25 },
    { ".?AVMRoot@Steinberg@@", 0, 0x61cf770, 123 },
    { ".?AVMRoot@Steinberg@@", 0x98, 0x61cfc50, 27 },
    { ".?AVFNPath@Steinberg@@", 0, 0x6598238, 53 },
    { ".?AVFNPath@Steinberg@@", 0x10, 0x65983e0, 18 },
    { ".?AVPTrackListCollection@Steinberg@@", 0, 0x62c6090, 25 },
    { ".?AVPTrackList@Steinberg@@", 0, 0x62c5e88, 25 },
    { ".?AVPTrackListEntry@Steinberg@@", 0, 0x62c5f50, 25 },
    { ".?AVMTrackEvent@Steinberg@@", 0, 0x5f379e8, 152 },
    { ".?AVMDeviceTrackEvent@Steinberg@@", 0, 0x61da5e8, 152 },
    { ".?AVMTrackEventColorController@Steinberg@@", 0, 0x61d5718, 30 },
    // MTrackEvent stores the IController subobject, not the complete object.
    // lookupValue("colorspec") returns the primary UColorValue pointer.
    { ".?AVMTrackEventColorController@Steinberg@@", 0x10, 0x61d5808, 11 },
    { ".?AVUColorValue@Steinberg@@", 0, 0x5f5a230, 74 },
    { ".?AVUColorValue@Steinberg@@", 0x10, 0x5f5a480, 36 },
    // Only need the common MTrackEvent prefix through isSelected (40).
    { ".?AVMFolderTrack@Steinberg@@", 0, 0x61dc478, 41 },
    { ".?AVMAudioTrackEvent@Steinberg@@", 0, 0x5f99368, 41 },
    { ".?AVMMidiTrackEvent@Steinberg@@", 0, 0x5f38458, 41 },
    { ".?AVMInstrumentTrackEvent@Steinberg@@", 0, 0x5fb6920, 41 },
    { ".?AVMSamplerTrackEvent@Steinberg@@", 0, 0x613c2c0, 41 },
    { ".?AVMMarkerTrackEvent@Steinberg@@", 0, 0x6099360, 41 },
    { ".?AVMSignatureTrackEvent@Steinberg@@", 0, 0x61d1768, 41 },
    { ".?AVMLaneTrackEvent@Steinberg@@", 0, 0x61cd6a8, 41 },
    { ".?AVMAutomationTrackEvent@Steinberg@@", 0, 0x5ffc5d0, 41 },
    { ".?AVMChordTrackEvent@Steinberg@@", 0, 0x604fa18, 41 },
    { ".?AVMTempoTrackEvent@Steinberg@@", 0, 0x61d3670, 41 },
    { ".?AVMDrumTrackEvent@Steinberg@@", 0, 0x5fb7178, 41 },
    { ".?AVMPlayRangeTrackEvent@Steinberg@@", 0, 0x60d1c68, 41 },
    { ".?AVMVideoTrackEvent@Video@Steinberg@@", 0, 0x614f540, 41 },
    { ".?AVMTransposeTrackEvent@Steinberg@@", 0, 0x614c430, 41 },
    { ".?AVMLoudnessTrackEvent@Steinberg@@", 0, 0x61dcc70, 41 },
    { ".?AVCmArray@Steinberg@@", 0, 0x658c5a8, 41 },
    { ".?AVCmLinkedList@Steinberg@@", 0, 0x5ed5788, 41 },
    { ".?AVCmLinkedListIterator@Steinberg@@", 0, 0x5f05ed8, 10 },
    { ".?AVCmOrderedArray@Steinberg@@", 0, 0x658c760, 41 },
    { ".?AVGCommandManager@Steinberg@@", 0, 0x65ca9d8, 25 },
    { ".?AVGCommandManager@Steinberg@@", 0x20, 0x65cab48, 11 },
    { ".?AVGCommand@Steinberg@@", 0, 0x65d0cb0, 28 },

    { ".?AVAPluginSlot@Steinberg@@", 0, 0x5f6ef00, 141 },
    { ".?AVPDeviceNode@Steinberg@@", 0, 0x5ec08a8, 115 },
    { ".?AVPDeviceNode@Steinberg@@", 0x48, 0x5ec0c98, 14 },
    { ".?AVVstCtrlEffect@Steinberg@@", 0, 0x6255c48, 169 },
    { ".?AVVstCtrlEffect@Steinberg@@", 0x40, 0x6256190, 11 },
    { ".?AVVstCtrlInternalEffect@Steinberg@@", 0, 0x616c150, 179 },
    { ".?AVVstCtrlInternalEffect@Steinberg@@", 0x480, 0x616c858, 7 },
    { ".?AVVstCtrlExternalEffect@Steinberg@@", 0, 0x6257ef0, 169 },
    { ".?AVPPlugQuickControls@Steinberg@@", 0, 0x6167588, 118 },
    { ".?AVPPlugQuickControls@Steinberg@@", 0x40, 0x6167938, 11 },
    { ".?AVPPlugQuickControls@Steinberg@@", 0x250, 0x6167a40, 6 },
    { ".?AVVstUnitProgramList@Steinberg@@", 0, 0x6174a80, 74 },
    { ".?AVVSTChannel@Steinberg@@", 0, 0x62740c8, 158 },
    { ".?AVVSTChannel@Steinberg@@", 0x40, 0x62745b8, 11 },
    // The model classifies the concrete device before calling isTypeOf.
    // Keep only the FObject prefix for derived channel identification.
    { ".?AVPMidiChannel@Steinberg@@", 0, 0x5f5bb48, 14 },
    { ".?AVPMixerChannel@Steinberg@@", 0, 0x5f5a708, 14 },
    { ".?AVPInstrumentChannel@Steinberg@@", 0, 0x5f65a10, 14 },
    { ".?AVVstDrumChannel@Steinberg@@", 0, 0x5fb5148, 14 },
    { ".?AVVSTExportChannel@Steinberg@@", 0, 0x5fc3438, 14 },
    { ".?AVVSTDownmixExportChannel@Steinberg@@", 0, 0x5fc3bf0, 14 },
    { ".?AVVSTSynthChannel@Steinberg@@", 0, 0x607bfd8, 14 },
    { ".?AVVstInstrumentChannel@Steinberg@@", 0, 0x607c780, 14 },
    { ".?AVVstInstrumentMidiChannel@Steinberg@@", 0, 0x607d028, 14 },
    { ".?AVVstSamplerChannel@Steinberg@@", 0, 0x613fed8, 14 },
    { ".?AVVstAudioPlugRendererChannel@Steinberg@@", 0, 0x616a3a8, 14 },
    { ".?AVVSTAudioChannel@Steinberg@@", 0, 0x626f288, 14 },
    { ".?AVVSTFxChannel@Steinberg@@", 0, 0x627ff40, 14 },
    { ".?AVVSTGroupChannel@Steinberg@@", 0, 0x6280d20, 14 },
    { ".?AVVSTInputChannel@Steinberg@@", 0, 0x6281cc0, 14 },
    { ".?AVVSTOutputChannel@Steinberg@@", 0, 0x6288280, 14 },
    { ".?AVVSTPreviewAudioChannel@Steinberg@@", 0, 0x628a498, 14 },
    { ".?AVVSTVCAChannel@Steinberg@@", 0, 0x628dd10, 14 },
    { ".?AVVSTVUChannel@Steinberg@@", 0, 0x628ee10, 14 },
    { ".?AVVstControlRoomChannel@Steinberg@@", 0, 0x6291bc0, 14 },
    { ".?AVVstExternalReturnChannel@Steinberg@@", 0, 0x62971c0, 14 },
    { ".?AVVstDispatchBaseChannel@Steinberg@@", 0, 0x6297a58, 14 },
    { ".?AVVstExternalXorChannel@Steinberg@@", 0, 0x6298210, 14 },
    { ".?AVVstStemSumChannel@Steinberg@@", 0, 0x62989c8, 14 },
    { ".?AVVstFoldbackChannel@Steinberg@@", 0, 0x6299228, 14 },
    { ".?AVVstHeadphoneChannel@Steinberg@@", 0, 0x6299aa0, 14 },
    { ".?AVVstListenChannel@Steinberg@@", 0, 0x629a3f0, 14 },
    { ".?AVVstSpeakerOutChannel@Steinberg@@", 0, 0x629ae58, 14 },
    { ".?AVVstStudioChannel@Steinberg@@", 0, 0x629b7b0, 14 },
    { ".?AVVstTalkbackChannel@Steinberg@@", 0, 0x629c550, 14 },
    { ".?AVVstProcessChannel@Steinberg@@", 0, 0x62b3ec0, 14 },
    { ".?AVVstProcessControlChannel@Steinberg@@", 0, 0x62b4040, 14 },
    { ".?AVPQuickControls@Steinberg@@", 0, 0x6167028, 118 },
    { ".?AVPQuickControls@Steinberg@@", 0x40, 0x61673d8, 11 },
    { ".?AVPQuickControls@Steinberg@@", 0x250, 0x61674e0, 6 },
    { ".?AVQCValueProxy@Steinberg@@", 0, 0x6216468, 74 },
    { ".?AVQCValueProxy@Steinberg@@", 0x10, 0x62166b8, 36 },
};
} // namespace

std::span<const Table> allTables() { return tables; }

const Table* table(std::string_view name, uint32_t subobject)
{
    for (const auto& t : tables)
        if (t.subobject == subobject && name == t.name) return &t;
    return nullptr;
}

const Table* tableAt(uintptr_t rva)
{
    for (const auto& t : tables)
        if (t.rva == rva) return &t;
    return nullptr;
}

sym::logic::Map profile()
{
    sym::logic::Map m;
    m.build = version;
    // Exact-file RVAs only. Absence means unavailable. A signature match in
    // another major version is insufficient evidence of the calling convention.
    m.symbols = {
        { "UIWizard::instance", { 0x46aaea0 } },
        { "UIWizard::addXml", { 0x46a7940 } },
        { "UIWizard::defineCondition", { 0x46a7fe0 } },
        { "UIWizard::setDescription", { 0x46a79e0 } },
        { "UIDescription::findTemplate", { 0x46e6a50 } },
        { "Translator::translate", { 0x4559740 } },
        { "gTranslator", { 0x77adc90, {}, 0, sym::logic::Kind::Global } },
        { "UIWizard::registerNamedView", { 0x46aa3e0 } },
        { "UIWizard::createViewFromNode", { 0x46ad7b0 } },
        { "UValueContainer::ctor", { 0x46c64c0 } },
        { "UValueContainer::addValue", { 0x46c82e0 } },
        { "UValueContainer::addParameter", { 0x46c6900 } },
        { "UValueContainer::getValueByTag", { 0x46c6ee0 } },
        { "Binding::StringValue::ctor", { 0x4555130 } },
        { "Binding::StringValue::setString", { 0x45553b0 } },
        { "Binding::IntValue::ctor", { 0x4554a80 } },
        { "Binding::IntDefValue::ctor", { 0x4554ef0 } },
        { "UScrollValue::ctor", { 0x4753660 } },
        { "FString::dtor", { 0x39c5940 } },
        { "FMessage::ctor", { 0x454ed10 } },
        { "FMessage::dtor", { 0x454edb0 } },
        { "FMessage::setInt", { 0x454f050 } },
        { "UView::ctor", { 0x468b870 } },
        { "UView::insertView", { 0x468e040 } },
        { "UView::removeView", { 0x468e110 } },
        { "UView::removeViewListener", { 0x4694fb0 } },
        { "UView::localToScreen", { 0x46919f0 } },
        { "UView::setFrame", { 0x4696d60 } },
        { "UView::setSizeConstraints", { 0x4695930 } },
        // Tab changes save the outgoing tab before restoring the incoming one.
        // The drag handler updates the container layout after applying the delta.
        { "LowerZoneHeightPersistency::save", { 0x298eb00 } },
        { "InnerResizeHandler::mouseMove", { 0x4a011c0 } },
        { "UPlugView::create", { 0x485b510 } },
        { "UPlugView::attached", { 0x485c270 } },
        { "UPlugView::removed", { 0x485c600 } },
        { "UPlugView::dtor", { 0x485eb30 } },
        { "ProviderRegistry::instance", { 0x462a6e0 } },
        { "ProviderRegistry::validatePath", { 0x48a3d60 } },
        { "gProject", { 0x775a140, {}, 0, sym::logic::Kind::Global } },
        // Both editor paths query the desktop with the effect's +0x40 controller.
        { "gDesktop", { 0x77b5680, {}, 0, sym::logic::Kind::Global } },
        { "UDesktop::findWindow", { 0x473a3c0 } },
        { "UDesktop::findWindowByController", { 0x473a810 } },
        { "PluginSelector::open", { 0x288da00 } },
        { "PluginSelector::close", { 0x47b7550 } },
        { "PopupTreeControlWindowFilter::vftable", { 0x65cd268 } },
        { "VstCtrlEffect::openEditorWindow", { 0x34a0bf0 } },
        { "VstCtrlEffect::closeEditorWindow", { 0x34a0f50 } },
        { "VstCtrlExternalEffect::openEditorWindow", { 0x34acde0 } },
        { "VstCtrlInternalEffect::restartComponent", { 0x2c115a0 } },
        { "PQuickControls::selectSlot", { 0x33775d0 } },
        { "Tracks::collectSelected", { 0x37e36e0 } },
        { "MSelection::listeners", { 0x31c8150 } },
        { "ListenerList::add", { 0x44f3e30 } },
        { "ListenerList::remove", { 0x44f3ed0 } },
        { "gCommandManager", { 0x77b66e0, {}, 0, sym::logic::Kind::Global } },
        { "gUpdateHandler", { 0x7789368, {}, 0, sym::logic::Kind::Global } },
        { "IUpdateManager::cancelUpdates", { 0x39d5a20 } },
        { "IUpdateManager::triggerDeferredUpdates", { 0x39d5be0 } },
    };
    m.offsets = {
        { "FObject.refCount", 8 },
        { "FObject.vslot.addRef", 1 }, { "FObject.vslot.release", 2 },
        { "FObject.vslot.isTypeOf", 7 },
        { "FObject.vslot.addDependent", 8 }, { "FObject.vslot.removeDependent", 9 },
        { "FObject.vslot.changed", 10 }, { "FObject.vslot.deferUpdate", 11 },
        // UpdateHandler's constructor stores this+0x10 in gUpdateHandler.
        // The manager is at this+0x18, the lock at +0x28 and the queue at +0x50.
        { "UpdateHandler.managerSubobj", 8 }, { "UpdateHandler.lockCs", 0x18 },
        { "UpdateManager.vslot.cancelUpdates", 3 }, { "UpdateManager.vslot.triggerDeferredUpdates", 4 },
        { "UpdateManager.queue", 0x38 }, { "UpdateQueue.deferredCount", 0x4020 },
        { "CmObject.vslot.notify", 22 },
        { "FNode.vslot.getName", 26 }, { "FNode.vslot.countChildren", 31 }, { "FNode.vslot.getChild", 32 },
        { "FString.buffer", 8 }, { "FString.flags", 0x10 }, { "FString.size", 0x18 },
        { "FMessage.size", 0x40 }, { "FMessage.attrSubobj", 0x18 },
        { "UIWizard.vslot.createView", 25 },
        { "UValueContainer.size", 0xc0 }, { "UValueContainer.primarySlots", 25 },
        { "UValueContainer.icontrollerSlots", 11 }, { "FController.vslot.onValueChanged", 17 },
        { "IController.vslot.lookupValue", 4 }, { "IController.vslot.checkCondition", 5 },
        { "IController.vslot.getObject", 6 },
        { "BindingValue.tag", 0x24 }, { "BindingValue.owner", 0x28 },
        { "BindingValue.vslot.getMin", 29 }, { "BindingValue.vslot.getMax", 31 },
        { "BindingValue.vslot.valueAtIndex", 64 },
        { "IValue.vslot.toString", 3 }, { "IValue.vslot.getInt", 5 }, { "IValue.vslot.setInt", 6 },
        { "IValue.vslot.edit", 15 },
        { "StringValue.size", 0x58 }, { "StringValue.text", 0x40 }, { "StringValue.string", 0x40 },
        { "IntValue.size", 0x50 }, { "IntDefValue.size", 0x58 }, { "UScrollValue.size", 0x70 },

        // UView contains two inline strings before its UI node on 15.
        { "UView.flags", 0x28 }, { "UView.flag.attached", 0x200000 },
        { "UView.parent", 0x20 }, { "UView.node", 0x60 },
        { "UView.vslot.insertView", 69 }, { "UView.vslot.removeView", 70 },
        { "UView.vslot.getWindow", 93 }, { "UContainer.vslot.relayout", 81 },
        { "LowerZoneHeightPersistency.lowerZone", 0x30 },
        { "InnerResizeHandler.container", 0x30 }, { "InnerResizeHandler.dragging", 0x58 },
        { "UINode.frame", 0x1d0 }, { "UINode.owner", 0x108 }, { "UINode.children", 0x168 },
        { "UINode.id", 0x10 }, { "UINode.sizeConstraints", 0xa0 },
        { "UPlugView.frameSubobj", 0x68 }, { "UPlugView.impl", 0x88 },
        { "UPlugView.Impl.plugView", 0x20 }, { "UPlugView.Impl.platformView", 0x78 },
        { "Win32PlugView.frameSubobj", 0x10 }, { "Win32PlugView.uplugFrame", 0x28 },
        { "Win32PlugView.plugView", 0x30 },
        { "UMenu.itemsSubobj", 0xc8 }, { "UMenu.vslot.removeAll", 6 }, { "UMenu.vslot.countItems", 8 },
        { "UWindow.vslot.show", 36 }, { "UWindow.vslot.addView", 68 },
        { "UDesktop.mouseIface", 0x90 }, { "UDesktop.vslot.mousePosition", 3 },
        { "ProviderRegistry.root", 0x20 }, { "PathEntry.name", 8 }, { "PathEntry.flags", 0xd8 },
        { "PathEntry.creator", 0xe0 }, { "PathEntry.children", 0x110 },
        { "PlugZoneComponentCreator.iCreator", 0x18 }, { "PlugZoneComponentCreator.viewListener", 0x28 },
        { "PlugZoneComponentCreator.observers", 0x38 },
        { "PlugZoneObserverInfo.view", 0x30 }, { "PlugZoneObserverInfo.out", 0x38 },
        { "PlugZoneComponentIPlugView.size", 0x78 }, { "PlugZoneComponentIPlugView.context", 0x68 },
        { "PlugZoneComponentIPlugView.plugView", 0x70 },

        { "MProject.activeRoot", 0xf8 }, { "MRoot.trackList", 0x90 }, { "MRoot.projectIface", 0x98 },
        { "IProject.vslot.getPath", 10 }, { "FNPath.ipathSubobj", 0x10 },
        { "FNPath.name", 0x18 }, { "FNPath.dir", 0xc8 },
        { "FNPath.vslot.getName", 26 }, { "FNPath.vslot.getPath", 44 },
        { "MTrackEvent.track", 0x50 }, { "MTrackEvent.listNode", 0x58 },
        { "MTrackEvent.colorController", 0xa8 }, { "MTrackEvent.vslot.isSelected", 40 },
        { "MDataNode.name", 0x18 }, { "PDeviceNode.deviceName", 0x60 },
        { "Track.vslot.getDeviceNode", 28 }, { "MTrack.deviceNode", 0xc8 },
        // VSTChannel's slot-folder constructor assigns Inserts before Modulators.
        { "VSTChannel.inserts", 0x1610 }, { "VSTChannel.modulators", 0x1608 },
        { "APluginSlot.index", 0x280 }, { "APluginSlot.vslot.getDevice", 117 },
        { "APluginSlot.vslot.setDeactivated", 126 }, { "APluginSlot.vslot.isDeactivated", 127 },
        { "APluginSlot.vslot.setBypass", 131 }, { "APluginSlot.vslot.isBypassed", 132 },
        { "APluginSlot.value.on", 0x348 }, { "APluginSlot.value.bypass", 0x398 },
        { "APluginSlot.value.effectType", 0x5a8 },
        { "PDeviceNode.vslot.getValueByTag", 59 }, { "PDeviceNode.vslot.getProgramList", 84 },
        { "PDeviceNode.vslot.getPresetChoiceValue", 89 },
        { "PDeviceNode.vslot.getUnitCount", 90 }, { "PDeviceNode.vslot.getUnitNode", 91 },
        { "PDeviceNode.deviceSubobj", 0x48 }, { "IDevice.vslot.getPath", 12 },
        { "ProgramList.vslot.getProgramCount", 45 }, { "ProgramList.vslot.getSubListCount", 66 },
        { "Effect.editControllerHost", 0x5b0 }, { "VstEditController.controller", 0x28 },
        { "Effect.componentHandler", 0x480 }, { "Effect.controllerSubobj", 0x40 },
        { "Effect.tag.edit", 0x1005 }, { "Effect.qcNode", 0x520 }, { "Effect.vslot.createQuickControls", 178 },
        { "VstParam.tagBase", 0x1069 },
        { "QcNode.learnSlot", 0x4e0 },
        { "Channel.icontroller", 0x40 }, { "QcNode.icontroller", 0x40 }, { "QcNode.iquick", 0x250 },
        { "QcNode.vslot.removeAll", 68 }, { "IQuickControls.vslot.count", 3 },
        { "IQuickControls.vslot.getDestination", 4 }, { "IQuickControls.vslot.setDestination", 5 },

        { "CommandManager.icm", 0x20 }, { "CommandManager.bindings", 0xf8 }, { "CommandManager.orphans", 0x120 },
        { "ICommandManager.vslot.register", 0 }, { "ICommandManager.vslot.addKey", 2 },
        { "ICommandManager.vslot.find", 3 }, { "ICommandManager.vslot.findBinding", 4 },
        { "ICommandManager.vslot.execute", 5 }, { "ICommandManager.vslot.addHandler", 8 },
        { "ICommandManager.vslot.removeHandler", 9 },
        { "CmContainer.vslot.count", 26 }, { "CmOrderedArray.vslot.at", 33 },
        { "CmLinkedList.vslot.remove", 30 }, { "CmLinkedList.vslot.newIterator", 39 },
        { "CmIterator.vslot.next", 2 }, { "GCommand.display", 0x40 },
        { "GKeyCommand.key", 0x10 }, { "GKeyCommand.category", 0x18 }, { "GKeyCommand.name", 0x30 },
    };
    return m;
}

} // namespace cucu::cubase15
