"""Standard MIDI files in a dedicated exchange folder. Never edit a project or overwrite a source."""
from __future__ import annotations

from collections import defaultdict, deque
from io import BytesIO
import os
from pathlib import Path
from typing import Annotated

import mido
from pydantic import BaseModel, ConfigDict, Field

Tick = Annotated[int, Field(ge=0, le=0x0FFFFFFF)]
Byte = Annotated[int, Field(ge=0, le=127)]
Channel = Annotated[int, Field(ge=1, le=16)]
MAX_SIZE = 8 * 1024 * 1024


class Note(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True)
    tick: Tick
    duration: Annotated[int, Field(ge=1, le=0x0FFFFFFF)]
    pitch: Byte
    velocity: Annotated[int, Field(ge=1, le=127)]
    channel: Channel = 1
    release_velocity: Byte = 0


class Controller(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True)
    tick: Tick
    control: Byte
    value: Byte
    channel: Channel = 1


def folder() -> Path:
    base = os.environ.get("CUBAYS_MIDI_DIR") or Path(os.environ["USERPROFILE"]) / "Documents" / "Cubays MIDI"
    root = Path(base).resolve()
    root.mkdir(parents=True, exist_ok=True)
    return root


def path_for(name: str) -> Path:
    root = folder()
    if (not name.lower().endswith((".mid", ".midi")) or len(name) > 160 or
            any(c in '<>:"/\\|?*' or ord(c) < 32 for c in name) or Path(name).is_reserved()):
        raise ValueError("Expected a MIDI filename without a directory")
    path = root / name
    if path.is_symlink() or path.resolve().parent != root:
        raise ValueError("Links outside the MIDI exchange folder are not allowed")
    return path


def load(name: str) -> mido.MidiFile:
    with path_for(name).open("rb") as f:
        data = f.read(MAX_SIZE + 1)
    if len(data) > MAX_SIZE or not data.startswith(b"MThd\x00\x00\x00\x06"):
        raise ValueError("Expected a Standard MIDI File up to 8 MiB")
    # New files use UTF-8. Fall back to a reversible byte mapping for
    # older SMFs whose text encoding was not declared.
    try:
        midi = mido.MidiFile(file=BytesIO(data), charset="utf-8")
    except UnicodeDecodeError:
        midi = mido.MidiFile(file=BytesIO(data), charset="latin1")
    if midi.ticks_per_beat <= 0 or midi.type not in (0, 1):
        raise ValueError("Only type 0/1 files with metrical timing are supported")
    return midi


def events(track):
    tick = 0
    for msg in track:
        tick += msg.time
        yield tick, msg


def read(name, track_index, offset, limit):
    midi = load(name)
    if not 0 <= track_index < len(midi.tracks):
        raise ValueError("Unknown track index")
    active = defaultdict(deque)
    notes, controls, unmatched = [], [], 0
    for tick, msg in events(midi.tracks[track_index]):
        if msg.type == "control_change":
            controls.append(dict(tick=tick, channel=msg.channel + 1, control=msg.control, value=msg.value))
        elif msg.type in ("note_on", "note_off"):
            queue = active[msg.channel, msg.note]
            if msg.type == "note_on" and msg.velocity:
                queue.append((tick, msg.velocity))
            elif queue:
                start, velocity = queue.popleft()
                notes.append(dict(tick=start, duration=tick - start, pitch=msg.note, velocity=velocity,
                                  channel=msg.channel + 1, release_velocity=msg.velocity))
            else:
                unmatched += 1
    notes.sort(key=lambda n: n["tick"])
    return dict(file=name, ppq=midi.ticks_per_beat, track_index=track_index,
                track_names=[t.name for t in midi.tracks], note_count=len(notes), cc_count=len(controls),
                unpaired=unmatched + sum(map(len, active.values())), offset=offset,
                notes=notes[offset:offset + limit], controls=controls[offset:offset + limit])


def write(output, source, track_index, track_name, ppq, notes, controls):
    if notes is None and controls is None:
        raise ValueError("Provide notes or controls")
    if source:
        midi = load(source)
    else:
        midi = mido.MidiFile(type=1, ticks_per_beat=ppq, charset="utf-8")
        midi.add_track(track_name)
    if not 0 <= track_index < len(midi.tracks):
        raise ValueError("Unknown track index")
    track = midi.tracks[track_index]
    timeline, end = [], 0
    for tick, msg in events(track):
        end = tick
        if msg.type == "end_of_track":
            continue
        if notes is not None and msg.type in ("note_on", "note_off"):
            continue
        if controls is not None and msg.type == "control_change":
            continue
        timeline.append((tick, msg))
    for cc in controls or []:
        timeline.append((cc.tick, mido.Message("control_change", control=cc.control,
                                               value=cc.value, channel=cc.channel - 1)))
    last_end = {}
    for n in sorted(notes or [], key=lambda item: item.tick):
        key = n.channel, n.pitch
        stop = n.tick + n.duration
        if stop > 0x0FFFFFFF or last_end.get(key, 0) > n.tick:
            raise ValueError("Note end out of range or overlapping notes on the same pitch/channel")
        last_end[key] = stop
        timeline.append((n.tick, mido.Message("note_on", note=n.pitch, velocity=n.velocity, channel=n.channel - 1)))
        timeline.append((stop, mido.Message("note_off", note=n.pitch, velocity=n.release_velocity, channel=n.channel - 1)))
    track.clear()
    previous = 0
    for tick, msg in sorted(timeline, key=lambda pair: pair[0]):
        track.append(msg.copy(time=tick - previous))
        previous = tick
    track.append(mido.MetaMessage("end_of_track", time=max(0, end - previous)))
    buf = BytesIO()
    midi.save(file=buf)
    if buf.tell() > MAX_SIZE:
        raise ValueError("Output too large")
    path = path_for(output)
    with path.open("xb") as f:
        f.write(buf.getvalue())
    return dict(created=output, folder=str(path.parent), track_index=track_index,
                ppq=midi.ticks_per_beat, imported_into_cubase=False)
