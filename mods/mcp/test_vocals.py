"""Synthetic audio and references only. The user's DAW and files are never opened."""
import os
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import mido
import numpy as np
import soundfile as sf

import vocals as v


class TestVocal(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        context = patch.dict(os.environ, CUBAYS_VOCAL_DIR=temp.name, CUBAYS_MIDI_DIR=temp.name)
        context.start()
        self.addCleanup(context.stop)
        self.source = v.Audio(file="vocal.wav", start_tick=1920)
        self.make_tone("vocal.wav", 69.4)
        self.make_tone("guide.wav", 69, .15)

    def make_tone(self, name, pitch, lead=.10):
        rate = 24000
        hz = 440 * 2 ** ((pitch - 69)/12)
        samples = np.concatenate([np.zeros(round(rate*lead)), .5*np.sin(np.arange(12000)*hz*2*np.pi/rate),
                                  np.zeros(4800)])
        sf.write(self.root/name, samples, rate)

    def test_analysis_preview(self):
        original = (self.root/"vocal.wav").read_bytes()
        snd, rows = v.analyze(self.source, None)
        self.assertEqual(len(rows), 1)
        self.assertAlmostEqual(rows[0]["midi"], 69.4, delta=.05)
        guide = v.Guide(bpm=120., audio=v.Audio(file="guide.wav", start_tick=1920))
        result = v.plan(rows, self.source, guide, None, snd.duration)
        self.assertEqual(result[0]["basis"], "audio")
        self.assertAlmostEqual(result[0]["shift_cents"], -32, delta=2)
        self.assertAlmostEqual(result[0]["move_ms"], 30, delta=7)
        name = v.preview(snd, result, None)
        _, new = v.analyze(v.Audio(file=name), None)
        self.assertAlmostEqual(new[0]["midi"], 69.08, delta=.09)
        self.assertGreater(new[0]["start_s"], rows[0]["start_s"])
        self.assertEqual(original, (self.root/"vocal.wav").read_bytes())

    def test_scale_chord_grid_and_review(self):
        snd, rows = v.analyze(self.source, None)
        g = v.Guide(bpm=120, scale=[0,2,4,5,7,9,11], grid_ticks=120,
                    chords=[v.Harmony(start_tick=1920,end_tick=2400,pitch_classes=[2,5,9])])
        r = v.plan(rows, self.source, g, None, snd.duration)[0]
        self.assertEqual((r["basis"],r["target_midi"],r["target_tick"]), ("harmony",69,2040))
        g.max_shift_cents = 12
        r = v.plan(rows, self.source, g, None, snd.duration)[0]
        self.assertIn("large_pitch_change", r["review"])
        self.assertEqual(r["shift_cents"], 0)

    def test_live_and_file_midi(self):
        snd, rows = v.analyze(self.source, None)
        def read(op, **kw):
            if op == "parts":
                return dict(items=[dict(part_id="p", offset=0, start_tick=1920)], total=1)
            return dict(revision="v",total=1,items=[dict(kind="note",tick=100,duration=300,pitch=69)])
        part = v.Part(track_id="t", part_id="p")
        g = v.Guide(bpm=120, melody=part)
        r = v.plan(rows, self.source, g, read, snd.duration)[0]
        self.assertEqual((r["basis"],r["target_tick"]), ("midi",2020))
        g = v.Guide(bpm=120, backing=[part])
        r = v.plan(rows,self.source,g,read,snd.duration)[0]
        self.assertEqual((r["basis"],r["target_tick"]), ("harmony",2020))
        m = mido.MidiFile(ticks_per_beat=960)
        t = m.add_track()
        t.append(mido.Message("note_on", note=69, time=200))
        t.append(mido.Message("note_off", note=69, time=600))
        m.save(self.root/"melody.mid")
        g = v.Guide(bpm=120, midi_file="melody.mid",midi_start_tick=1920)
        self.assertEqual(v.reference(g,None), [(2020.,300.,69)])

    def test_instrument_stem(self):
        stem = v.Audio(file="guide.wav",start_tick=1920)
        contexts, attacks = v.accompaniment(stem, None)
        self.assertIn(9, contexts[6])
        self.assertTrue(any(.08 < a < .25 for a in attacks))
        snd, rows = v.analyze(self.source, None)
        result = v.plan(rows,self.source,v.Guide(bpm=120,backing_audio=stem),None,snd.duration)
        self.assertEqual(result[0]["basis"],"harmony")

    def test_clock_and_invalid_paths(self):
        clock = v.Clock(v.Guide(bpm=120,changes=[v.Tempo(tick=960,bpm=60)]),480)
        self.assertAlmostEqual(clock.seconds(1440),1.5)
        for t in [-200.,0.,480.,960.,1440.]:
            self.assertAlmostEqual(clock.tick(clock.seconds(t)),t)
        for bad in ("../vocal.wav", "NUL.wav", "vocal.wav:x", "missing.flac"):
            with self.assertRaises(ValueError):
                v.source_path(v.Audio(file=bad),None)
        sf.write(self.root/"silence.wav",np.zeros(8000),16000)
        self.assertEqual(v.analyze(v.Audio(file="silence.wav"),None)[1],[])


if __name__ == "__main__":
    unittest.main()
