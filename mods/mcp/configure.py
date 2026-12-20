"""Render the MCP setup guide with this machine's absolute paths. No client settings are changed."""
import argparse
import json
import os
from pathlib import Path
import sys
from tempfile import NamedTemporaryFile

HERE = Path(__file__).resolve().parent
HINT_LIMIT = 2048  # kMaxHintBytes in the Cubays settings reader


def configurations(python, server):
    # NT accepts forward slashes. The same paths work in JSON and TOML without doubled separators.
    command, script = python.as_posix(), server.as_posix()
    entry = {"command": command, "args": [script]}
    toml = "\n".join(("[mcp_servers.cubays]",
                      "command = " + json.dumps(command, ensure_ascii=False),
                      "args = " + json.dumps([script], ensure_ascii=False)))
    client = json.dumps({"mcpServers": {"cubays": entry}}, ensure_ascii=False, indent=2)
    return {"cubays-mcp.toml": toml, "cubays-mcp.json": client}


def guide(config, output):
    toml, client = config["cubays-mcp.toml"], config["cubays-mcp.json"]
    text = {
        "zh": f"""MCP 配置教程  ·  向下滚动查看示例
本机环境已准备好。只读无需开启编辑。

1. 在客户端选择 stdio。下面两种配置任选一种，选中文本按 Ctrl+C，或打开此目录中的同名文件。
{output}

Codex  ·  cubays-mcp.toml
把下方三行加入 %USERPROFILE%\\.codex\\config.toml。已有同名段时只更新该段。

{toml}

其他客户端  ·  cubays-mcp.json
适用于支持 mcpServers 的客户端。已有服务器时只合并 cubays 条目，保留其他配置。

{client}

2. 保持 Cubase 运行，重启 MCP 客户端或重新连接。调用 cubase_status，确认 cubase 为 15.0.20.226、daw_service 为 true。打开工程后调用 list_tracks 查看轨道。

3. 需要控制走带、编辑 MIDI 或修改效果器时，开启上方开关并保存。同一 Windows 账号下的程序也能写入，可能记录自动化。

若离线，请先关闭本设置窗口，等工程加载完成再试。检查 Mods 中是否启用了 Cubays MCP，以及 command 和 args 的文件是否存在。""",
        "en": f"""MCP setup guide  ·  Scroll for examples
Local paths are ready. Reading requires no edit access.

1. Choose stdio in your client. Select one example below and press Ctrl+C, or open the corresponding file in this folder.
{output}

Codex  ·  cubays-mcp.toml
Add these three lines to %USERPROFILE%\\.codex\\config.toml. Update the existing section if present.

{toml}

Other clients  ·  cubays-mcp.json
For clients supporting mcpServers. Merge only the cubays entry if other servers are already configured.

{client}

2. Keep Cubase running and reconnect or restart your client. Call cubase_status and check for cubase 15.0.20.226 and daw_service true. Open a project and call list_tracks.

3. Enable editing above and save only for transport, MIDI edits or effects changes. Programs under your Windows account can then make changes and may write automation.

If offline, close this window and wait for the project to finish loading. Check Cubays MCP is enabled in Mods and both command and args point to existing files.""",
    }
    for lang, body in text.items():
        body = body.replace("\n", "\r\n")
        if len(body.encode("utf-8")) > HINT_LIMIT:
            # Never show a truncated or invalid configuration in the settings panel.
            start, end = body.index("Codex  ·"), body.index("2. ")
            body = body[:start] + body[end:]
            if len(body.encode("utf-8")) > HINT_LIMIT:
                raise ValueError("Choose a shorter configuration output path")
        text[lang] = body
    return text


def publish(path, content):
    if path.exists() and path.read_bytes() == content:
        return
    with NamedTemporaryFile(dir=path.parent, delete=False) as temp:
        temp.write(content)
    try:
        os.replace(temp.name, path)
    finally:
        Path(temp.name).unlink(missing_ok=True)


def configure(directory, python, output, configs_only=False):
    server = directory / "server.py"
    if not server.is_file() or not python.is_file():
        raise FileNotFoundError("Expected a Python executable and server.py")
    config = configurations(python, server)
    output.mkdir(parents=True, exist_ok=True)
    for filename, body in config.items():
        publish(output / filename, (body + "\n").encode("utf-8"))
    if configs_only:
        return
    path = directory / "mod.json"
    manifest = json.loads(path.read_text(encoding="utf-8"))
    if manifest.get("id") != "cubays-mcp":
        raise ValueError("Unexpected mod manifest")
    field = next(f for f in manifest["settings"] if f["key"] == "allowEdits")
    field["hint"] = guide(config, output)
    publish(path, (json.dumps(manifest, indent=2, ensure_ascii=False) + "\n").encode("utf-8"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--configs-only", action="store_true", help="Leave the portable manifest unchanged")
    args = parser.parse_args()
    output_dir = args.output or Path(os.environ["LOCALAPPDATA"]) / "Cubays" / "mcp-config"
    if not args.configs_only:
        # Confirm the interpreter used for this configuration can import the bridge.
        from server import mcp
    configure(HERE, Path(sys.executable).absolute(), output_dir.resolve(), args.configs_only)
    print(f"MCP configuration examples written to {output_dir}")
