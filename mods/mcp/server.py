"""Cubays MCP stdio entry point. Only the DLL makes Cubase SDK calls."""
import ctypes
import json
import os
from pathlib import Path
import time
from uuid import uuid4
from typing import Annotated, Literal

# Some MCP clients launch child processes with a stripped environment.
# Winsock needs SystemRoot when asyncio loads _overlapped on Windows.
if not os.environ.get("SystemRoot"):
    windows_dir = ctypes.create_unicode_buffer(32768)
    size = ctypes.windll.kernel32.GetSystemWindowsDirectoryW(windows_dir, len(windows_dir))
    if 0 < size < len(windows_dir):
        os.environ["SystemRoot"] = windows_dir.value

import pywintypes
import win32con
import win32file
import win32pipe
import winerror
from mcp.server.fastmcp import FastMCP
from pydantic import BaseModel, ConfigDict, Field

import midi_files as midi
import vocals

mcp = FastMCP("Cubays")
PIPE = r"\\.\pipe\cubays-mcp-v1"
ticks = ctypes.windll.kernel32.GetTickCount64
ticks.restype = ctypes.c_ulonglong
Offset = Annotated[int, Field(ge=0)]
Limit = Annotated[int, Field(ge=1, le=64)]
Transport = Literal["play", "stop", "record", "toggle_cycle", "return_to_zero", "previous_bar",
                    "next_bar", "left_locator", "right_locator"]
Selection = Literal["quantize", "quantize_lengths", "transpose_up", "transpose_down", "legato", "fixed_lengths"]


_READS = {"status", "tracks", "inserts", "parameters", "snapshot_prepare", "parts", "notes", "events", "audio_events", "audio_project"}
_TRANSIENT = {winerror.ERROR_FILE_NOT_FOUND, winerror.ERROR_PIPE_BUSY, winerror.ERROR_BROKEN_PIPE,
              winerror.ERROR_NO_DATA, winerror.ERROR_PIPE_NOT_CONNECTED}


def call(op: str, **args) -> dict[str, object]:
    retry_until = time.monotonic() + 3
    while True:
        pipe = None
        try:
            # SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION: no client impersonation.
            pipe = win32file.CreateFile(PIPE, win32con.GENERIC_READ | win32con.GENERIC_WRITE, 0, None,
                                        win32con.OPEN_EXISTING, 0x00110000, None)
            return _exchange(pipe, op, args)
        except pywintypes.error as exc:
            # Once WriteFile is possible, even a broken pipe cannot tell us
            # whether Cubase already applied the edit. Fail closed for new ops.
            if pipe is not None and op not in _READS:
                raise RuntimeError("Cubays disconnected. Outcome unknown. The request was not retried. "
                                   "Check Cubase before repeating it.") from exc
            if exc.winerror not in _TRANSIENT or time.monotonic() >= retry_until:
                raise RuntimeError("Cubays MCP is offline or busy. Check the mod in Cubase.") from exc
        finally:
            if pipe is not None:
                pipe.Close()
        time.sleep(.025)


def _exchange(pipe, op, args):
    request = json.dumps(dict(op=op, expires=ticks() + 4000, **args), allow_nan=False).encode()
    if len(request) > 256 * 1024:
        raise ValueError("Request too large")
    win32file.WriteFile(pipe, request)
    dialogs = op in ("snapshot_export", "audio_command") or args.get("action") in ("midi_import", "midi_export")
    deadline = time.monotonic() + (120 if dialogs else 6)
    while time.monotonic() < deadline:
        _, size, _ = win32pipe.PeekNamedPipe(pipe, 0)
        if size:
            if size > 262144:
                raise RuntimeError("Oversized reply")
            _, payload = win32file.ReadFile(pipe, size)
            result = json.loads(payload)
            if "error" in result:
                raise RuntimeError(result["error"])
            return result["result"]
        time.sleep(.015)
    raise TimeoutError("Cubase did not reply. Inspect project state before retrying an edit.")


@mcp.tool()
def cubase_status() -> dict[str, object]:
    """Report host, tracks and permissions. Refresh track and insert IDs when instance_id changes."""
    return call("status")


@mcp.tool()
def list_tracks(offset: Offset = 0, limit: Limit = 32) -> dict[str, object]:
    """List visible tracks including selection, type, color, active state and session-scoped track_id."""
    return call("tracks", offset=offset, limit=limit)


@mcp.tool()
def list_inserts(track_id: str, offset: Offset = 0, limit: Limit = 32) -> dict[str, object]:
    """List zero-based insert slots including empty ones, bypass, active state and insert_id."""
    return call("inserts", track_id=track_id, offset=offset, limit=limit)


@mcp.tool()
def list_parameters(track_id: str, slot: Offset, insert_id: str, offset: Offset = 0, limit: Limit = 32) -> dict[str, object]:
    """Read a page of VST3 parameters with index, ID, normalized value, display text and units."""
    return call("parameters", **locals())


@mcp.tool()
def set_parameter(track_id: str, slot: Offset, insert_id: str, index: Offset,
                  param_id: Annotated[int, Field(ge=0, le=4294967295)],
                  normalized: Annotated[float, Field(ge=0, le=1)]) -> dict[str, object]:
    """Perform one VST3 edit gesture. May write automation. Returns immediate controller readback."""
    return call("set_parameter", **locals())


@mcp.tool()
def set_bypass(track_id: str, slot: Offset, insert_id: str, bypassed: bool) -> dict[str, object]:
    """Request an insert bypass change. Check list_inserts after the snapshot refreshes."""
    return call("bypass", **locals())


@mcp.tool()
def transport(action: Transport) -> dict[str, object]:
    """Run one Cubase transport command. Record starts recording. Acceptance does not report transport state."""
    return call("command", action=action)


@mcp.tool()
def midi_list_parts(track_id: str, offset: Offset = 0, limit: Limit = 32) -> dict[str, object]:
    """List existing live MIDI parts on a MIDI/instrument track, ordered by position. 480 PPQ.
    Use part_id with midi_read_notes or midi_insert_notes. event_count includes non-note events.
    Refresh IDs after changing project, reloading the mod, moving or resizing the part."""
    return call("parts", **locals())


@mcp.tool()
def midi_read_notes(track_id: str, part_id: str, offset: Offset = 0, limit: Limit = 64) -> dict[str, object]:
    """Read notes directly from a Cubase part. Tick and duration use 480 PPQ, relative to the
    original part origin, including hidden notes in trimmed parts. Channels 1..16. No file access."""
    return call("notes", **locals())


class LiveNote(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, allow_inf_nan=False)
    tick: Annotated[float, Field(ge=0)]
    duration: Annotated[float, Field(ge=1)]
    pitch: midi.Byte
    velocity: Annotated[int, Field(ge=1, le=127)]
    channel: midi.Channel = 1


@mcp.tool()
def midi_insert_notes(track_id: str, part_id: str,
                      notes: Annotated[list[LiveNote], Field(min_length=1, max_length=64)]) -> dict[str, object]:
    """Insert notes IN PLACE in a live Cubase MIDI part, preserving existing events. No MIDI file.
    Stop playback, select only the target MIDI/instrument track and use midi_list_parts to find a
    simple unshared part. 480 ticks per quarter, tick 0 = part start. No overlap at same pitch/channel.
    Requires editing permission. Each batch is one undo command. Check midi_read_notes on failure."""
    return call("insert_notes", track_id=track_id, part_id=part_id,
                notes=[n.model_dump() for n in notes])


class NoteEvent(LiveNote):
    kind: Literal["note"]
    release_velocity: midi.Byte = 64


class ControlEvent(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, allow_inf_nan=False)
    kind: Literal["cc"]
    tick: Annotated[float, Field(ge=0)]
    control: midi.Byte
    value: midi.Byte
    channel: midi.Channel = 1


class BendEvent(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, allow_inf_nan=False)
    kind: Literal["bend"]
    tick: Annotated[float, Field(ge=0)]
    value: Annotated[int, Field(ge=-8192, le=8191)]
    channel: midi.Channel = 1


@mcp.tool()
def midi_read_events(track_id: str, part_id: str, offset: Offset = 0, limit: Limit = 64,
                     revision: str | None = None) -> dict[str, object]:
    """Read live notes (incl. release velocity), CC, pedal CC64 and signed pitch bends.
    Use midi_list_parts first. Pass returned revision when paging and editing. Index is valid only
    for this revision. 480 PPQ relative to part origin. Other event types are counted as 'other'."""
    return call("events", **locals())


@mcp.tool()
def midi_write_events(track_id: str, part_id: str, mode: Literal["append", "replace", "clear", "patch"],
                      events: Annotated[list[NoteEvent | ControlEvent | BendEvent], Field(max_length=2048)] | None = None,
                      revision: str | None = None, scope: Literal["note", "cc", "bend", "all"] | None = None,
                      channel: midi.Channel | None = None, control: midi.Byte | None = None,
                      start_tick: float | None = None, end_tick: float | None = None,
                      indices: Annotated[list[Offset], Field(max_length=2048)] | None = None,
                      preview: bool = True, confirm_remove: bool = False) -> dict[str, object]:
    """Edit an existing live MIDI part with one undo. Stop transport and select only its track.
    Preview by default. Commit with preview=false. For any removal also supply a fresh revision
    from midi_read_events and confirm_remove=true. append adds. replace/clear require scope and
    optionally channel, CC control or half-open [start_tick,end_tick) by onset. Unfiltered all
    removes EVERY event, including 'other'. patch deletes the specified indices and adds events.
    Notes, CC (64 sustain: 127 down, 0 up), bend (-8192..8191, zero center). Times in 480 PPQ.
    Do not send read-only index fields in events. Re-read before retrying an uncertain result."""
    if mode in ("append", "patch") and any(x is not None for x in (scope, channel, control, start_tick, end_tick)):
        raise ValueError("Filters apply only to replace and clear")
    if mode != "patch" and indices is not None:
        raise ValueError("Use patch for edits by event index")
    if mode != "append" and not revision:
        raise ValueError("Use midi_read_events to get the current revision first")
    return call("edit_events", track_id=track_id, part_id=part_id, mode=mode, revision=revision,
                scope=scope, channel=channel, control=control, start_tick=start_tick, end_tick=end_tick,
                indices=indices or [], preview=preview, confirm_remove=confirm_remove,
                events=[e.model_dump() for e in events or []])


AudioCommand = Literal[
    "open_editor", "open_lower_editor", "pitch_reference", "pitch_quantize", "pitch_bypass", "pitch_snap",
    "pitch_extract_midi", "pitch_reanalyze", "pitch_reset", "pitch_curve_reset", "warp_reset",
    "warp_bypass", "warp_from_hitpoints", "warp_quantize_toggle", "warp_copy", "warp_paste", "warp_tool",
]


@mcp.tool()
def vocal_list_events(track_id: str, offset: Offset = 0, limit: Limit = 32) -> dict[str, object]:
    """List direct audio events on an audio track. Event IDs expire after moves or project changes.
    Native positions are unconverted host values. No inference of a WAV filename or clip contents.
    For commands select just the intended track and event in Cubase and verify target=true."""
    return call("audio_events", **locals())


@mcp.tool()
def vocal_editor_command(track_id: str, event_id: str, action: AudioCommand,
                         confirm_current_selection: bool = False) -> dict[str, object]:
    """Check registration by default. With explicit confirmation run ONE Cubase command on the
    CURRENT EDITOR SELECTION, not an addressed VariAudio segment. Ensure focus and clip first.
    pitch_reference toggles MIDI reference display. pitch_quantize uses Cubase settings.
    warp_copy/paste use Cubase's marker clipboard. Toggle commands are not setters. Reanalysis,
    resets and paste may discard edits. Command acceptance does not prove the result.
    No automatic application of vocal_plan. Check the Sample Editor before repeating."""
    return call("audio_command", **locals())


@mcp.tool()
def vocal_sources(folder: Literal["exchange", "project"] = "exchange", offset: Offset = 0,
                  limit: Limit = 64) -> dict[str, object]:
    """List local audio for analysis. Exchange defaults to Documents/Cubays Vocals.
    Project uses saved project's Audio directory and requires host editing permission.
    These are original audio files, not rendered Cubase event edits or VariAudio data."""
    root = vocals.directory(folder, call)
    names = sorted(p.name for p in root.iterdir() if p.suffix.lower() in vocals.extensions
                   and p.is_file() and not p.is_symlink() and p.resolve().parent == root)
    return dict(directory=str(root), total=len(names), items=names[offset:offset+limit])


@mcp.tool()
def vocal_analyze(source: vocals.Audio, offset: Offset = 0, limit: Limit = 64) -> dict[str, object]:
    """Analyze a mono vocal window locally (up to 90 s). Return voiced regions with fractional
    MIDI pitch, seconds relative to window, periodicity confidence and pitch spread. Use a dry
    isolated voice, not a mix. No changes to Cubase. These are estimates, not native segments."""
    sound, segments = vocals.analyze(source, call)
    return dict(total=len(segments), duration=sound.duration, items=segments[offset:offset+limit])


@mcp.tool()
def vocal_plan(source: vocals.Audio, guide: vocals.Guide, offset: Offset = 0, limit: Limit = 64,
               render_preview: bool = False) -> dict[str, object]:
    """Suggest pitch and timing edits, 480 PPQ. Supply BPM and project start_tick of each audio
    window. Optional step tempo changes, one melody reference (audio, live MIDI part or MIDI file),
    backing MIDI parts or backing_audio stem, scale and chord pitch classes (C=0), grid_ticks.
    Targets are ideal, applied
    shift_cents/move_ms are strength-limited. Review flagged segments. render_preview writes a NEW
    independent mono Praat audition of the entire window to exchange. Does not modify Cubase."""
    sound, segments = vocals.analyze(source, call)
    rows = vocals.plan(segments, source, guide, call, sound.duration)
    result = dict(total=len(rows), items=rows[offset:offset+limit], ppq=480, project_modified=False,
                  review_count=sum(bool(r["review"]) for r in rows))
    if render_preview:
        result["preview_file"] = vocals.preview(sound, rows, call)
    return result


@mcp.tool()
def midi_edit_selection(track_id: str, action: Selection) -> dict[str, object]:
    """Edit Cubase's CURRENT editor selection. Select only the target MIDI track. Editor focus controls scope."""
    return call("selection", track_id=track_id, action=action)


@mcp.tool()
def midi_dialog(action: Literal["import", "export"]) -> dict[str, object]:
    """Open a Cubase MIDI file dialog. User chooses file/options. Acceptance does not confirm save or import."""
    return call("command", action="midi_" + action)


@mcp.tool()
def midi_snapshot(confirm_project_midi_write: bool) -> dict[str, object]:
    """Ask Cubase to write its MIDI file in the active project folder, then copy the changed SMF
    into the exchange folder for midi_read. This may replace Cubase's previous MIDI export.
    Requires explicit confirmation. Does not save the CPR. Export scope follows Cubase preferences."""
    if not confirm_project_midi_write:
        raise ValueError("Confirm the MIDI file write in the active project folder first")
    project = call("snapshot_prepare")
    root = Path(project["directory"])
    if not root.is_absolute() or root.drive.startswith("\\") or win32file.GetDriveType(root.anchor) != 3:
        raise ValueError("Only projects on a local fixed drive support automatic capture")

    def scan():
        result = {}
        for base in (root, root / "MIDI"):
            if not base.is_dir() or (base != root and base.resolve().parent != root.resolve()):
                continue
            for path in base.iterdir():
                if path.suffix.lower() not in (".mid", ".midi") or path.is_symlink() or not path.is_file():
                    continue
                stat = path.stat()
                result[path] = (stat.st_mtime_ns, stat.st_size)
        return result

    before = scan()
    call("snapshot_export", **project)
    deadline = time.monotonic() + 5
    last = {}
    while time.monotonic() < deadline:
        time.sleep(.15)
        changed = {p: s for p, s in scan().items() if before.get(p) != s}
        if len(changed) > 1:
            raise RuntimeError("Multiple MIDI files changed. Use midi_dialog to choose the export.")
        if changed and changed == last:
            path = next(iter(changed))
            try:
                with path.open("rb") as f:
                    data = f.read(midi.MAX_SIZE + 1)
            except PermissionError:
                continue
            if len(data) > midi.MAX_SIZE or not data.startswith(b"MThd"):
                raise ValueError("Expected a Standard MIDI File up to 8 MiB")
            name = "snapshot-" + uuid4().hex + ".mid"
            with midi.path_for(name).open("xb") as f:
                f.write(data)
            result = midi.read(name, 0, 0, 1)
            return dict(file=name, track_names=result["track_names"], ppq=result["ppq"])
        last = changed
    raise RuntimeError("No new SMF detected. Check Cubase's export settings or use midi_dialog.")


@mcp.tool()
def midi_files() -> dict[str, object]:
    """Show the local exchange folder and its MIDI filenames. These are files, not live project clips."""
    root = midi.folder()
    return dict(folder=str(root), files=sorted(p.name for p in root.iterdir()
                if p.is_file() and not p.is_symlink() and p.suffix.lower() in (".mid", ".midi")))


@mcp.tool()
def midi_read(file: str, track_index: Offset = 0, offset: Offset = 0,
              limit: Annotated[int, Field(ge=1, le=512)] = 100) -> dict[str, object]:
    """Read an exported SMF track. Use midi_read_notes for live Cubase notes. Notes and CCs are paged separately."""
    return midi.read(file, track_index, offset, limit)


@mcp.tool()
def midi_write(output: str, source: str | None = None, track_index: Offset = 0,
               track_name: Annotated[str, Field(max_length=100)] = "MIDI",
               ppq: Annotated[int, Field(ge=1, le=32767)] = 480,
               notes: Annotated[list[midi.Note], Field(max_length=8192)] | None = None,
               controls: Annotated[list[midi.Controller], Field(max_length=8192)] | None = None) -> dict[str, object]:
    """For in-place Cubase edits use midi_insert_notes. This tool creates a NEW .mid file. Each supplied list replaces
    that entire event type on one track. Omit to preserve, [] clears. Use all pages. No live project edits.
    track_name and ppq apply to new files. Channels 1..16. Use midi_dialog to import afterwards."""
    return midi.write(output, source, track_index, track_name, ppq, notes, controls)


if __name__ == "__main__":
    mcp.run(transport="stdio")
