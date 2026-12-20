"""End-to-end test with the MCP SDK client, the packaged DLL and a synthetic Cubays host."""
import asyncio
import json
import os
from pathlib import Path
import subprocess
import shutil
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
import server
import numpy as np
import soundfile as sf

HERE = Path(__file__).resolve().parent
BUILD = HERE.parents[1] / "build"


async def verify(edits, folder):
    args = [BUILD / "cubays_mcp_test_host.exe"]
    if edits:
        args.append("--edits")
    project = Path(folder) / "project"
    project.mkdir(exist_ok=True)
    host = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, cwd=project)
    try:
        def expect(message, command=None):
            if command:
                host.stdin.write(command)
                host.stdin.flush()
            assert host.stdout.readline().strip() == message, host.poll()

        expect(b"ready")
        pipe = server.PIPE + f"-test-{host.pid}"
        entry = (f"import sys; sys.path.insert(0, {str(HERE)!r}); import server; "
                 f"server.PIPE = {pipe!r}; server.mcp.run(transport='stdio')")
        params = StdioServerParameters(command=sys.executable, args=["-c", entry],
                                       env={**os.environ, "CUBAYS_MIDI_DIR": folder, "CUBAYS_VOCAL_DIR": folder})
        async with stdio_client(params) as (r, w), ClientSession(r, w) as client:
            await client.initialize()
            tools = (await client.list_tools()).tools
            assert len(tools) == 23

            async def call(tool, fail=False, **kw):
                result = await client.call_tool(tool, kw)
                assert bool(result.isError) == fail, (tool, result.content)
                return result.structuredContent

            status = await call("cubase_status")
            assert status["cubase"] == "test" and status["allow_edits"] == edits and status["daw_service"]
            tr = (await call("list_tracks"))["items"][0]
            assert tr["name"] == '钢琴 "1"' and tr["selected"] and tr["type"] == "instrument"
            tid = tr["track_id"]
            part = (await call("midi_list_parts", track_id=tid))["items"][0]
            assert part["ppq"] == 480 and part["duration"] == 1920 and part["event_count"] == 1
            clip = dict(track_id=tid, part_id=part["part_id"])
            assert (await call("midi_read_notes", **clip))["total"] == 0
            chord = [dict(tick=0, duration=120.5, pitch=p, velocity=v, channel=2)
                     for p, v in [(60, 1), (64, 64), (67, 127)]]
            for invalid in [[], chord * 2, [*chord, dict(chord[0], tick=1900)],
                            [dict(chord[0], velocity=0)], [dict(chord[0], channel=17)], chord * 22]:
                await call("midi_insert_notes", True, **clip, notes=invalid)
            await call("midi_insert_notes", True, track_id=tid, part_id="stale", notes=chord)
            if edits:
                for mode in (b"s", b"m", b"u"):
                    expect(b"changed", mode)
                    await call("midi_insert_notes", True, **clip, notes=chord)
                expect(b"changed", b"n")
                assert (await call("midi_read_notes", **clip))["total"] == 0
            result = await call("midi_insert_notes", not edits, **clip, notes=chord)
            if edits:
                assert result["verified"] and result["inserted"] == 3
                await call("midi_insert_notes", True, **clip, notes=chord)
                assert (await call("midi_read_notes", **clip, offset=1, limit=1))["items"] == chord[1:2]
            assert (await call("midi_read_notes", **clip))["items"] == (chord if edits else [])
            assert (await call("midi_list_parts", track_id=tid))["items"][0]["event_count"] == (4 if edits else 1)
            assert (await call("midi_files"))["files"] == []
            content = await call("midi_read_events", **clip)
            rev = content["revision"]
            assert content["items"][0]["kind"] == "bend" and content["items"][0]["value"] == 0
            pedal = [dict(kind="cc", tick=i * 240, control=64, value=v, channel=3) for i,v in enumerate([127, 0])]
            bends = [dict(kind="bend", tick=i * 120, value=v, channel=3) for i,v in enumerate([-8192, 8191, 0])]
            note = dict(kind="note", pitch=55, duration=235, tick=10, velocity=105, release_velocity=29, channel=3)
            items = pedal + bends + [note]
            write = dict(**clip, mode="append", events=items)
            plan = await call("midi_write_events", **write)
            assert plan["preview"] and plan["insert_count"] == 6 and not plan["verified"]
            assert (await call("midi_read_events", **clip))["revision"] == rev
            for bad in [dict(bends[0],value=8192), dict(note,release_velocity=-1), dict(pedal[0],control=128),
                        dict(pedal[0],value=128),dict(note,tick=1920),dict(note,kind="unknown")]:
                await call("midi_write_events", True, mode="append", events=[bad], **clip)
            await call("midi_write_events", True, mode="append", events=pedal*2, **clip)
            await call("midi_write_events", True, mode="clear", scope="all", revision=rev, preview=False, **clip)
            applied = await call("midi_write_events", not edits, preview=False, **write)
            if edits:
                assert applied["verified"] and applied["revision"] != rev
                await call("midi_read_events", True, revision=rev, **clip)
                await call("midi_write_events", True, mode="clear", scope="all", revision=rev,
                           confirm_remove=True, preview=False, **clip)
                read = await call("midi_read_events", **clip)
                assert [dict(e,index=i+4) for i,e in enumerate(items)] == read["items"][4:]
                assert read["items"][1]["release_velocity"] == 64
                async def change(mode, **kw):
                    rev = (await call("midi_read_events", **clip))["revision"]
                    return await call("midi_write_events", mode=mode, preview=False, revision=rev,
                                      confirm_remove=True, **kw, **clip)
                replaced = await change("replace", scope="cc", channel=3, control=64, events=[dict(pedal[0],value=100)])
                assert replaced["remove_count"] == 2 and replaced["result_count"] == 9
                cut = await change("clear", scope="bend", channel=3, start_tick=120, end_tick=240)
                assert cut["remove_count"] == 1
                read = await call("midi_read_events", **clip)
                idx = next(e["index"] for e in read["items"] if e.get("pitch")==55)
                await change("patch", indices=[idx], events=[dict(note,pitch=56)])
                assert (await call("midi_read_notes", **clip))["items"][-1]["pitch"] == 56
                await change("patch", indices=[0])
                empty = await change("clear", scope="all")
                assert empty["remove_count"] == 7 and (await call("midi_read_events", **clip))["total"] == 0
                curve = [dict(kind="cc", tick=i, control=11, value=i % 128) for i in range(400)]
                assert (await change("append",events=curve))["insert_count"] == 400
                assert (await call("midi_read_events", **clip,offset=390))["total"] == 400
                await change("clear",scope="all")
            expect(b"changed", b"a")
            audio = (await call("vocal_list_events", track_id=tid))["items"][0]
            assert audio["target"] and audio["native_length"] == 5
            editor = dict(track_id=tid,event_id=audio["event_id"])
            for action in ("warp_copy", "pitch_quantize"):
                query = await call("vocal_editor_command", **editor,action=action)
                assert query["registered"] and not query["executed"]
                response = await call("vocal_editor_command", not edits, **editor,action=action,
                                      confirm_current_selection=True)
                if edits:
                    assert response["command_accepted"] and not response["verified"]
            await call("vocal_editor_command", True, **editor, action="not_real")
            await call("vocal_editor_command", True, track_id=tid,event_id="old", action="warp_copy",
                       confirm_current_selection=True)
            assert not (await call("vocal_editor_command", **editor,action="warp_paste"))["registered"]
            await call("vocal_editor_command", True, **editor,action="warp_paste", confirm_current_selection=True)
            expect(b"changed", b"u")
            await call("vocal_editor_command", True, **editor,action="warp_copy",confirm_current_selection=True)
            expect(b"changed", b"n")
            expect(b"changed", b"a")
            project_audio = project / "Audio"
            project_audio.mkdir(exist_ok=True)
            source = dict(file="dry.wav")
            sf.write(Path(folder)/"dry.wav", .3*np.sin(np.arange(24000)*2*np.pi*445/24000),24000)
            assert "dry.wav" in (await call("vocal_sources"))["items"]
            await call("vocal_sources", not edits, folder="project")
            assert (await call("vocal_analyze",source=source))["total"] == 1
            plan = await call("vocal_plan",source=source,guide=dict(bpm=120,scale=[9]),render_preview=True)
            assert not plan["project_modified"] and (Path(folder)/plan["preview_file"]).is_file()
            await call("vocal_analyze",True,source=dict(file="../dry.wav"))
            slots = (await call("list_inserts", track_id=tid))["items"]
            assert len(slots) == 2 and slots[1]["insert_id"] is None
            target = dict(track_id=tid, slot=0, insert_id=slots[0]["insert_id"])
            page = await call("list_parameters", **target, limit=1)
            assert page["total"] == 2 and len(page["items"]) == 1 and page["items"][0]["normalized"] == .25
            await call("set_parameter", True, **target, index=1, param_id=101, normalized=.5)
            await call("set_parameter", True, **target, index=0, param_id=102, normalized=.5)
            await call("set_parameter", True, **target, index=0, param_id=100, normalized=2)
            await call("set_bypass", True, **dict(target, insert_id="stale"), bypassed=True)
            await call("transport", True, action="unknown")
            changed = await call("set_parameter", not edits, **target, index=0, param_id=100, normalized=.75)
            if edits:
                assert changed["normalized"] == .75
            await call("set_bypass", not edits, **target, bypassed=True)
            assert (await call("list_inserts", track_id=tid))["items"][0]["bypassed"] == edits
            await call("midi_edit_selection", not edits, track_id=tid, action="quantize")
            await call("transport", not edits, action="play")
            await call("transport", not edits, action="return_to_zero")
            await call("list_inserts", edits, track_id=tid)
            if edits:
                notes = [dict(tick=0, duration=120, channel=2, pitch=60, velocity=90, release_velocity=32)]
                cc = [dict(tick=42, control=1, value=96, channel=2)]
                await call("midi_write", output="test.mid", track_name="钢琴", notes=notes, controls=cc)
                assert (await call("midi_files"))["files"] == ["test.mid"]
                first = await call("midi_read", file="test.mid")
                assert first["track_names"] == ["钢琴"]
                assert first["notes"] == notes and first["controls"] == cc and first["ppq"] == 480
                shutil.copyfile(Path(folder) / "test.mid", project / "sample.mid")
                await call("midi_snapshot", True, confirm_project_midi_write=False)
                snap = await call("midi_snapshot", confirm_project_midi_write=True)
                assert (await call("midi_read", file=snap["file"]))["notes"] == notes
                notes[0]["pitch"] = 62
                await call("midi_write", output="edited.mid", source="test.mid", notes=notes)
                second = await call("midi_read", file="edited.mid")
                assert second["notes"] == notes and second["controls"] == cc
                await call("midi_write", True, output="test.mid", notes=[])
                await call("midi_write", True, output="../bad.mid", notes=notes)
                await call("midi_write", True, output="bad.mid", notes=[dict(notes[0], pitch=128)])
                await call("midi_read", True, file="C:\\other.mid")
                assert (await call("midi_read", file="test.mid")) == first

            instances = {status["instance_id"]}
            for _ in range(5):
                old = (await call("list_tracks"))["items"][0]["track_id"]
                fx = (await call("list_inserts", track_id=old))["items"][0]["insert_id"]
                expect(b"ready", b"r")
                new = (await call("list_tracks"))["items"][0]["track_id"]
                assert new != old
                await call("list_inserts", True, track_id=old)
                current = (await call("list_inserts", track_id=new))["items"][0]["insert_id"]
                assert current != fx
                await call("list_parameters", True, track_id=new, slot=0, insert_id=fx)
                instances.add((await call("cubase_status"))["instance_id"])

                expect(b"armed", b"q")
                status = await call("cubase_status")  # disconnected while queued, then reconnected
                expect(b"ready")
                assert status["allow_edits"] == edits and status["daw_service"]
                instances.add(status["instance_id"])
            assert len(instances) == 11
            refreshed = (await call("list_tracks"))["items"][0]["track_id"]
            await call("midi_list_parts", track_id=refreshed)
            await call("midi_read_notes", True, track_id=refreshed, part_id=clip["part_id"])
            if edits:
                with patch.object(server, "PIPE", pipe):
                    previous = server.call("snapshot_prepare")
                    expect(b"ready", b"r")
                    assert server.call("snapshot_prepare")["project"] != previous["project"]
                    try:
                        server.call("snapshot_export", **previous)
                    except RuntimeError as exc:
                        assert "Project changed" in str(exc)
                    else:
                        raise AssertionError("Export accepted an old project ID")
                expect(b"armed", b"q")
                result = await client.call_tool("transport", {"action": "play"})
                assert result.isError and "not retried" in result.content[0].text
                expect(b"ready")
                await call("cubase_status")
                # Drop a reply after the host has actually executed the command.
                with patch.object(server, "PIPE", pipe), \
                     patch.object(server.win32file, "WriteFile", wraps=server.win32file.WriteFile) as send, \
                     patch.object(server.win32file, "ReadFile", side_effect=server.pywintypes.error(
                         server.winerror.ERROR_BROKEN_PIPE, "ReadFile", "lost reply")):
                    try:
                        server.call("command", action="play")
                    except RuntimeError as exc:
                        assert "not retried" in str(exc)
                    else:
                        raise AssertionError("Lost reply reported as success")
                    assert send.call_count == 1
            print("PASS", "editing" if edits else "read-only", len(tools), "MCP tools, reload and reconnect")
    finally:
        host.communicate(input=b"exit", timeout=5)
        assert host.returncode == 0


if __name__ == "__main__":
    # A client may start the configured process with no inherited Windows
    # system variables. Check the real entry point, including its imports.
    request = dict(jsonrpc="2.0", id=1, method="initialize", params=dict(
        protocolVersion="2025-11-25", capabilities={}, clientInfo=dict(name="test", version="1")))
    env = {k: v for k, v in os.environ.items() if k.upper() not in ("SYSTEMROOT", "WINDIR")}
    response = subprocess.run([sys.executable, HERE / "server.py"], input=json.dumps(request) + "\n",
                              env=env, capture_output=True, timeout=15, text=True, check=True)
    assert json.loads(response.stdout)["result"]["serverInfo"]["name"] == "Cubays"
    with TemporaryDirectory(dir=BUILD) as temp:
        asyncio.run(verify(False, temp))
        asyncio.run(verify(True, temp))
