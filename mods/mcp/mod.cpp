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
std::map<decltype(live::AudioEvent{}.identity()), string> audioIds;
struct Snapshot { string revision; live::Events content; };
std::map<string, Snapshot> snapshots;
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
    if (event == CU_EVENT_PROJECT_CHANGED) { tracks.clear(); inserts.clear(); parts.clear(); snapshots.clear(); audioIds.clear(); project = nextId(); }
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

string revisionFor(const string& part, const live::Events& content)
{
    if (!snapshots.count(part) && snapshots.size() >= 12) snapshots.erase(snapshots.begin());
    auto& s = snapshots[part];
    if (s.revision.empty() || s.content != content) s = {nextId(), content};
    return s.revision;
}
string eventJson(const live::Event& e, int index)
{
    string out = "{\"index\":" + to_string(index);
    if (e.kind == live::Kind::Other) return out + ",\"kind\":\"other\"}";
    out += ",\"tick\":" + number(e.tick) + ",\"channel\":" + to_string(e.channel);
    if (e.kind == live::Kind::Note)
        return out + ",\"kind\":\"note\",\"pitch\":" + to_string(e.key) + ",\"duration\":" + number(e.duration) +
            ",\"velocity\":" + to_string(e.value) + ",\"release_velocity\":" + to_string(e.release) + "}";
    if (e.kind == live::Kind::CC) out += ",\"kind\":\"cc\",\"control\":" + to_string(e.key);
    else out += ",\"kind\":\"bend\"";
    return out + ",\"value\":" + to_string(e.value) + "}";
}

live::Events parseEvents(const Value& input, bool legacy)
{
    if (input.kind != Value::Arr || input.size() > (legacy ? 64 : 2048)) throw Error("Invalid event batch");
    live::Events result;
    for (const auto& n : input.a) {
        int channel = indexOf(n, "channel", 16);
        if (!channel) throw Error("Channel must be positive");
        auto kind = legacy ? "note" : n["kind"].str();
        double tick = n["tick"].num(-1);
        if (kind == "note") {
            int velocity = indexOf(n, "velocity", 127);
            if (!velocity) throw Error("Velocity must be positive");
            int release = n["release_velocity"].isNull() ? 64 : int(indexOf(n, "release_velocity", 127));
            result.push_back({live::Kind::Note, tick, n["duration"].num(-1), int(indexOf(n,"pitch",127)),
                              velocity, channel, release});
        } else if (kind == "cc") {
            result.push_back({live::Kind::CC, tick, 0, int(indexOf(n,"control",127)),
                              int(indexOf(n,"value",127)), channel, 0});
        } else if (kind == "bend") {
            double v = n["value"].num(-9000);
            if (!(v >= -8192 && v <= 8191 && std::floor(v) == v)) throw Error("Bad pitch bend");
            result.push_back({live::Kind::Bend, tick, 0, 0, int(v), channel, 0});
        } else throw Error("Unknown event kind");
    }
    return result;
}

string editEvents(const Value& a, const live::Part& p, const live::Events& before, const string& rev)
{
    const string mode = a["mode"].str(), scope = a["scope"].str();
    bool preview = a["preview"].boolean(true);
    if (mode != "append" && mode != "replace" && mode != "clear" && mode != "patch")
        throw Error("Invalid MIDI edit mode");
    if ((mode == "patch" || mode == "append") &&
        (!a["scope"].isNull() || !a["channel"].isNull() || !a["control"].isNull() ||
         !a["start_tick"].isNull() || !a["end_tick"].isNull()))
        throw Error("Filters apply only to replace and clear");
    if (mode != "patch" && a["indices"].size()) throw Error("Use patch for edits by event index");
    if ((mode != "append" || !a["revision"].isNull()) && a["revision"].str() != rev)
        throw Error("Missing or stale revision. Call midi_read_events again");
    auto add = parseEvents(a["events"], false);
    if ((mode == "clear" && !add.empty()) || ((mode == "append" || mode == "replace") && add.empty()))
        throw Error("Use clear for deletion or provide events for append/replace");
    std::vector<bool> remove(before.size());
    if (mode == "patch") {
        if (a["indices"].kind != Value::Arr || !a["indices"].size()) throw Error("Patch requires indices");
        for (auto& v : a["indices"].a) {
            double i = v.num(-1);
            if (!(i >= 0 && i < before.size() && i == std::floor(i)) || remove[size_t(i)])
                throw Error("Bad or duplicate event index");
            if (before[size_t(i)].kind == live::Kind::Other) throw Error("Unsupported event in patch");
            remove[size_t(i)] = true;
        }
    } else if (mode != "append") {
        if (scope != "note" && scope != "cc" && scope != "bend" && scope != "all")
            throw Error("Choose an explicit replacement scope");
        int ch = a["channel"].isNull() ? 0 : int(indexOf(a,"channel",16));
        int cc = a["control"].isNull() ? -1 : int(indexOf(a,"control",127));
        double from = a["start_tick"].num(0), to = a["end_tick"].num(p.length);
        bool range = !a["start_tick"].isNull() || !a["end_tick"].isNull();
        if ((!a["start_tick"].isNull() && a["start_tick"].kind != Value::Num) ||
            (!a["end_tick"].isNull() && a["end_tick"].kind != Value::Num) ||
            !(from >= 0 && to > from && to <= p.length) || (cc >= 0 && scope != "cc") ||
            (!a["channel"].isNull() && !ch)) throw Error("Invalid replacement filter");
        auto matches = [&](auto& e) {
            if (e.kind == live::Kind::Other) return scope == "all" && !range && !ch;
            return (scope == "all" || (scope == "cc" && e.kind == live::Kind::CC) ||
                    (scope == "note" && e.kind == live::Kind::Note) || (scope == "bend" && e.kind == live::Kind::Bend)) &&
                   (!ch || e.channel == ch) && (cc < 0 || cc == e.key) &&
                   (!range || (e.tick >= from && e.tick < to));
        };
        for (size_t i = 0; i < before.size(); ++i) remove[i] = matches(before[i]);
        for (auto& e : add) if (!matches(e)) throw Error("Replacement event outside scope");
    }
    size_t count = std::count(remove.begin(), remove.end(), true);
    if (!preview && mode != "append" && !a["confirm_remove"].boolean())
        throw Error("Confirm removal explicitly after checking preview");
    auto after = live::edit(host, p, before, remove, add, preview);
    return "{\"preview\":" + boolean(preview) + ",\"verified\":" + boolean(!preview) +
        ",\"remove_count\":" + to_string(count) + ",\"insert_count\":" + to_string(add.size()) +
        ",\"result_count\":" + to_string(before.size() - count + add.size()) +
        ",\"revision\":" + quote(revisionFor(a["part_id"].str(), after)) + "}";
}

string liveMidi(const Value& a, const std::vector<CuTrack>& list, CuTrack t)
{
    auto op = a["op"].str();
    CuTrackInfo info{sizeof(CuTrackInfo)};
    if (!host->trackInfo(t, &info)) throw Error("Track list changed");
    if (op == "insert_notes" || (op == "edit_events" && !a["preview"].boolean(true))) {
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
        auto content = live::events(host, p);
        if (op == "events" || op == "edit_events") {
            auto revision = revisionFor(it->second, content);
            if (op == "edit_events") return editEvents(a, p, content, revision);
            if (!a["revision"].isNull() && a["revision"].str() != revision)
                throw Error("Stale revision. Restart paging");
            auto out = page(a, int(content.size()), [&](int i) { return eventJson(content[i], i); });
            return "{\"revision\":" + quote(revision) + ",\"ppq\":480," + out.substr(1);
        }
        if (op == "notes") {
            std::erase_if(content, [](auto& e) { return e.kind != live::Kind::Note; });
            return page(a, int(content.size()), [&](int i) {
                const auto& n = content[i];
                return "{\"tick\":" + number(n.tick) + ",\"duration\":" + number(n.duration) +
                    ",\"pitch\":" + to_string(n.key) + ",\"velocity\":" + to_string(n.value) +
                    ",\"channel\":" + to_string(n.channel) + "}";
            });
        }
        auto batch = parseEvents(a["notes"], true);
        if (batch.empty()) throw Error("Expected 1 to 64 notes");
        live::edit(host, p, content, std::vector<bool>(content.size()), batch, false);
        return "{\"inserted\":" + to_string(batch.size()) + ",\"verified\":true,\"part_id\":" + quote(a["part_id"].str()) + "}";
    }
    throw Error("Stale or mismatched part_id, refresh MIDI parts");
}

string execute(const Value& a)
{
    const auto op = a["op"].str();
    if (op == "snapshot_prepare" || op == "snapshot_export" || op == "audio_project") {
        requireEdit();
        if (!daw || !host->projectDir) throw Error("Project export unavailable");
        char dir[4096]{};
        int length = host->projectDir(dir, sizeof dir);
        if (length <= 0 || length >= int(sizeof dir)) throw Error("Open a saved project first");
        if (op == "snapshot_prepare" || op == "audio_project")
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
    if (op == "parts" || op == "notes" || op == "insert_notes" || op == "events" || op == "edit_events") return liveMidi(a, list, t);
    if (op == "audio_events" || op == "audio_command") {
        CuTrackInfo info{sizeof(CuTrackInfo)};
        if (!host->trackInfo(t, &info) || info.type != CU_TRACK_AUDIO) throw Error("Select a direct audio track");
        int index = int(std::find(list.begin(), list.end(), t) - list.begin());
        auto audio = live::audioEvents(host, index, int(list.size()));
        if (op == "audio_events") return page(a, int(audio.size()), [&](int i) {
            const auto& e = audio[i];
            return "{\"event_id\":" + quote(token(audioIds, e.identity())) +
                ",\"native_start\":" + number(e.start) + ",\"native_length\":" + number(e.length) +
                ",\"native_offset\":" + number(e.offset) + ",\"timebase\":" + to_string(e.timebase) +
                ",\"selected\":" + boolean(e.selected) + ",\"target\":" + boolean(e.target) + "}";
        });
        auto action = a["action"].str();
        bool execute = a["confirm_current_selection"].boolean(false);
        for (auto& e : audio) {
            auto id = audioIds.find(e.identity());
            if (id == audioIds.end() || id->second != a["event_id"].str()) continue;
            if (!execute) return "{\"registered\":" + boolean(live::audioCommand(host, action, false)) +
                ",\"target_selected\":" + boolean(e.target) + ",\"executed\":false}";
            requireEdit();
            if (!e.target || !(info.flags & CU_TRACK_SELECTED))
                throw Error("Select only the target audio track and its event");
            if (!live::audioCommand(host, action, true))
                throw Error("Audio command unavailable. Check Sample Editor focus and selection");
            return "{\"command_accepted\":true,\"scope\":\"current Cubase editor selection\",\"verified\":false}";
        }
        throw Error("Stale audio event. Refresh vocal_list_events");
    }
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
constexpr DWORD maxRequest = 256 * 1024, maxReply = 256 * 1024;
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
    std::vector<char> buf(bytes);
    DWORD read = 0;
    if (!ReadFile(pipe, buf.data(), bytes, &read, nullptr) || !read) { reset(); return; }
    pending.assign(buf.data(), read);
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
    parts.clear(); snapshots.clear(); audioIds.clear();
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
