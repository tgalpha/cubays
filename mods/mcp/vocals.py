"""Local monophonic analysis, reference alignment and an optional independent audition."""
from __future__ import annotations

from bisect import bisect_right
from pathlib import Path
from threading import RLock
from typing import Annotated, Literal
from uuid import uuid4
import os

import numpy as np
import parselmouth as pm
from parselmouth.praat import call as praat
from pydantic import BaseModel, ConfigDict, Field, model_validator
import soundfile as sf

import midi_files as midi

# Praat's selection and command interpreter are process global.
_lock = RLock()
extensions = {".wav", ".flac", ".aif", ".aiff"}
PC = Annotated[int, Field(ge=0, le=11)]
BPM = Annotated[float, Field(ge=10, le=500)]
Strength = Annotated[float, Field(ge=0, le=1)]


class Model(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False, strict=True)


class Audio(Model):
    file: str
    folder: Literal["exchange", "project"] = "exchange"
    offset_seconds: Annotated[float, Field(ge=0, le=86400)] = 0
    seconds: Annotated[float, Field(ge=.15, le=90)] = 30
    start_tick: float = Field(default=0, description="Project tick at the start of the requested audio window")


class Part(Model):
    track_id: str
    part_id: str


class Tempo(Model):
    tick: float
    bpm: BPM


class Harmony(Model):
    start_tick: float
    end_tick: float
    pitch_classes: Annotated[list[PC], Field(min_length=1, max_length=12)]

    @model_validator(mode="after")
    def check_range(self):
        if self.end_tick <= self.start_tick:
            raise ValueError("Empty chord range")
        return self


class Guide(Model):
    bpm: BPM
    changes: Annotated[list[Tempo], Field(max_length=256)] = Field(default_factory=list)
    audio: Audio | None = None
    melody: Part | None = None
    midi_file: str | None = None
    midi_track: Annotated[int, Field(ge=0)] = 0
    midi_start_tick: float = 0
    backing_audio: Audio | None = None
    backing: Annotated[list[Part], Field(max_length=8)] = Field(default_factory=list)
    scale: Annotated[list[PC], Field(max_length=12)] = Field(default_factory=list)
    chords: Annotated[list[Harmony], Field(max_length=512)] = Field(default_factory=list)
    grid_ticks: Annotated[int, Field(ge=1, le=7680)] | None = None
    timing_strength: Strength = .6
    pitch_strength: Strength = .8
    max_shift_cents: Annotated[float, Field(ge=0, le=1200)] = 200
    max_move_ms: Annotated[float, Field(ge=0, le=500)] = 100

    @model_validator(mode="after")
    def check_guide(self):
        if sum(x is not None for x in (self.audio, self.melody, self.midi_file)) > 1:
            raise ValueError("Choose a single principal melody reference")
        if any(x.tick >= y.tick for x, y in zip(self.changes, self.changes[1:])):
            raise ValueError("Tempo changes must have strictly increasing ticks")
        return self


class Clock:
    """Map project ticks to seconds relative to the source window. Step tempos only."""
    def __init__(self, g, origin):
        self.ticks = [c.tick for c in g.changes]
        self.rates = [bpm * 8 for bpm in [g.bpm] + [c.bpm for c in g.changes]]
        self.times = [0.] if self.ticks else []
        for i in range(1, len(self.ticks)):
            self.times.append(self.times[-1] + (self.ticks[i] - self.ticks[i-1]) / self.rates[i])
        self.zero = 0
        self.zero = self.seconds(origin)

    def seconds(self, tick):
        i = bisect_right(self.ticks, tick)
        j = max(i-1, 0)
        if not self.ticks:
            return tick / self.rates[0] - self.zero
        return self.times[j] + (tick - self.ticks[j]) / self.rates[i] - self.zero

    def tick(self, seconds):
        time = seconds + self.zero
        i = bisect_right(self.times, time)
        j = max(i-1, 0)
        if not self.times:
            return time * self.rates[0]
        return self.ticks[j] + (time - self.times[j]) * self.rates[i]


def directory(folder, call):
    if folder == "project":
        base = Path(call("audio_project")["directory"])
        if not base.is_absolute() or base.drive.startswith("\\\\"):
            raise ValueError("Expected a saved project on a local drive")
        root = base / "Audio"
        if not root.is_dir() or root.resolve().parent != base.resolve():
            raise ValueError("No local project Audio directory")
    else:
        root = Path(os.environ.get("CUBAYS_VOCAL_DIR") or Path.home() / "Documents" / "Cubays Vocals")
        if not root.is_absolute() or root.drive.startswith("\\\\"):
            raise ValueError("Use a local audio exchange folder")
        root.mkdir(exist_ok=True, parents=True)
    return root.resolve()


def source_path(src, call):
    root = directory(src.folder, call)
    name = src.file
    if Path(name).suffix.lower() not in extensions or any(x in name for x in ':<>"/\\|?*') or Path(name).is_reserved():
        raise ValueError("Expected a WAV, AIFF or FLAC filename without a directory")
    path = root / name
    if path.is_symlink() or path.resolve().parent != root or not path.is_file():
        raise ValueError("Unavailable audio source")
    return path


def window(src, call):
    path = source_path(src, call)
    with sf.SoundFile(path) as f:
        sr = f.samplerate
        if not 8000 <= sr <= 192000 or f.channels not in (1, 2):
            raise ValueError("Expected one or two channels, 8 to 192 kHz")
        first = int(round(sr * src.offset_seconds))
        if first >= f.frames:
            raise ValueError("Audio window starts after EOF")
        f.seek(first)
        samples = f.read(round(sr * src.seconds), dtype="float32", always_2d=True).mean(axis=1)
    if len(samples) < sr * .15 or not np.isfinite(samples).all():
        raise ValueError("Invalid or very short audio")
    # No source files are changed. Downmix only the bounded analysis window.
    return samples, sr


def accompaniment(src, call):
    """Coarse beat cues and pitch classes from an aligned instrumental stem."""
    samples, sr = window(src, call)
    # Sample one 120 ms spectrum every 40 ms. Aggregate local peaks into
    # chroma rather than treating a polyphonic backing as a single voice.
    width, hop = int(.12 * sr), int(.04 * sr)
    bins = np.fft.rfftfreq(width, 1 / sr)
    usable = np.flatnonzero((bins >= 85) & (bins < 1400))
    classes = np.rint(69 + 12*np.log2(bins[usable]/440)).astype(int) % 12
    taper = np.hanning(width)
    prev = np.zeros(len(usable))
    contexts, flux = [], []
    for pos in range(0, len(samples)-width+1, hop):
        spectrum = np.abs(np.fft.rfft(samples[pos:pos+width]*taper))
        band = spectrum[usable]
        flux.append(float(np.maximum(band-prev,0).sum()))
        prev = band
        peaks = (band > spectrum[usable-1]) & (band > spectrum[usable+1])
        chroma = np.bincount(classes, weights=band*peaks, minlength=12)
        contexts.append({int(k) for k in np.argsort(chroma)[-3:]
                         if chroma[k] > max(.001*width, .25*chroma.max())})
    threshold = max(.001*width, float(np.median(flux))*2, max(flux)*.15)
    attacks = [i*hop/sr+width/(2*sr) for i in range(1,len(flux)-1)
               if flux[i] >= threshold and flux[i-1] < flux[i] >= flux[i+1]]
    return contexts, attacks


def analyze(src, call):
    samples, sr = window(src, call)
    with _lock:
        sound = pm.Sound(samples, sr)
        pitch = sound.to_pitch_ac(time_step=.01, pitch_floor=70, pitch_ceiling=1000)
        times = pitch.xs()
        hz = pitch.selected_array["frequency"]
        strength = pitch.selected_array["strength"]
    ids = np.flatnonzero((hz > 0) & (strength >= .5))
    pitches = 69 + 12 * np.log2(hz[ids] / 440)
    segments = []
    start = 0
    for i in range(1, len(ids)+1):
        # Require a sustained change to avoid splitting every vibrato cycle.
        boundary = i == len(ids) or ids[i] - ids[i-1] > 3
        if not boundary and i - start >= 5 and i + 3 <= len(ids):
            boundary = abs(np.median(pitches[max(start,i-8):i]) - np.median(pitches[i:i+3])) >= .86
        if not boundary:
            continue
        if i - start >= 5:
            group = ids[start:i]
            mid = float(np.median(pitches[start:i]))
            segments.append(dict(start_s=round(float(times[group[0]])-.005, 5),
                                 end_s=round(float(times[group[-1]])+.005, 5),
                                 midi=round(mid, 4), confidence=round(float(np.mean(strength[group])), 3),
                                 spread_cents=round(float(np.std(pitches[start:i])) * 100, 1)))
        start = i
    return sound, segments


def read_part(part, call):
    target = part.model_dump()
    offset = 0
    while True:
        page = call("parts", track_id=part.track_id, offset=offset, limit=64)
        found = next((p for p in page["items"] if p["part_id"] == part.part_id), None)
        if found:
            break
        offset += len(page["items"])
        if offset >= page["total"] or not page["items"]:
            raise ValueError("Stale reference part ID")
    if found["offset"] != 0:
        raise ValueError("Use an untrimmed reference part")
    notes = []
    revision = None
    for offset in range(0, 4096, 64):
        page = call("events", **target, offset=offset, limit=64, revision=revision)
        revision = page["revision"]
        notes.extend((found["start_tick"] + e["tick"], e["duration"], e["pitch"])
                     for e in page["items"] if e["kind"] == "note")
        if offset + len(page["items"]) >= page["total"]:
            return notes
    raise ValueError("Use a shorter reference part (4096 events maximum)")


def reference(g, call):
    if g.audio:
        _, ref = analyze(g.audio, call)
        clock = Clock(g, g.audio.start_tick)
        return [(clock.tick(x["start_s"]), clock.tick(x["end_s"]) - clock.tick(x["start_s"]),
                 x["midi"]) for x in ref if x["confidence"] >= .65]
    if g.melody:
        return sorted(read_part(g.melody, call))
    if g.midi_file:
        data = midi.load(g.midi_file)
        if not 0 < data.ticks_per_beat or g.midi_track >= len(data.tracks):
            raise ValueError("Invalid MIDI reference or track index")
        ratio = 480 / data.ticks_per_beat
        notes = []
        for i in range(0, 4096, 512):
            page = midi.read(g.midi_file, g.midi_track, i, 512)
            notes.extend((n["tick"] * ratio + g.midi_start_tick, n["duration"] * ratio, n["pitch"])
                         for n in page["notes"])
            if len(page["notes"]) < 512:
                return sorted(notes)
        raise ValueError("Use a shorter MIDI reference")
    return []


def align(measured, ref, clock):
    """Monotone matching with gaps for breaths, ornaments and missing guide notes."""
    if not ref or not measured:
        return {}
    if len(ref) * len(measured) > 600000:
        raise ValueError("Shorten the analysis window or reference")
    cost = np.zeros((len(measured)+1, len(ref)+1))
    cost[:, 0] = np.arange(len(measured)+1)
    cost[0, :] = np.arange(len(ref)+1)
    path = np.zeros_like(cost, dtype=np.int8)
    for i, seg in enumerate(measured, 1):
        for j, (tick, _, pitch) in enumerate(ref, 1):
            dt = abs(clock.seconds(tick) - seg["start_s"])
            dp = abs(pitch - seg["midi"])
            choices = [cost[i-1,j-1] + dt / .19 + min(dp / 6, 1.25), cost[i-1,j]+1, cost[i,j-1]+1]
            cost[i,j] = min(choices)
            path[i,j] = choices.index(cost[i,j])
    i, j = len(measured), len(ref)
    matches = {}
    while i and j:
        step = path[i,j]
        if step == 0:
            matches[i-1] = ref[j-1]
        i -= int(step != 2)
        j -= int(step != 1)
    return matches


def plan(segments, source, guide, call, duration):
    g = guide
    clock = Clock(g, source.start_tick)
    ref = [n for n in reference(g, call) if -.5 <= clock.seconds(n[0]) <= duration+.5]
    if (g.melody or g.midi_file or g.audio) and not ref:
        raise ValueError("No melody notes in this window. Check the project tick alignment")
    matches = align(segments, ref, clock)
    backing = [n for part in g.backing for n in read_part(part, call)
               if n[0]+n[1] >= source.start_tick and n[0] <= clock.tick(duration)]
    starts = sorted(set(n[0] for n in backing))
    if g.backing_audio:
        contexts, attacks = accompaniment(g.backing_audio, call)
        stem_clock = Clock(g, g.backing_audio.start_tick)
        starts = sorted(starts + [stem_clock.tick(t) for t in attacks])
    rows = []
    prev_source = prev_target = 0.
    for i, s in enumerate(segments):
        x, pitch = s["start_s"], s["midi"]
        tick = clock.tick(x)
        reasons = []
        if i in matches:
            target_tick, _, target = matches[i]
            basis = "audio" if g.audio else "midi"
        else:
            if ref:
                reasons.append("unmatched_reference")
            chord = {pc for c in g.chords if c.start_tick <= tick < c.end_tick for pc in c.pitch_classes}
            active = {n[2] % 12 for n in backing if n[0]-24 <= tick < n[0]+n[1]}
            if g.backing_audio:
                # Sample harmony just inside the voiced region; an attack
                # can precede the sustained pitched portion of an instrument.
                probe = min(.12, (s["end_s"] - x) / 2)
                frame = round((stem_clock.seconds(tick) + probe - .06) / .04)
                if 0 <= frame < len(contexts):
                    active.update(contexts[frame])

            def penalty(p):
                return (abs(p - pitch) + (.7 if g.scale and p % 12 not in g.scale else 0)
                        + (.85 if chord and p % 12 not in chord else 0)
                        + (.35 if active and p % 12 not in active else 0))
            candidates = sorted(range(max(0, int(pitch)-3), min(128, int(pitch)+5)), key=penalty)
            target = candidates[0]
            if penalty(candidates[1]) - penalty(target) < .15:
                reasons.append("ambiguous_pitch")
            basis = "harmony" if chord or active or g.scale else "chromatic"
            target_tick = round(tick/g.grid_ticks)*g.grid_ticks if g.grid_ticks else tick
            if starts:
                pos = bisect_right(starts, tick)
                beat = min(starts[max(0,pos-1):pos+1], key=lambda t: abs(t-tick))
                if abs(clock.seconds(beat) - x) <= g.max_move_ms / 1000:
                    target_tick = beat
        shift = (target - pitch) * 100
        move = clock.seconds(target_tick) - x
        if s["confidence"] < .72 or s["spread_cents"] > 65:
            reasons.append("unstable_voice")
        if abs(shift) > g.max_shift_cents + .001:
            reasons.append("large_pitch_change")
        if abs(move) > g.max_move_ms / 1000 + 1e-6:
            reasons.append("large_time_change")
        # Leave uncertain segments alone in the audition. Bound the local
        # stretch and reserve room on each side of the next onset.
        y = x + (move * g.timing_strength if not reasons else 0)
        next_x = segments[i+1]["start_s"] if i+1 < len(segments) else duration
        if not (.5*(x-prev_source) <= y-prev_target <= 1.5*(x-prev_source) and
                abs(y-x) <= .4*(next_x-x)):
            reasons.append("unsafe_stretch")
            y = x
        rows.append(dict(**s, source_end_tick=round(clock.tick(s["end_s"]), 3),
                         source_tick=round(tick, 3), target_tick=round(target_tick, 3),
                         target_midi=round(target, 4), basis=basis, review=reasons,
                         shift_cents=round(shift*g.pitch_strength, 3) if not reasons else 0.,
                         move_ms=round((y-x)*1000, 3)))
        prev_source, prev_target = x, y
    return rows


def preview(sound, rows, call):
    """A separate Praat PSOLA audition. No Cubase events or source files are written."""
    if not any(r["shift_cents"] or r["move_ms"] for r in rows):
        raise ValueError("No confident corrections to audition")
    with _lock:
        m = praat(sound, "To Manipulation", .01, 70, 1000)
        pitch = praat(m, "Extract pitch tier")
        duration = praat(m, "Extract duration tier")
        anchors = [(0., 0.)]
        for row in rows:
            x = row["start_s"]
            if row["shift_cents"]:
                praat(pitch, "Multiply frequencies", x, row["end_s"] - 1e-6,
                      2 ** (row["shift_cents"] / 1200))
            anchors.append((x, x + row["move_ms"]/1000))
        anchors.append((sound.duration, sound.duration))
        for (x1, y1), (x2, y2) in zip(anchors, anchors[1:]):
            if x2 <= x1 or y2 <= y1:
                raise ValueError("Non-monotone warp anchors")
            ratio = (y2-y1)/(x2-x1)
            edge = min(.001, (x2-x1)/4)
            for x in (x1 + edge, x2 - edge):
                praat(duration, "Add point", x, ratio)
        praat([pitch, m], "Replace pitch tier")
        praat([duration, m], "Replace duration tier")
        result = praat(m, "Get resynthesis (overlap-add)")
        samples = result.values[0].copy()
    if not np.isfinite(samples).all():
        raise ValueError("Invalid preview")
    samples /= max(1., float(np.max(np.abs(samples))) / .98)
    path = directory("exchange", call) / ("preview-" + uuid4().hex + ".wav")
    with path.open("xb") as f:
        sf.write(f, samples, int(sound.sampling_frequency), format="WAV", subtype="PCM_24")
    return path.name
