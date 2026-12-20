#pragma once
#include <cubays/cubays.h>
#include <tuple>
#include <vector>

namespace live {
struct Note {
    double tick, duration;
    int pitch, velocity, channel;
    bool operator==(const Note&) const = default;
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
std::vector<Note> notes(const CuHost*, const Part&);
void insert(const CuHost*, const Part&, const std::vector<Note>& batch);
} // namespace live
