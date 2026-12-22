import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("component", ROOT / "scripts/component.py")
component = importlib.util.module_from_spec(spec)
spec.loader.exec_module(component)


def commits(message):
    with tempfile.NamedTemporaryFile("w", suffix=".txt") as file:
        file.write(message)
        file.flush()
        return subprocess.run([ROOT / "scripts/commits.sh", "--message", file.name], capture_output=True).returncode


class Component(unittest.TestCase):
    def fill(self, folder, windows_build="a" * 16):
        for system, build in (("linux", "a" * 16), ("windows", windows_build)):
            (folder / f"build-id-{system}").write_text(build)
            (folder / f"minimum-obs-{system}").write_text("32.0.0")
        (folder / "streamerz-obs-linux-x86_64.so").write_bytes(b"\x7fELF" + bytes(20_000))
        (folder / "streamerz-obs-windows-x86_64.dll").write_bytes(b"MZ" + bytes(20_000))

    def test_describes_both_files(self):
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            self.fill(folder)
            made = component.component(folder, "1.2.3")
            self.assertEqual((made["id"], made["version"], made["build"]), ("obs-module", "1.2.3", "a" * 16))
            self.assertEqual({f["os"] for f in made["files"]}, {"linux", "windows"})
            self.assertTrue(all(len(f["sha256"]) == 64 for f in made["files"]))
            json.dumps(made)

    def test_refuses_different_builds_and_other_files(self):
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            self.fill(folder, windows_build="b" * 16)
            with self.assertRaises(SystemExit):
                component.component(folder, "1.2.3")
            self.fill(folder)
            (folder / "streamerz-obs-linux-x86_64.so").write_bytes(b"<html>" + bytes(20_000))
            with self.assertRaises(SystemExit):
                component.component(folder, "1.2.3")


class Release(unittest.TestCase):
    def test_commit_rule(self):
        self.assertEqual(commits("feat(links): write Aitum's own link\n"), 0)
        self.assertEqual(commits("fix!: drop the old request\n# comment\n"), 0)
        for bad in ("update stuff\n", "feat: x\n\nbody\n", "feat: " + "x" * 70 + "\n", "feat: end.\n"):
            self.assertNotEqual(commits(bad), 0, bad)

    def test_sign_refuses_a_key_streamerz_does_not_trust(self):
        with tempfile.TemporaryDirectory() as name:
            Path(name, "component.json").write_text("{}")
            key = subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519"], capture_output=True, text=True).stdout
            ran = subprocess.run([ROOT / "scripts/sign.sh", name], env={**os.environ, "COMPONENT_SIGNING_KEY": key}, capture_output=True)
            self.assertNotEqual(ran.returncode, 0)
            self.assertFalse(Path(name, "SHA256SUMS").exists())


if __name__ == "__main__":
    unittest.main()
