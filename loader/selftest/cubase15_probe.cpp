// Exercise only published snapshot reads, without changing a project or
// logging its name, paths, track names, plug-in names or parameter values.
#include <cubays/cubays.h>

namespace {
const CuHost* host = nullptr;
int subscription = 0;

void sample(void*, CuEvent event)
{
    if (event != CU_EVENT_ACTIVE_TRACK_CHANGED && event != CU_EVENT_PROJECT_CHANGED &&
        event != CU_EVENT_TRACKS_CHANGED && event != CU_EVENT_INSERTS_CHANGED) return;
    CuTrack tracks[256]{};
    int total = host->trackList(tracks, 256);
    int read = 0, channels = 0, withColor = 0;
    for (int i = 0; i < total && i < 256; ++i) {
        CuTrackInfo info{};
        info.structSize = sizeof info;
        if (host->trackInfo(tracks[i], &info) == 1) {
            ++read;
            if (info.flags & CU_TRACK_ENABLED) ++channels;
            if (info.flags & CU_TRACK_HAS_COLOR) ++withColor;
        }
    }
    CuTrack active = host->activeTrack();
    int slots = active ? host->insertCount(active) : 0;
    int populated = 0, mismatches = 0;
    for (int slot = 0; slot < slots && slot < 256; ++slot) {
        if (CuInsert insert = host->insertAt(active, slot)) {
            ++populated;
            if (host->insertSlotIndex(insert) != slot) ++mismatches;
        }
    }
    host->log(host, CU_LOG_INFO, "SDK check event=%d tracks=%d info=%d channels=%d colors=%d active=%d "
              "slots=%d populated=%d slotMismatches=%d",
              int(event), total, read, channels, withColor, active != nullptr, slots, populated, mismatches);
}
}

extern "C" CU_EXPORT int CubaysModMain(const CuHost* h)
{
    if (!CU_HOST_HAS_FN(h, trackList) || !CU_HOST_HAS_FN(h, trackInfo) ||
        !h->activeTrack || !h->insertCount || !h->insertAt || !h->insertSlotIndex ||
        !h->subscribe || !h->unsubscribe || !h->log) return -1;
    host = h;
    subscription = h->subscribe(h, &sample, nullptr);
    if (subscription <= 0) return -2;
    sample(nullptr, CU_EVENT_PROJECT_CHANGED);
    return 0;
}

extern "C" CU_EXPORT void CubaysModExit()
{
    if (subscription > 0) host->unsubscribe(subscription);
    subscription = 0;
    host = nullptr;
}
