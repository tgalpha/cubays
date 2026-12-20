#include <cubays/service_daw.h>
#include "keycmd.h"
#include "service_logic.h"
#include <cstring>

namespace cucu::service {
namespace {
struct Action { const char* id; const char* category; const char* name; };
constexpr Action actions[] = {
    {"play", "Transport", "Start"}, {"stop", "Transport", "Stop"},
    {"toggle_cycle", "Transport", "Cycle"}, {"record", "Transport", "Record"},
    {"return_to_zero", "Transport", "Return to Zero"},
    {"left_locator", "Transport", "To Left Locator"}, {"right_locator", "Transport", "To Right Locator"},
    {"previous_bar", "Transport", "Step Back Bar"}, {"next_bar", "Transport", "Step Bar"},
    {"quantize", "MIDI", "Quantize"}, {"quantize_lengths", "MIDI", "Quantize Lengths"},
    {"legato", "MIDI", "Legato"}, {"fixed_lengths", "MIDI", "Fixed Lengths"},
    {"transpose_up", "Edit", "Transpose Up"}, {"transpose_down", "Edit", "Transpose Down"},
    {"midi_import", "File", "Import MIDI File"}, {"midi_export", "File", "Export MIDI File"},
    {"midi_snapshot", "File", "Write MIDI File to Project Folder"},
};
int run(const char* id)
{
    if (id) for (auto& a : actions)
        if (!std::strcmp(a.id, id)) return keycmd::runCommand(a.category, a.name) ? 1 : 0;
    return -1;
}
const CuDawApi api{ CU_DAW_API_VERSION, sizeof(CuDawApi), 0, 0, run };
const void* init(std::string&) { return &api; }
}
extern const Desc kDawService = { CU_SVC_DAW_NAME, CU_DAW_API_VERSION, true, init, nullptr, nullptr, nullptr };
} // namespace cucu::service
