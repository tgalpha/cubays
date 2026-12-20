#pragma once
#include <cubays/cubays.h>
#include <tuple>
#include <string>
#include <vector>

namespace live {
enum class Kind { Note, CC, Bend, Other };
struct Event {
    Kind kind;
    double tick, duration;
    int key, value, channel, release;
    uintptr_t handle = 0;
    auto values() const { return std::make_tuple(kind, tick, duration, key, value, channel, release); }
    bool operator==(const Event&) const = default;
};

// Native references are borrowed for one UI dispatch. Only opaque IDs leave the DLL.
struct Part {
    uintptr_t root, track, event, data;
    double start, length, offset;
    int events;
    bool selected, writable;

    auto identity() const { return std::make_tuple(root, track, event, data, start, length, offset); }
};
std::vector<Part> parts(const CuHost*, int index, int tracks, int type);
using Events = std::vector<Event>;
Events events(const CuHost*, const Part&);
Events edit(const CuHost*, const Part&, const Events& before, const std::vector<bool>& remove,
            const Events& add, bool preview);
struct AudioEvent {
    uintptr_t root, track, event, clip;
    double start, length, offset;
    int timebase;
    bool selected, target;
    auto identity() const { return std::make_tuple(root, track, event, clip, start, length, offset, timebase); }
};
std::vector<AudioEvent> audioEvents(const CuHost*, int index, int tracks);
bool audioCommand(const CuHost*, const std::string& id, bool execute);
} // namespace live
