// Cubase 15.0.20.226 x64. Executed only on the Cubays UI queue.
// The loader pins this mapping to the verified Cubase executable. Never
// reuse these offsets for a different build or synthesize events in place.
#include <windows.h>
#include "live_midi.h"
#include <algorithm>
#include <cmath>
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
    expect(target, midi ? 0x5f38458 : 0x5fb6920);
    expect(field(target, 0x50), midi ? 0x5f38ce0 : 0x607ad80);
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
bool submit(const Part& part, const std::vector<Note>& batch)
{
    Owned macro(fn<Object(*)(Object)>(0x3165960)(allocate(0x58)));
    for (const Note& n : batch) {
        Owned note(fn<Object(*)(Object, short, unsigned char)>(0x1bb0b30)(
            allocate(0x108), short(n.pitch), static_cast<unsigned char>(n.velocity)));
        fn<void(*)(Object, int)>(0x1bad090)(note.p, n.channel - 1);
        fn<void(*)(Object, double)>(0x1bb0f80)(note.p, n.tick);
        fn<void(*)(Object, double)>(0x1bb0fa0)(note.p, n.duration);
        Owned command(fn<Object(*)(Object, Object, Address, unsigned char)>(0x3168220)(
            allocate(0x38), note.p, part.data, 1));
        note.p = nullptr; // MInsertCommand owns an unperformed or undone note.
        if (!fn<bool(*)(Object, Object)>(0x3165b40)(macro.p, command.p)) return false;
        command.p = nullptr; // MMacroCommand takes the original reference.
    }
    return fn<bool(*)(Object, const wchar_t*, Address)>(0x31644b0)(
        macro.p, L"Cubays MIDI notes", part.root);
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

std::vector<Note> notes(const CuHost* h, const Part& p)
{
    check(activeRoot(h) == p.root && field(p.event, 0x58) == p.data);
    std::vector<Note> result;
    walk(p.data, eventCount(p.data), [&](Address ev) {
        if (field(ev) != base + 0x5f32868) return;
        // The 7-bit velocity getter uses two scales around the midpoint.
        double v = field<double>(ev, 0x68);
        check(v >= 0 && v <= 1);
        int velocity = v <= .5 ? int(v * 128) : 64 + int((v - .5) * 126 + .5);
        Note n{field<double>(ev, 0x58), field<double>(ev, 0xb8), field<short>(ev, 0x62),
               velocity, field<unsigned char>(ev, 0x60) + 1};
        check(std::isfinite(n.tick) && std::isfinite(n.duration) && n.duration >= 0 &&
              n.pitch >= 0 && n.pitch <= 127 && n.channel <= 16);
        result.push_back(n);
    });
    return result;
}

void insert(const CuHost* h, const Part& p, const std::vector<Note>& batch)
{
    if (!p.selected || !p.writable) throw Error("Select only the target track and use an unshared, untrimmed, unlocked MIDI part");
    auto before = notes(h, p);
    if (batch.empty() || batch.size() > 64) throw Error("Expected 1 to 64 notes");
    for (auto it = batch.begin(); it != batch.end(); ++it) {
        const Note& n = *it;
        if (!(n.tick >= 0 && n.duration >= 1 && n.tick + n.duration <= p.length))
            throw Error("Note outside MIDI part");
        auto overlaps = [&](const Note& other) {
            return n.pitch == other.pitch && n.channel == other.channel &&
                   n.tick < other.tick + other.duration && other.tick < n.tick + n.duration;
        };
        if (std::any_of(before.begin(), before.end(), overlaps) || std::any_of(batch.begin(), it, overlaps))
            throw Error("Overlapping notes on the same channel and pitch");
    }
    bool ok;
    if (fixture(h)) {
        auto mock = reinterpret_cast<bool(*)(const Note*, int)>(h->resolve("test.insert"));
        ok = mock && mock(batch.data(), int(batch.size()));
    } else ok = submit(p, batch);
    if (!ok) throw Error("Cubase rejected insertion. Inspect the part before retrying");
    try {
        auto after = notes(h, p);
        check(after.size() == before.size() + batch.size());
        for (const auto& n : batch) check(std::find(after.begin(), after.end(), n) != after.end());
    } catch (...) {
        throw Error("Insertion submitted but readback failed. Inspect the part before retrying");
    }
}
} // namespace live
