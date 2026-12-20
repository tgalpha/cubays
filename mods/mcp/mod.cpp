// Single UI-thread dispatcher. No Cubase object or pointer crosses the pipe.
#include <windows.h>
#include <sddl.h>
#include <cubays/service_daw.h>
#include "json.h"
#include "live_midi.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using std::string;
using cucu::json::Value;
using std::to_string;
const CuHost* host;
const CuDawApi* daw;
using Error = std::runtime_error;

string quote(const string& text)
{
    string out = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (c < 32) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", c);
            out += escaped;
        } else out += c;
    }
    return out + '"';
}
string boolean(bool on) { return on ? "true" : "false"; }
string number(double n)
{
    if (!std::isfinite(n)) throw Error("Non-finite plug-in value");
    char buf[48];
    auto result = std::to_chars(buf, buf + sizeof buf, n);
    if (result.ec != std::errc{}) throw Error("Invalid plug-in value");
    return {buf, result.ptr};
}
uint32_t indexOf(const Value& args, const char* key, uint32_t max = INT_MAX)
{
    double n = args[key].num(-1);
    if (!(n >= 0 && n <= max && n == std::floor(n))) throw Error(string("Invalid ") + key);
    return static_cast<uint32_t>(n);
}

// IDs are session-local. A new project invalidates all IDs, including any
// outstanding edit requests. Never target the first track matching a name.
std::map<CuTrack, string> tracks;
std::map<CuInsert, string> inserts;
std::map<decltype(live::Part{}.identity()), string> parts;
string instanceId, project;
uint64_t serial;
string nextId() { return instanceId + "-" + to_string(++serial); }
template<class T> string token(std::map<T, string>& ids, T key)
{
    auto& id = ids[key];
    if (id.empty()) id = nextId();
    return id;
}
void projectChanged(void*, CuEvent event)
{
    if (event == CU_EVENT_PROJECT_CHANGED) { tracks.clear(); inserts.clear(); parts.clear(); project = nextId(); }
}
bool editing() { return host->settingGetBool(host, "allowEdits", 0) == 1; }
void requireEdit()
{
    if (!editing()) throw Error("Read-only. Enable Allow control and editing in Mods > Cubays MCP.");
}
std::vector<CuTrack> listed()
{
    int n = host->trackList(nullptr, 0);
    if (n < 0 || n > 65536) throw Error("Track list unavailable");
    std::vector<CuTrack> list(n);
    if (host->trackList(list.data(), n) != n) throw Error("Track list changed, refresh tracks");
    return list;
}
const char* trackType(int type)
{
    switch (type) {
        case CU_TRACK_AUDIO: return "audio";
        case CU_TRACK_INSTRUMENT: return "instrument";
        case CU_TRACK_MIDI: return "midi";
        case CU_TRACK_SAMPLER: return "sampler";
        case CU_TRACK_DRUM: return "drum";
        case CU_TRACK_GROUP: return "group";
        case CU_TRACK_FX: return "fx";
        case CU_TRACK_VCA: return "vca";
        case CU_TRACK_FOLDER: return "folder";
        default: return "other";
    }
}

template<class Row>
string page(const Value& a, int total, Row row)
{
    int start = indexOf(a, "offset"), limit = indexOf(a, "limit", 64);
    if (total < 0 || start > total || !limit) throw Error("Invalid page or target unavailable");
    string out = "{\"total\":" + to_string(total) + ",\"items\":[";
    for (int i = start; i < total && i - start < limit; ++i) {
        if (i != start) out += ',';
        out += row(i);
    }
    return out + "]}";
}

struct Watch {
    CuTrack t;
    explicit Watch(CuTrack track) : t(track)
    {
        if (host->trackWatch(t, 1) < 0) throw Error("Track no longer available");
    }
    ~Watch() { host->trackWatch(t, 0); }
};
string param(CuInsert fx, int index, const CuParamInfo& info)
{
    double v = host->paramGet(fx, info.id);
    char display[256]{};
    host->paramToString(fx, info.id, v, display, sizeof display);
    return "{\"index\":" + to_string(index) + ",\"param_id\":" + to_string(info.id) +
        ",\"name\":" + quote(info.title) + ",\"units\":" + quote(info.units) +
        ",\"normalized\":" + number(v) + ",\"display\":" + quote(display) +
        ",\"steps\":" + to_string(info.stepCount) + ",\"read_only\":" + boolean(info.flags & 2) + "}";
}

string liveMidi(const Value& a, const std::vector<CuTrack>& list, CuTrack t)
{
    auto op = a["op"].str();
    CuTrackInfo info{sizeof(CuTrackInfo)};
    if (!host->trackInfo(t, &info)) throw Error("Track list changed");
    if (op == "insert_notes") {
        requireEdit();
        if (!(info.flags & CU_TRACK_SELECTED)) throw Error("Select the target track in Cubase");
    }
    int index = int(std::find(list.begin(), list.end(), t) - list.begin());
    auto current = live::parts(host, index, int(list.size()), info.type);
    if (op == "parts") return page(a, int(current.size()), [&](int i) {
        const auto& p = current[i];
        return "{\"part_id\":" + quote(token(parts, p.identity())) +
            ",\"start_tick\":" + number(p.start) + ",\"duration\":" + number(p.length) +
            ",\"offset\":" + number(p.offset) + ",\"ppq\":480,\"event_count\":" + to_string(p.events) +
            ",\"simple_part\":" + boolean(p.writable) + ",\"sole_track_selected\":" + boolean(p.selected) + "}";
    });
    for (const auto& p : current) {
        auto it = parts.find(p.identity());
        if (it == parts.end() || it->second != a["part_id"].str()) continue;
        if (op == "notes") {
            auto content = live::notes(host, p);
            return page(a, int(content.size()), [&](int i) {
                const auto& n = content[i];
                return "{\"tick\":" + number(n.tick) + ",\"duration\":" + number(n.duration) +
                    ",\"pitch\":" + to_string(n.pitch) + ",\"velocity\":" + to_string(n.velocity) +
                    ",\"channel\":" + to_string(n.channel) + "}";
            });
        }
        const auto& input = a["notes"];
        if (input.kind != Value::Arr || !input.size() || input.size() > 64) throw Error("Expected 1 to 64 notes");
        std::vector<live::Note> batch;
        for (const auto& n : input.a) {
            int channel = indexOf(n, "channel", 16), velocity = indexOf(n, "velocity", 127);
            if (!channel || !velocity) throw Error("Channel and velocity must be positive");
            batch.push_back({n["tick"].num(-1), n["duration"].num(-1), int(indexOf(n, "pitch", 127)), velocity, channel});
        }
        live::insert(host, p, batch);
        return "{\"inserted\":" + to_string(batch.size()) + ",\"verified\":true,\"part_id\":" + quote(a["part_id"].str()) + "}";
    }
    throw Error("Stale or mismatched part_id, refresh MIDI parts");
}

string execute(const Value& a)
{
    const auto op = a["op"].str();
    if (op == "snapshot_prepare" || op == "snapshot_export") {
        requireEdit();
        if (!daw || !host->projectDir) throw Error("Project export unavailable");
        char dir[4096]{};
        int length = host->projectDir(dir, sizeof dir);
        if (length <= 0 || length >= int(sizeof dir)) throw Error("Open a saved project first");
        if (op == "snapshot_prepare")
            return "{\"project\":" + quote(project) + ",\"directory\":" + quote(dir) + "}";
        if (a["project"].str() != project || a["directory"].str() != dir)
            throw Error("Project changed before MIDI export");
        if (daw->run("midi_snapshot") != 1) throw Error("MIDI export unavailable");
        return "{\"command_accepted\":true}";
    }
    if (op == "status") {
        return "{\"cubase\":" + quote(host->hostVersion) + ",\"allow_edits\":" + boolean(editing()) +
            ",\"instance_id\":" + quote(instanceId) +
            ",\"daw_service\":" + boolean(daw != nullptr) + ",\"track_count\":" + to_string(listed().size()) + "}";
    }
    if (op == "command") {
        requireEdit();
        if (!daw) throw Error("Install the Cubays core with cubays.daw support");
        const auto action = a["action"].str();
        if (action != "play" && action != "stop" && action != "record" && action != "toggle_cycle" &&
            action != "return_to_zero" && action != "previous_bar" && action != "next_bar" &&
            action != "left_locator" && action != "right_locator" && action != "midi_import" &&
            action != "midi_export") throw Error("Invalid command");
        if (daw->run(action.c_str()) != 1) throw Error("Cubase rejected the command or it is unavailable");
        return "{\"command_accepted\":true}";
    }
    auto list = listed();
    if (op == "tracks") return page(a, int(list.size()), [&](int i) {
        CuTrack t = list[i];
        CuTrackInfo info{sizeof(CuTrackInfo)};
        if (!host->trackInfo(t, &info)) throw Error("Track list changed");
        char name[512]{};
        host->trackName(t, name, sizeof name);
        return "{\"track_id\":" + quote(token(tracks, t)) + ",\"index\":" + to_string(i) +
            ",\"name\":" + quote(name) + ",\"type\":" + quote(trackType(info.type)) +
            ",\"selected\":" + boolean(info.flags & CU_TRACK_SELECTED) +
            ",\"active\":" + boolean(t == host->activeTrack()) +
            ",\"has_channel\":" + boolean(info.flags & CU_TRACK_ENABLED) +
            ",\"has_inserts\":" + boolean(info.flags & CU_TRACK_HAS_INSERTS) +
            ",\"color_argb\":" + ((info.flags & CU_TRACK_HAS_COLOR) ? to_string(info.colorArgb) : "null") + "}";
    });
    CuTrack t = nullptr;
    for (auto candidate : list) {
        auto it = tracks.find(candidate);
        if (it != tracks.end() && it->second == a["track_id"].str()) { t = candidate; break; }
    }
    if (!t) throw Error("Stale track_id, refresh tracks");
    if (op == "parts" || op == "notes" || op == "insert_notes") return liveMidi(a, list, t);
    if (op == "selection") {
        requireEdit();
        CuTrackInfo info{sizeof(CuTrackInfo)};
        // A pure MIDI track may be selected without a mixer channel, so
        // activeTrack() alone cannot identify the editor's target.
        if (!host->trackInfo(t, &info) || !(info.flags & CU_TRACK_SELECTED) ||
            !(info.type & (CU_TRACK_MIDI | CU_TRACK_INSTRUMENT | CU_TRACK_DRUM | CU_TRACK_SAMPLER)))
            throw Error("Select the target MIDI or instrument track in Cubase first");
        for (auto other : list) {
            CuTrackInfo check{sizeof(CuTrackInfo)};
            if (other != t && (!host->trackInfo(other, &check) || (check.flags & CU_TRACK_SELECTED)))
                throw Error("Select a single MIDI track before editing");
        }
        auto action = a["action"].str();
        if (action != "quantize" && action != "quantize_lengths" && action != "legato" &&
            action != "fixed_lengths" && action != "transpose_up" && action != "transpose_down")
            throw Error("Unsupported MIDI action");
        if (!daw || daw->run(action.c_str()) != 1) throw Error("MIDI selection command unavailable");
        return "{\"command_accepted\":true,\"scope\":\"Cubase editor selection\"}";
    }
    Watch watch(t);
    int slots = host->insertCount(t);
    if (op == "inserts") return page(a, slots, [&](int i) {
        CuInsert fx = host->insertAt(t, i);
        string prefix = "{\"slot\":" + to_string(i);
        if (!fx) return prefix + ",\"insert_id\":null}";
        char name[512]{};
        host->insertName(fx, name, sizeof name);
        return prefix + ",\"insert_id\":" + quote(token(inserts, fx)) + ",\"name\":" + quote(name) +
            ",\"bypassed\":" + boolean(host->insertBypassed(fx)) +
            ",\"active\":" + boolean(host->insertActive(fx)) + "}";
    });
    int slot = indexOf(a, "slot");
    CuInsert fx = slot < slots ? host->insertAt(t, slot) : nullptr;
    auto found = inserts.find(fx);
    if (!fx || found == inserts.end() || found->second != a["insert_id"].str() || host->insertSlotIndex(fx) != slot)
        throw Error("Insert moved or replaced, refresh inserts");
    if (op == "bypass") {
        requireEdit();
        if (a["bypassed"].kind != Value::Bool) throw Error("Expected boolean bypassed");
        host->setInsertBypassed(fx, a["bypassed"].b);
        return "{\"requested_bypass\":" + boolean(a["bypassed"].b) + ",\"verify_with\":\"list_inserts\"}";
    }
    if (!host->insertEditController(fx)) throw Error("No live VST3 edit controller");
    int count = host->paramCount(fx);
    auto metadata = [&](int i) {
        CuParamInfo p{};
        if (i >= count || host->paramInfo(fx, i, &p) != 0) throw Error("Parameter unavailable");
        return p;
    };
    if (op == "parameters") return page(a, count, [&](int i) { return param(fx, i, metadata(i)); });
    if (op != "set_parameter") throw Error("Unknown request");
    requireEdit();
    int i = indexOf(a, "index");
    auto p = metadata(i);
    if (p.id != indexOf(a, "param_id", UINT32_MAX) || (p.flags & 2)) throw Error("Parameter changed or read-only");
    double value = a["normalized"].num(-1);
    if (!(value >= 0 && value <= 1)) throw Error("Expected a normalized value in [0, 1]");
    host->paramBeginEdit(fx, p.id);
    host->paramPerformEdit(fx, p.id, value);
    host->paramEndEdit(fx, p.id);
    return param(fx, i, p);
}

// One local client, one bounded request per connection. Nonblocking I/O on a
// message-only window avoids worker shutdown races and waits on the audio path.
constexpr DWORD maxRequest = 8192, maxReply = 256 * 1024;
constexpr wchar_t windowClass[] = L"Cubays.MCP.0.1";
HWND window;
HANDLE pipe = INVALID_HANDLE_VALUE;
int subscription;
enum class State { Listening, Connected, Queued, Replied };
State state;
ULONGLONG connectedAt;
string pending;

HANDLE createPipe()
{
    HANDLE tokenHandle = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tokenHandle)) return INVALID_HANDLE_VALUE;
    DWORD size = 0;
    GetTokenInformation(tokenHandle, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> bytes(size);
    BOOL ok = GetTokenInformation(tokenHandle, TokenUser, bytes.data(), size, &size);
    CloseHandle(tokenHandle);
    PWSTR sid = nullptr;
    if (!ok || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid, &sid))
        return INVALID_HANDLE_VALUE;
    std::wstring acl = std::wstring(L"D:P(A;;GA;;;") + sid + L")";
    LocalFree(sid);
    SECURITY_ATTRIBUTES sa{sizeof(sa)};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr))
        return INVALID_HANDLE_VALUE;
    // Synthetic hosts must never share an endpoint with a live Cubase project.
    std::wstring name = LR"(\\.\pipe\cubays-mcp-v1)";
    if (!std::strcmp(host->hostVersion, "test")) name += L"-test-" + std::to_wstring(GetCurrentProcessId());
    HANDLE result = CreateNamedPipeW(name.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, maxReply, maxRequest, 0, &sa);
    LocalFree(sa.lpSecurityDescriptor);
    return result;
}
void reset()
{
    DisconnectNamedPipe(pipe);
    pending.clear();
    state = State::Listening;
}
void dispatch(void*)
{
    if (state != State::Queued || pipe == INVALID_HANDLE_VALUE) return;
    string reply;
    try {
        Value args;
        string err;
        if (!cucu::json::parse(pending, args, err) || args.kind != Value::Obj) throw Error("Invalid request");
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, nullptr, nullptr)) { reset(); return; }
        if (GetTickCount64() - connectedAt > 4000 || args["expires"].num() < double(GetTickCount64()))
            throw Error("Request expired before execution");
        reply = "{\"result\":" + execute(args) + "}";
        if (reply.size() > maxReply) throw Error("Response too large, use a smaller page");
    } catch (const std::exception& ex) {
        reply = "{\"error\":" + quote(ex.what()) + "}";
    }
    DWORD written = 0;
    if (!WriteFile(pipe, reply.data(), DWORD(reply.size()), &written, nullptr) || written != reply.size()) {
        reset();
        return;
    }
    state = State::Replied;
    connectedAt = GetTickCount64();
}
void poll()
{
    if (state == State::Queued || pipe == INVALID_HANDLE_VALUE) return;
    if (state == State::Listening) {
        if (!ConnectNamedPipe(pipe, nullptr)) {
            DWORD e = GetLastError();
            if (e != ERROR_PIPE_CONNECTED) { if (e != ERROR_PIPE_LISTENING) reset(); return; }
        }
        state = State::Connected;
        connectedAt = GetTickCount64();
    }
    DWORD bytes = 0;
    if (GetTickCount64() - connectedAt > 5000 ||
        !PeekNamedPipe(pipe, nullptr, 0, nullptr, &bytes, nullptr) || bytes > maxRequest) {
        reset();
        return;
    }
    if (!bytes || state == State::Replied) return;
    char buf[maxRequest];
    DWORD read = 0;
    if (!ReadFile(pipe, buf, sizeof buf, &read, nullptr) || !read) { reset(); return; }
    pending.assign(buf, read);
    state = State::Queued;
    host->postToUi(host, dispatch, nullptr);
}
LRESULT CALLBACK procedure(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_TIMER && w == window && wp == 1) { poll(); return 0; }
    return DefWindowProcW(w, msg, wp, lp);
}
HINSTANCE instance;
void stop()
{
    // Invalidate queued work before any cleanup can pump window messages.
    // Cubays purges this module's postToUi callbacks before FreeLibrary.
    if (pipe != INVALID_HANDLE_VALUE) {
        reset();
        CloseHandle(pipe);
        pipe = INVALID_HANDLE_VALUE;
    }
    if (window) { KillTimer(window, 1); DestroyWindow(window); window = nullptr; }
    if (instance) { UnregisterClassW(windowClass, instance); instance = nullptr; }
    if (subscription > 0) host->unsubscribe(subscription);
    subscription = 0;
    tracks.clear();
    inserts.clear();
    parts.clear();
    host = nullptr;
    daw = nullptr;
}
} // namespace

extern "C" CU_EXPORT int CubaysModMain(const CuHost* h)
{
    if (!h || !h->hostVersion || !CU_HOST_HAS_FN(h, trackWatch) || !h->trackInfo || !h->trackList ||
        !h->postToUi || !h->settingGetBool || !h->subscribe || !h->unsubscribe) return -1;
    host = h;
    if (CU_HOST_HAS_FN(h, service)) {
        auto* api = static_cast<const CuDawApi*>(h->service(h, CU_SVC_DAW_NAME, CU_DAW_API_VERSION));
        if (api && api->abiVersion == CU_DAW_API_VERSION && api->structSize >= sizeof(CuDawApi) && api->run) daw = api;
    }
    pipe = createPipe();
    if (pipe == INVALID_HANDLE_VALUE) { stop(); return -2; }
    state = State::Listening;
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    instanceId = to_string(GetCurrentProcessId()) + "-" + to_string((uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime);
    serial = 0;
    project = nextId();
    subscription = h->subscribe(h, projectChanged, nullptr);
    if (subscription <= 0 || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&procedure), &instance)) {
        stop(); return -3;
    }
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = procedure;
    wc.lpszClassName = windowClass;
    if (!RegisterClassW(&wc)) { instance = nullptr; stop(); return -4; }
    window = CreateWindowExW(0, windowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    if (!window || !SetTimer(window, 1, 25, nullptr)) { stop(); return -5; }
    return 0;
}
extern "C" CU_EXPORT void CubaysModExit() { stop(); }
