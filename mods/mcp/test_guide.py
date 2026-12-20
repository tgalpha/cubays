"""Check what the settings dialog will read. No Cubase connection is needed."""
import json
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory
import tomllib
import unittest

from configure import configure, configurations, guide, HERE, HINT_LIMIT


class GuideTest(unittest.TestCase):
    def test_installed_examples(self):
        with TemporaryDirectory() as temp:
            directory = Path(temp) / "本机 MCP"
            directory.mkdir()
            for file in ("mod.json", "server.py"):
                shutil.copyfile(HERE / file, directory / file)
            path = directory / "mod.json"
            output = directory / "output"
            python = Path(sys.executable)
            before = path.read_bytes()
            configure(directory, python, output, configs_only=True)
            self.assertEqual(path.read_bytes(), before)
            configure(directory, python, output)
            after = path.read_bytes()
            configure(directory, python, output)
            self.assertEqual(path.read_bytes(), after)
            manifest = json.loads(after)
            original = json.loads(before)
            hints = manifest["settings"][0].pop("hint")
            portable = original["settings"][0].pop("hint")
            self.assertEqual(manifest, original)
            toml_text = (output / "cubays-mcp.toml").read_text(encoding="utf-8").strip()
            json_text = (output / "cubays-mcp.json").read_text(encoding="utf-8").strip()
            client = tomllib.loads(toml_text)["mcp_servers"]["cubays"]
            self.assertEqual(client, json.loads(json_text)["mcpServers"]["cubays"])
            self.assertEqual(Path(client["command"]), python)
            self.assertEqual(Path(client["args"][0]), directory / "server.py")
            for lang in ("zh", "en"):
                self.assertLessEqual(len(portable[lang].encode()), HINT_LIMIT)
                self.assertIn("configure.py", portable[lang])
                self.assertLessEqual(len(hints[lang].encode()), HINT_LIMIT)
                self.assertIn("cubase_status", hints[lang])
                self.assertIn("list_tracks", hints[lang])
                self.assertIn(toml_text, hints[lang].replace("\r\n", "\n"))
                self.assertIn(json_text, hints[lang].replace("\r\n", "\n"))

    def test_long_paths(self):
        base = Path("长目录" * 100)
        for hint in guide(configurations(base / "python.exe", base / "server.py"), HERE).values():
            self.assertLessEqual(len(hint.encode()), HINT_LIMIT)
            self.assertNotIn("[mcp_servers.cubays]", hint)
            self.assertIn("cubase_status", hint)


if __name__ == "__main__":
    unittest.main()
