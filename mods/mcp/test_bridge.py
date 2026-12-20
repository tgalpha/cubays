"""End-to-end test with the MCP SDK client, the packaged DLL and a synthetic Cubays host."""
import asyncio
import json
import os
from pathlib import Path
import subprocess
import shutil
import sys
from tempfile import TemporaryDirectory

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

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
        assert host.stdout.readline().strip() == b"ready", "Close the real bridge before running this test"
        params = StdioServerParameters(command=sys.executable, args=[str(HERE / "server.py")],
                                       env={**os.environ, "CUBAYS_MIDI_DIR": folder})
        async with stdio_client(params) as (r, w), ClientSession(r, w) as client:
            await client.initialize()
            tools = (await client.list_tools()).tools
            assert len(tools) == 13

            async def call(tool, fail=False, **kw):
                result = await client.call_tool(tool, kw)
                assert bool(result.isError) == fail, (tool, result.content)
                return result.structuredContent

            status = await call("cubase_status")
            assert status["cubase"] == "test" and status["allow_edits"] == edits and status["daw_service"]
            tr = (await call("list_tracks"))["items"][0]
            assert tr["name"] == '钢琴 "1"' and tr["selected"] and tr["type"] == "instrument"
            tid = tr["track_id"]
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
            print("PASS", "editing" if edits else "read-only", len(tools), "MCP tools")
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
