// Cubase 15.0.20.226 x64. Executed only on the Cubays UI queue.
// The loader pins this mapping to the verified Cubase executable. Never
// reuse these offsets for a different build or synthesize events in place.
#include <windows.h>
#include "live_midi.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <cstring>
#include <stdexcept>

namespace live {
namespace {
using Address = uintptr_t;
using Error = std::runtime_error;
const auto base = reinterpret_cast<Address>(GetModuleHandleW(nullptr));

template<class T> bool copyField(Address a, T& value)
{
    __try { std::memcpy(&value, reinterpret_cast<const void*>(a), sizeof value); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
template<class T = Address> T field(Address object, unsigned offset = 0)
{
    T value{};
    if (!object || !copyField(object + offset, value)) throw Error("MIDI object unavailable, refresh tracks");
    return value;
}
void check(bool ok)
{
    if (!ok) throw Error("Unsupported MIDI layout or project changed, refresh tracks and parts");
}
void expect(Address object, unsigned table) { check(field(object) == base + table); }
bool fixture(const CuHost* h) { return std::strcmp(h->hostVersion, "test") == 0; }

Address activeRoot(const CuHost* h)
{
    if (!h->resolve) throw Error("Live MIDI unavailable");
    auto global = reinterpret_cast<Address>(h->resolve("gProject"));
    if (!fixture(h)) {
        check(!std::strcmp(h->hostVersion, "15.0.20.226") && global == base + 0x775a140);
        // MMidiPartEvent::getPart, MMidiNote::setStart/setLength, MInsertCommand::doIt.
        check(field(base + 0x5f368d0, 70*8) == base + 0x1bbe9f0 &&
              field(base + 0x5f32868, 26*8) == base + 0x1bb0f80 &&
              field(base + 0x5f32868, 28*8) == base + 0x1bb0fa0 &&
              field(base + 0x61c80f8, 25*8) == base + 0x31685a0 &&
              field(base + 0x5f345a8, 116*8) == base + 0x1bb3d60 &&
              field(base + 0x5f33fe8, 26*8) == base + 0x1bacff0 &&
              field(base + 0x5ff9508, 25*8) == base + 0x3168360);
    }
    Address project = field(global);
    expect(project, 0x61dd530);
    Address root = field(project, 0xf8);
    expect(root, 0x61cf770);
    return root;
}

// Mirror cubase::listedTracks, checking the complete live order against the
// SDK snapshot. Require a unique live selection in addition to the SDK check
// for writes, so a pending reorder cannot silently redirect an edit.
Address trackAt(Address root, int index, int expected, int type, bool& selected)
{
    Address collection = field(root, 0x90);
    expect(collection, 0x62c6090);
    Address lists = collection + 0x18;
    expect(lists, 0x5ed5788);
    int count = field<int>(lists, 0x10);
    check(count > 0 && count <= 4096);
    Address link = field(lists, 0x18), target = 0;
    int tracks = 0, selections = 0;
    for (int i = 0; i < count; ++i, link = field(link)) {
        Address node = field(link, 8);
        expect(node, 0x62c5e88);
        Address arr = node + 0x10;
        expect(arr, 0x658c5a8);
        int n = field<int>(arr, 0x1c);
        check(n >= 0 && n <= expected - tracks);
        Address entries = field(arr, 0x20);
        for (int j = 0; j < n; ++j, ++tracks) {
            Address entry = field(entries, 8*j);
            Address ev = field(entry, 0x50);
            if (field<unsigned>(ev, 0x30) & 1) ++selections;
            if (tracks == index) target = ev;
        }
    }
    check(!link && tracks == expected && target);
    const bool midi = type == CU_TRACK_MIDI;
    expect(target, type == CU_TRACK_AUDIO ? 0x5f99368 : midi ? 0x5f38458 : 0x5fb6920);
    expect(field(target, 0x50), type == CU_TRACK_AUDIO ? 0x5f99ba0 : midi ? 0x5f38ce0 : 0x607ad80);
    selected = selections == 1 && (field<unsigned>(target, 0x30) & 1);
    return target;
}

// MListNode embeds an intrusive CmIDLinkedList. The next link belongs to
// the event itself, unlike the non-intrusive list of track collections.
int eventCount(Address node)
{
    expect(node + 0x98, 0x5f3fdd8);
    int n = field<int>(node, 0xa8);
    if (n < 0 || n > 100000) throw Error("MIDI event count unavailable or too large");
    return n;
}
template<class F> void walk(Address node, int n, F visit)
{
    Address ev = field(node, 0xb0);
    for (int i = 0; i < n; ++i, ev = field(ev, 0x10)) {
        check(ev != 0);
        visit(ev);
    }
    check(!ev);
}

void musical(Address node)
{
    if (field<int>(node, 0x38) != 0) throw Error("Only musical timebase MIDI parts are supported");
}

// Follow Cubase's Add MidiNote path (0x3975940). Construct detached events
// with the host allocator. A single MMacroCommand owns the insert commands
// and goes through MCommand::perform, including native notifications/undo.
template<class F> F fn(Address rva) { return reinterpret_cast<F>(base + rva); }
using Object = void*;
struct Owned {
    Object p;
    Owned(const Owned&) = delete;
    explicit Owned(Object obj) : p(obj) { if (!p) throw Error("Cubase could not allocate MIDI command"); }
    ~Owned() { if (p) reinterpret_cast<unsigned(*)(Object)>((*static_cast<void***>(p))[2])(p); }
};
Object allocate(size_t size)
{
    Object p = fn<Object(*)(size_t)>(0x4cc43c4)(size);
    if (!p) throw Error("Cubase allocation failed");
    return p;
}
// MMidiController and MMidiPitchBend share the musical position setter.
// Only detached, host-allocated objects are initialized here. A remove
// command owns the old event only after it has actually performed.
Object create(const Event& e)
{
    using Byte = unsigned char;
    Object obj;
    if (e.kind == Kind::Note) {
        obj = fn<Object(*)(Object, short, Byte)>(0x1bb0b30)(allocate(0x108), short(e.key), Byte(e.value));
        if (!obj) throw Error("Note allocation failed");
        fn<void(*)(Object, double)>(0x1bb0f80)(obj, e.tick);
        fn<void(*)(Object, double)>(0x1bb0fa0)(obj, e.duration);
        static_cast<Byte*>(obj)[0x70] = Byte(e.release); // MMidiSetOffVelocityCommand
    } else {
        if (e.kind == Kind::CC)
            obj = fn<Object(*)(Object, short, Byte)>(0x1bb3330)(allocate(0xa8), short(e.key), Byte(e.value));
        else {
            int raw = e.value + 8192;
            obj = fn<Object(*)(Object, Byte, Byte)>(0x1bb3b20)(allocate(0xa8), Byte(raw & 127), Byte(raw >> 7));
        }
        if (!obj) throw Error("Controller allocation failed");
        fn<void(*)(Object, double)>(0x1bacff0)(obj, e.tick);
    }
    fn<void(*)(Object, int)>(0x1bad090)(obj, e.channel - 1);
    return obj;
}

bool submit(const Part& part, const Events& removed, const Events& add)
{
    Owned macro(fn<Object(*)(Object)>(0x3165960)(allocate(0x58)));
    auto queue = [&](bool erase, Object old, Owned* fresh) {
        auto ctor = fn<Object(*)(Object, Object, Address, unsigned char)>(erase ? 0x3168460 : 0x3168220);
        Owned command(ctor(allocate(0x38), erase ? old : fresh->p, part.data, 1));
        if (fresh) fresh->p = nullptr;
        if (!fn<bool(*)(Object, Object)>(0x3165b40)(macro.p, command.p)) throw Error("Cannot queue MIDI edit");
        command.p = nullptr;
    };
    for (const auto& e : removed) queue(true, reinterpret_cast<Object>(e.handle), nullptr);
    for (const auto& e : add) {
        Owned fresh(create(e));
        queue(false, nullptr, &fresh);
    }
    return fn<bool(*)(Object, const wchar_t*, Address)>(0x31644b0)(
        macro.p, removed.empty() && std::all_of(add.begin(), add.end(), [](auto& e){ return e.kind == Kind::Note; })
            ? L"Cubays MIDI notes" : L"Cubays MIDI events", part.root);
}
} // namespace

std::vector<Part> parts(const CuHost* h, int index, int tracks, int type)
{
    if (type != CU_TRACK_MIDI && type != CU_TRACK_INSTRUMENT)
        throw Error("Expected a MIDI or instrument track");
    Address root = activeRoot(h);
    bool selected = false;
    Address track = trackAt(root, index, tracks, type, selected);
    Address node = field(track, 0x58);
    expect(node, 0x61ce490);
    musical(node);
    std::vector<Part> result;
    walk(node, eventCount(node), [&](Address ev) {
        if (field(ev) != base + 0x5f368d0) return;
        Address data = field(ev, 0x58);
        expect(data, 0x5f36dd8);
        check(field(data, 0x30) == root);
        musical(data);
        double offset = field<double>(ev, 0x40);
        double start = field<double>(ev, 0x48), length = field<double>(ev, 0x50);
        check(std::isfinite(start) && std::isfinite(length) && length > 0 && std::isfinite(offset));
        // Reject shared copies, trimmed origins and non-default event flags.
        bool simple = offset == 0 && field<int>(data, 0x68) == 1 &&
                      !(field<unsigned>(ev, 0x30) & ~1u) && !(field<unsigned>(track, 0x30) & ~1u);
        result.push_back({root, track, ev, data, start, length, offset, eventCount(data), selected, simple});
    });
    return result;
}

Events events(const CuHost* h, const Part& p)
{
    check(activeRoot(h) == p.root && field(p.event, 0x58) == p.data);
    Events result;
    walk(p.data, eventCount(p.data), [&](Address ev) {
        Address table = field(ev) - base;
        Kind kind = table == 0x5f32868 ? Kind::Note : table == 0x5f33fe8 ? Kind::CC :
                    table == 0x5f345a8 ? Kind::Bend : Kind::Other;
        Event e{kind, 0, 0, 0, 0, 0, 0, ev};
        if (kind != Kind::Other) {
            e.tick = field<double>(ev, 0x58);
            e.channel = field<unsigned char>(ev, 0x60) + 1;
            double v = field<double>(ev, 0x68);
            check(std::isfinite(e.tick) && e.channel <= 16 && v >= 0 && v <= 1);
            if (kind == Kind::Bend) {
                e.value = v <= .5 ? int(v * 16384) - 8192 : int((v - .5) * 16382 + .5);
            } else {
                e.key = field<short>(ev, 0x62);
                e.value = v <= .5 ? int(v * 128) : 64 + int((v - .5) * 126 + .5);
                if (kind == Kind::Note) {
                    e.duration = field<double>(ev, 0xb8);
                    e.release = field<unsigned char>(ev, 0x70);
                    check(std::isfinite(e.duration) && e.duration >= 0);
                }
                if (e.key < 0 || e.key > 127) e = {Kind::Other, 0, 0, 0, 0, 0, 0, ev};
            }
        }
        result.push_back(e);
    });
    return result;
}

Events edit(const CuHost* h, const Part& p, const Events& before, const std::vector<bool>& remove,
            const Events& add, bool preview)
{
    if (!p.writable || (!preview && !p.selected))
        throw Error("Select only the target track and use an unshared, untrimmed, unlocked MIDI part");
    check(remove.size() == before.size());
    Events removed, expected;
    for (size_t i = 0; i < before.size(); ++i) (remove[i] ? removed : expected).push_back(before[i]);
    if (removed.size() > 16384 || add.size() > 2048 || expected.size() + add.size() > 100000)
        throw Error("Batch too large. Use a smaller range");
    // Validate new events against their own lane only. Existing overlaps in
    // unrelated lanes must not prevent, for example, editing sustain.
    using Lane = std::tuple<Kind, int, int>;
    std::map<Lane, std::vector<const Event*>> lanes;
    auto lane = [](auto& e) { return Lane{e.kind, e.channel, e.key}; };
    for (const auto& e : add) {
        if (e.kind == Kind::Other || e.channel < 1 || e.channel > 16 ||
            !(e.tick >= 0 && e.tick < p.length) || (e.kind == Kind::Note &&
            !(e.duration >= 1 && e.tick + e.duration <= p.length)))
            throw Error("Event outside MIDI part or bad channel");
        lanes[lane(e)].push_back(&e);
    }
    for (const auto& e : expected) {
        auto it = lanes.find(lane(e));
        if (it != lanes.end()) it->second.push_back(&e);
    }
    for (auto& [key, items] : lanes) {
        std::sort(items.begin(), items.end(), [](auto a, auto b) { return a->tick < b->tick; });
        double end = -INFINITY, addedEnd = -INFINITY;
        for (auto e : items) {
            if (e->tick < (e->handle ? addedEnd : end))
                throw Error("Overlapping note or duplicate controller point. Replace the existing event first");
            double finish = e->kind == Kind::Note ? e->tick + e->duration : std::nextafter(e->tick, INFINITY);
            end = (std::max)(end, finish);
            if (!e->handle) addedEnd = finish;
        }
    }
    if (preview || (removed.empty() && add.empty())) return before;
    bool ok;
    if (fixture(h)) {
        auto mock = reinterpret_cast<bool(*)(const Event*, int, const Event*, int)>(h->resolve("test.edit"));
        ok = mock && mock(removed.data(), int(removed.size()), add.data(), int(add.size()));
    } else ok = submit(p, removed, add);
    if (!ok) throw Error("Cubase rejected edit. Inspect the part before retrying");
    try {
        expected.insert(expected.end(), add.begin(), add.end());
        auto after = events(h, p);
        auto sorted = [](const Events& items) {
            std::vector<decltype(Event{}.values())> values;
            for (auto& e : items) values.push_back(e.values());
            std::sort(values.begin(), values.end());
            return values;
        };
        check(sorted(after) == sorted(expected));
        return after;
    } catch (...) {
        throw Error("Edit submitted but readback failed. Inspect the part before retrying");
    }
}
// Named commands from Cubase 15's Key Commands catalog. Like keycmd.cpp,
// verify ICommandManager and GCommand before dispatch. No arbitrary command,
// key events, simulated clicks, hooks or memory writes to an audio clip.
struct Action { const char* id; const char* category; const char* label; };
constexpr Action actions[] = {
    {"open_editor", "Editors", "Open Sample Editor in Window"},
    {"open_lower_editor", "Editors", "Open Sample Editor in Lower Zone"},
    {"pitch_reference", "Sample Editor", "VariAudio - Show MIDI Reference Track"},
    {"pitch_quantize", "Sample Editor", "VariAudio - Quantize Pitch"},
    {"pitch_bypass", "Sample Editor", "VariAudio - Bypass Pitching"},
    {"pitch_snap", "Sample Editor", "VariAudio - Toggle Pitch Snap Mode"},
    {"pitch_extract_midi", "Sample Editor", "VariAudio - Extract MIDI..."},
    {"pitch_reanalyze", "Sample Editor", "VariAudio - Reanalyze"},
    {"pitch_reset", "Sample Editor", "VariAudio - Reset Pitch Changes"},
    {"pitch_curve_reset", "Sample Editor", "VariAudio - Reset Pitch Curve Changes"},
    {"warp_reset", "Sample Editor", "VariAudio - Reset Warp Changes"},
    {"warp_bypass", "Sample Editor", "Bypass Warping"},
    {"warp_from_hitpoints", "Audio Realtime Processing", "Create Warp Tabs from Hitpoints"},
    {"warp_quantize_toggle", "Quantize Category", "AudioWarp Quantize On/Off"},
    {"warp_copy", "Audio", "Copy Warp Markers from Selected Event"},
    {"warp_paste", "Audio", "Paste Warp Markers to Selected Events"},
    {"warp_tool", "Tool", "Free Warp Tool"},
};
bool audioCommand(const CuHost* h, const std::string& id, bool execute)
{
    auto action = std::find_if(std::begin(actions), std::end(actions), [&](auto& a){ return id == a.id; });
    if (action == std::end(actions)) throw Error("Unknown audio command");
    if (fixture(h)) {
        auto mock = reinterpret_cast<bool(*)(const char*, bool)>(h->resolve("test.audio"));
        return mock && mock(action->id, execute);
    }
    if (!h->resolve || std::strcmp(h->hostVersion, "15.0.20.226")) return false;
    auto global = reinterpret_cast<Address>(h->resolve("gCommandManager"));
    if (global != base + 0x77b66e0) return false;
    Address manager = field(global);
    expect(manager, 0x65ca9d8);
    Address self = manager + 0x20;
    expect(self, 0x65cab48);
    if (field(field(self), 3*8) != base + 0x479fa60 || field(field(self), 5*8) != base + 0x479fd70)
        return false;
    auto lookup = reinterpret_cast<Address(*)(Address,const char*,const char*)>(field(field(self), 3 * 8));
    Address command = lookup(self, action->category, action->label);
    if (!command || field(command) != base + 0x65d0cb0) return false;
    if (!execute) return true;
    auto invoke = reinterpret_cast<uint64_t(*)(Address,Address,int)>(field(field(self), 5 * 8));
    return int(invoke(self, command, 0)) != -1;
}

std::vector<AudioEvent> audioEvents(const CuHost* h, int index, int tracks)
{
    Address root = activeRoot(h);
    bool selected = false;
    Address track = trackAt(root, index, tracks, CU_TRACK_AUDIO, selected);
    Address node = field(track, 0x58);
    expect(node, 0x61ce490);
    std::vector<AudioEvent> result;
    int selectedCount = 0;
    walk(node, eventCount(node), [&](Address ev) {
        bool chosen = (field<unsigned>(ev, 0x30) & 1) != 0;
        if (chosen) ++selectedCount;
        if (field(ev) != base + 0x5f8d818) return; // direct MAudioEvent only
        double start = field<double>(ev, 0x60), length = field<double>(ev, 0x68), offset = field<double>(ev, 0x70);
        check(std::isfinite(start) && std::isfinite(length) && length > 0 && std::isfinite(offset));
        result.push_back({root, track, ev, field(ev, 0x48), start, length, offset,
                          field<int>(node, 0x38), chosen, false});
    });
    for (auto& e : result) e.target = selected && selectedCount == 1 && e.selected;
    return result;
}
} // namespace live
