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

mcp = FastMCP("Cubays")
PIPE = r"\\.\pipe\cubays-mcp-v1"
ticks = ctypes.windll.kernel32.GetTickCount64
ticks.restype = ctypes.c_ulonglong
Offset = Annotated[int, Field(ge=0)]
Limit = Annotated[int, Field(ge=1, le=64)]
Transport = Literal["play", "stop", "record", "toggle_cycle", "return_to_zero", "previous_bar",
                    "next_bar", "left_locator", "right_locator"]
Selection = Literal["quantize", "quantize_lengths", "transpose_up", "transpose_down", "legato", "fixed_lengths"]


_READS = {"status", "tracks", "inserts", "parameters", "snapshot_prepare", "parts", "notes"}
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
    if len(request) > 8192:
        raise ValueError("Request too large")
    win32file.WriteFile(pipe, request)
    dialogs = op == "snapshot_export" or args.get("action") in ("midi_import", "midi_export")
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
