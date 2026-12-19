// Map Cubase as non-executable data at its preferred base. No imports, no
// relocated pointers, no plug-ins, no initialization of the hook engine.
#include <windows.h>
#include <cstdio>
#include "cubase.h"
#include "cubase15.h"
#include "hooks.h"
#include "symbols.h"

using namespace cucu;

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "Usage: cubays_cubase15_selftest.exe <path to Cubase15.exe>\n");
        return 2;
    }
    HANDLE file = CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE || !cubase15::matchesFile(argv[1])) {
        std::fprintf(stderr, "Missing or unsupported image. Expected Cubase %s x64.\n", cubase15::version);
        return 2;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY | SEC_IMAGE_NO_EXECUTE, 0, 0, nullptr);
    constexpr uintptr_t base = 0x140000000;
    void* image = mapping ? MapViewOfFileEx(mapping, FILE_MAP_READ, 0, 0, 0, (void*)base) : nullptr;
    if (!image) {
        std::fprintf(stderr, "Unable to map image at its preferred base (%lu)\n", GetLastError());
        return 2;
    }
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAILED: %s\n", name);
        }
    };
    check(!cubase15::matchesFile(argv[0]), "reject unrelated executable");
    hooks::describeHost(base, argv[1]);
    const auto& host = hooks::host();
    if (!host.cubase15) return 2;
    check(sym::load() && sym::trusted(), "symbol resolution");
    check(!hooks::vtableSlots(hooks::vtableOf(".?AVUView@Steinberg@@") + sizeof(uintptr_t)),
          "reject unknown table boundaries");
    const auto map = cubase15::profile();
    for (auto& table : cubase15::allTables()) {
        const auto vt = hooks::vtableOf(table.name, table.subobject);
        check(vt == base + table.rva && vt >= host.rdataBegin &&
              vt + table.slots * sizeof(uintptr_t) <= host.rdataEnd &&
              hooks::vtableSlots(vt) == table.slots && hooks::rttiNameOf(&vt) == table.name,
              table.name);
    }
    for (const auto& [key, def] : map.symbols) {
        const auto addr = sym::get(key.c_str());
        const bool expectedSection = key.ends_with("::vftable")
            ? addr >= host.rdataBegin && addr < host.rdataEnd
            : def.kind == sym::logic::Kind::Global ? addr >= host.rdataEnd : hooks::isCodeAddr(addr);
        check(addr == base + def.rva && addr < base + host.size && expectedSection, key.c_str());
    }
    auto slot = [&](const char* name, const char* offset, const char* method, uint32_t sub = 0) {
        auto vt = hooks::vtableOf(name, sub);
        int index = sym::off(offset, -1);
        check(vt && index >= 0 && size_t(index) < hooks::vtableSlots(vt) &&
              ((const uintptr_t*)vt)[index] == sym::get(method), method);
    };
    slot(".?AVUView@Steinberg@@", "UView.vslot.insertView", "UView::insertView");
    slot(".?AVUView@Steinberg@@", "UView.vslot.removeView", "UView::removeView");
    auto methodAt = [](uintptr_t table, const char* key) -> uintptr_t {
        int index = sym::off(key, -1);
        if (!table || index < 0 || size_t(index) >= hooks::vtableSlots(table)) return 0;
        return reinterpret_cast<const uintptr_t*>(table)[index];
    };
    const auto container = hooks::vtableOf(".?AVUContainer@Steinberg@@");
    const auto move = sym::get("InnerResizeHandler::mouseMove");
    check(methodAt(container, "UContainer.vslot.relayout") == base + 0x4690740 &&
          hooks::rel32(base + 0x298fbb1, 1, 5) == sym::get("LowerZoneHeightPersistency::save") &&
          move && *(const uintptr_t*)(base + 0x662c418) == move &&
          hooks::rel32(move + 0x3a, 1, 5) == base + 0x4695b50, "lower zone persistence and resizing");
    const auto constraints = sym::get("UView::setSizeConstraints");
    check(constraints && hooks::rel32(constraints + 0xd, 1, 5) == base + 0x4ab0e00 &&
          *(const int32_t*)(base + 0x4ab0e09) == sym::off("UINode.sizeConstraints", -1),
          "lower zone size constraint storage");
    const auto color = hooks::vtableOf(".?AVMTrackEventColorController@Steinberg@@", 0x10);
    check(color == hooks::rel32(base + 0x31ea6c4, 3, 7) &&
          cb::className((void*)&color) == "MTrackEventColorController" &&
          methodAt(color, "IController.vslot.lookupValue") == base + 0x31eaef0,
          "track color controller interface");
    check(hooks::rel32(base + 0x4558b30, 3, 7) == sym::get("gTranslator") &&
          hooks::rel32(base + 0x4558b46, 1, 5) == sym::get("Translator::translate"),
          "localized string translator");
    const auto mouse = hooks::vtableOf(".?AVUDesktop@Steinberg@@", sym::off("UDesktop.mouseIface"));
    check(methodAt(mouse, "UDesktop.vslot.mousePosition") == base + 0x473d790 &&
          hooks::rel32(base + 0x2065b51, 3, 7) == sym::get("gDesktop") &&
          hooks::rel32(base + 0x2065ba6, 1, 5) == sym::get("PluginSelector::open"), "selector position and open");
    const auto close = sym::get("PluginSelector::close");
    check(close && hooks::rel32(close + 0x1d, 3, 7) == sym::get("PopupTreeControlWindowFilter::vftable") &&
          hooks::rel32(base + 0x47b7588, 1, 5) == sym::get("UDesktop::findWindow"), "selector close filter");
    slot(".?AVUpdateHandler@Steinberg@@", "UpdateManager.vslot.cancelUpdates", "IUpdateManager::cancelUpdates", 0x18);
    slot(".?AVUpdateHandler@Steinberg@@", "UpdateManager.vslot.triggerDeferredUpdates", "IUpdateManager::triggerDeferredUpdates", 0x18);
    const auto plug = (const uintptr_t*)hooks::vtableOf(".?AVUPlugView@Steinberg@@");
    for (auto name : { ".?AVVstCtrlEffect@Steinberg@@", ".?AVVstCtrlInternalEffect@Steinberg@@" }) {
        auto effect = (const uintptr_t*)hooks::vtableOf(name);
        check(effect && effect[158] == sym::get("VstCtrlEffect::openEditorWindow"), name);
    }
    const auto ext = (const uintptr_t*)hooks::vtableOf(".?AVVstCtrlExternalEffect@Steinberg@@");
    const auto delegate = base + 0x34ace6f;
    check(ext && ext[158] == sym::get("VstCtrlExternalEffect::openEditorWindow") &&
          *(const uint8_t*)delegate == 0xe8 &&
          hooks::rel32(delegate, 1, 5) == sym::get("VstCtrlEffect::openEditorWindow"), "external editor delegation");
    const auto handler = (const uintptr_t*)hooks::vtableOf(".?AVVstCtrlInternalEffect@Steinberg@@",
                                                          sym::off("Effect.componentHandler"));
    check(handler && handler[6] == sym::get("VstCtrlInternalEffect::restartComponent"), "component restart");
    check(plug && plug[4] == sym::get("UPlugView::dtor") && plug[101] == sym::get("UPlugView::removed") &&
          plug[102] == sym::get("UPlugView::attached"), "plug-in view lifecycle");
    if (!cb::ready()) check(false, cb::missing().c_str());
    check(cb::trackWalkAvailable(), "track selection loop");
    check(cb::projectFileAvailable(), "project paths");
    std::printf("Cubase %s: %zu symbols, %zu offsets, %zu tables, %d failures\n",
                host.version.c_str(), map.symbols.size(), map.offsets.size(), cubase15::allTables().size(), failures);
    UnmapViewOfFile(image);
    CloseHandle(mapping);
    CloseHandle(file);
    return failures ? 1 : 0;
}
