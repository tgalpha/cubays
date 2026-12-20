// Integration fixture. Load the actual DLL and drive its UI queue without Cubase.
#include <windows.h>
#include <cubays/service_daw.h>
#include "live_midi.h"
#include <cstdio>
#include <cstring>
#include <iterator>
#include <algorithm>

namespace {
CuTrack track = reinterpret_cast<CuTrack>(1);
CuInsert fx = reinterpret_cast<CuInsert>(2);
int watches, gesture;
double gain = .25;
bool audioMode, bypass, edits, dropNext, reload;
CuEventFn eventFn;
void* eventData;

void require(bool ok) { if (!ok) ExitProcess(42); }

// A one-track project in the 15.0.20.226 layout. Exercise the real list
// walkers, validation and readback. Only native command submission is mocked.
struct Block {
    char data[0x120]{};
    template<class T> void set(int offset, T value) { std::memcpy(data + offset, &value, sizeof value); }
    void table(int offset, int rva) { set(offset, reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + rva); }
};
Block project, root, collection, link, node, entries, entry, event, midiTrack, list, clip, part, cc, notes[4096];
Block* active = &project;
int noteCount;
void prepareMidi()
{
    project.table(0, 0x61dd530); project.set(0xf8, &root);
    root.table(0, 0x61cf770); root.set(0x90, &collection);
    collection.table(0, 0x62c6090); collection.table(0x18, 0x5ed5788);
    collection.set(0x28, 1); collection.set(0x30, &link); link.set(8, &node);
    node.table(0, 0x62c5e88); node.table(0x10, 0x658c5a8);
    node.set(0x2c, 1); node.set(0x30, &entries); entries.set(0, &entry);
    entry.set(0x50, &event); event.table(0, 0x5fb6920); event.set(0x30, 1);
    event.set(0x50, &midiTrack); midiTrack.table(0, 0x607ad80);
    event.set(0x58, &list); list.table(0, 0x61ce490); list.table(0x98, 0x5f3fdd8);
    list.set(0xa8, 1); list.set(0xb0, &clip); clip.table(0, 0x5f368d0);
    clip.set(0x48, 3840.0); clip.set(0x50, 1920.0); clip.set(0x58, &part);
    part.table(0, 0x5f36dd8); part.set(0x30, &root); part.set(0x68, 1);
    part.table(0x98, 0x5f3fdd8); part.set(0xa8, 1); part.set(0xb0, &cc);
    cc.table(0, 0x5f345a8); cc.set(0x68, 0.5);
}
bool submit(const live::Event* removed, int count, const live::Event* batch, int added)
{
    require(edits && noteCount + added <= int(std::size(notes)));
    std::vector<Block*> remaining;
    auto get = [](Block& block, int offset) {
        Block* p;
        std::memcpy(&p, block.data + offset, sizeof p);
        return p;
    };
    for (auto* old = get(part, 0xb0); old; old = get(*old, 0x10)) {
        bool keep = true;
        for (int i = 0; i < count; ++i) if (removed[i].handle == uintptr_t(old)) keep = false;
        if (keep) remaining.push_back(old);
    }
    for (int i = 0; i < added; ++i) {
        const auto& e = batch[i];
        auto& obj = notes[noteCount++];
        bool bend = e.kind == live::Kind::Bend;
        obj.table(0, bend ? 0x5f345a8 : e.kind == live::Kind::Note ? 0x5f32868 : 0x5f33fe8);
        obj.set(0x58, e.tick); obj.set(0xb8, e.duration); obj.set(0x70, e.release);
        obj.set(0x62, short(e.key)); obj.set(0x60, static_cast<unsigned char>(e.channel - 1));
        obj.set(0x68, bend ? .5 + e.value / (e.value <= 0 ? 16384.0 : 16382.0) :
                e.value <= 64 ? e.value / 128.0 : .5 + (e.value - 64) / 126.0);
        remaining.push_back(&obj);
    }
    part.set(0xa8, int(remaining.size()));
    part.set(0xb0, remaining.empty() ? nullptr : remaining.front());
    for (size_t i = 0; i < remaining.size(); ++i)
        remaining[i]->set(0x10, i + 1 < remaining.size() ? remaining[i+1] : nullptr);
    return true;
}
bool command(const char* id, bool execute)
{
    require(audioMode && (!execute || edits));
    return !std::strcmp(id, "pitch_quantize") || !std::strcmp(id, "warp_copy");
}
int run(const char* action)
{
    if (!std::strcmp(action, "midi_snapshot")) {
        return CopyFileW(L"sample.mid", L"export.mid", TRUE) != 0;
    }
    if (!std::strcmp(action, "return_to_zero")) eventFn(eventData, CU_EVENT_PROJECT_CHANGED);
    return !std::strcmp(action, "play") || !std::strcmp(action, "quantize") || !std::strcmp(action, "return_to_zero");
}
const CuDawApi api{1, sizeof(CuDawApi), 0, 0, run};
}
int main(int argc, char** argv)
{
    edits = argc == 2 && !std::strcmp(argv[1], "--edits");
    CuHost h{};
    h.apiVersion = CUBAYS_API_VERSION;
    h.structSize = sizeof h;
    h.hostVersion = "test";
    prepareMidi();
    h.resolve = [](const char* key) -> void* {
        if (!std::strcmp(key, "gProject")) return &active;
        if (!std::strcmp(key, "test.audio")) return reinterpret_cast<void*>(&command);
        if (!std::strcmp(key, "test.edit")) return reinterpret_cast<void*>(&submit);
        return nullptr;
    };
    h.projectDir = [](char* buf, int n) {
        wchar_t cwd[4096]{};
        DWORD length = GetCurrentDirectoryW(DWORD(std::size(cwd)), cwd);
        if (!length || length >= std::size(cwd)) return 0;
        return WideCharToMultiByte(CP_UTF8, 0, cwd, -1, buf, n, nullptr, nullptr) - 1;
    };
    h.postToUi = [](const CuHost*, void(*fn)(void*), void* ctx) {
        // Simulate the loader purging a queued callback. Unload only once
        // DispatchMessage returns and there are no DLL frames on the stack.
        if (dropNext) { dropNext = false; reload = true; return; }
        fn(ctx);
        require(!gesture && !watches);
    };
    h.service = [](const CuHost*, const char*, uint32_t) -> const void* { return &api; };
    h.settingGetBool = [](const CuHost*, const char*, int) { return edits ? 1 : 0; };
    h.subscribe = [](const CuHost*, CuEventFn fn, void* ctx) { eventFn = fn; eventData = ctx; return 1; };
    h.unsubscribe = [](int n) { require(n == 1 && eventFn); eventFn = nullptr; };
    h.trackList = [](CuTrack* out, int cap) { if (cap) out[0] = track; return 1; };
    h.activeTrack = [] { return track; };
    h.trackInfo = [](CuTrack t, CuTrackInfo* info) {
        require(t == track && info->structSize == sizeof *info);
        info->type = audioMode ? CU_TRACK_AUDIO : CU_TRACK_INSTRUMENT;
        info->flags = CU_TRACK_SELECTED | CU_TRACK_ENABLED | CU_TRACK_HAS_INSERTS;
        return 1;
    };
    h.trackName = [](CuTrack, char* buf, int n) { return snprintf(buf, n, "钢琴 \"1\""); };
    h.trackWatch = [](CuTrack, int on) { watches += on ? 1 : -1; return watches; };
    h.insertCount = [](CuTrack) { require(watches == 1); return 2; };
    h.insertAt = [](CuTrack, int i) { return i == 0 ? fx : nullptr; };
    h.insertSlotIndex = [](CuInsert) { return 0; };
    h.insertName = [](CuInsert, char* buf, int n) { return snprintf(buf, n, "Gain"); };
    h.insertBypassed = [](CuInsert) { return int(bypass); };
    h.setInsertBypassed = [](CuInsert, int v) { bypass = v != 0; };
    h.insertActive = [](CuInsert) { return 1; };
    h.insertEditController = [](CuInsert i) -> void* { return i; };
    h.paramCount = [](CuInsert) { return 2; };
    h.paramInfo = [](CuInsert, int i, CuParamInfo* out) {
        out->id = 100 + i;
        out->flags = i ? 2 : 0;
        strcpy_s(out->title, i ? "Meter" : "Gain");
        return 0;
    };
    h.paramGet = [](CuInsert, uint32_t) { return gain; };
    h.paramToString = [](CuInsert, uint32_t, double v, char* buf, int n) { return snprintf(buf, n, "%.2f", v); };
    h.paramBeginEdit = [](CuInsert, uint32_t id) { require(!gesture && id == 100); gesture = 1; };
    h.paramPerformEdit = [](CuInsert, uint32_t, double v) { require(gesture == 1); gain = v; gesture = 2; };
    h.paramEndEdit = [](CuInsert, uint32_t) { require(gesture == 2); gesture = 0; };
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    auto until = GetTickCount64() + 90000;
    do {
        HMODULE m = LoadLibraryW(L"cubays_mcp.dll");
        if (!m) return 2;
        auto start = reinterpret_cast<int(*)(const CuHost*)>(GetProcAddress(m, "CubaysModMain"));
        auto stop = reinterpret_cast<void(*)()>(GetProcAddress(m, "CubaysModExit"));
        if (!start || !stop) return 3;
        if (int rc = start(&h)) { std::fprintf(stderr, "Mod start failed %d\n", rc); return 4; }
        reload = false;
        std::puts("ready");
        std::fflush(stdout);
        while (!reload && GetTickCount64() < until) {
            MSG msg;
            while (!reload && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            DWORD bytes = 0;
            if (!PeekNamedPipe(input, nullptr, 0, nullptr, &bytes, nullptr)) break;
            if (bytes) {
                char cmd;
                if (!ReadFile(input, &cmd, 1, &bytes, nullptr) || !bytes || cmd == 'e') break;
                if (cmd == 'r') reload = true;
                else if (cmd == 'a') {
                    audioMode = !audioMode;
                    event.table(0, audioMode ? 0x5f99368 : 0x5fb6920);
                    midiTrack.table(0, audioMode ? 0x5f99ba0 : 0x607ad80);
                    clip.table(0, audioMode ? 0x5f8d818 : 0x5f368d0);
                    clip.set(0x30, int(audioMode));
                    clip.set(0x60, 2.0); clip.set(0x68, 5.0);
                    std::puts("changed");
                    std::fflush(stdout);
                }
                else if (cmd == 's' || cmd == 'm' || cmd == 'u' || cmd == 'n') {
                    part.set(0x68, cmd == 's' ? 2 : 1); // shared part
                    clip.set(0x48, cmd == 'm' ? 4800.0 : 3840.0); // moved since listing
                    event.set(0x30, cmd == 'u' ? 0 : 1); // SDK selection out of date
                    std::puts("changed");
                    std::fflush(stdout);
                }
                else {
                    require(cmd == 'q');
                    dropNext = true;
                    std::puts("armed");
                    std::fflush(stdout);
                }
            }
            Sleep(3);
        }
        stop();
        require(!eventFn && !watches && !gesture);
        require(FreeLibrary(m) && !GetModuleHandleW(L"cubays_mcp.dll"));
        if (reload) Sleep(100); // Leave a real gap in which CreateFile fails.
    } while (reload);
    return 0;
}
