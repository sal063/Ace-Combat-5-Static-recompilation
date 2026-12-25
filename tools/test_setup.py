"""Tests for tools/setup. They use a tiny made-up disc image in a temporary
folder, so no game data or build tools are needed.

    python tools/test_setup.py
"""
import contextlib
import hashlib
import io
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPT = os.path.join(REPO, "tools", "setup", "setup_ac5.py")
sys.path.insert(0, os.path.dirname(SCRIPT))
import setup_ac5 as sa  # noqa: E402

PAYLOAD = bytes(range(256)) * 20          # stands in for the executable


def record(name, lba, size, is_dir=False):
    nm = name.encode("ascii")
    b = bytearray(33 + len(nm) + (33 + len(nm)) % 2)
    b[0] = len(b)
    struct.pack_into("<I", b, 2, lba)
    struct.pack_into("<I", b, 10, size)
    b[25] = 2 if is_dir else 0
    b[32] = len(nm)
    b[33:33 + len(nm)] = nm
    return bytes(b)


def build_iso(name, data):
    out = bytearray(2048 * 32)
    out[16 * 2048:16 * 2048 + 6] = b"\x01CD001"
    out[16 * 2048 + 156:16 * 2048 + 190] = record("\0", 20, 2048, True)
    root = record("\0", 20, 2048, True) + record(name + ";1", 21, len(data))
    out[20 * 2048:20 * 2048 + len(root)] = root
    out[21 * 2048:21 * 2048 + len(data)] = data
    return bytes(out)


class Tmp(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.tmp = os.path.join(t.name, "with space")
        os.makedirs(self.tmp)
        out = contextlib.redirect_stdout(io.StringIO())
        out.__enter__()
        self.addCleanup(out.__exit__, None, None, None)

    def put(self, name, data):
        path = os.path.join(self.tmp, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def patch(self, **values):
        p = mock.patch.multiple(sa, **values)
        p.start()
        self.addCleanup(p.stop)

    def fake_exe(self):
        self.patch(EXPECTED_SIZE=len(PAYLOAD),
                   EXPECTED_SHA256=hashlib.sha256(PAYLOAD).hexdigest())

    def ctx(self, *argv):
        self.patch(REPO=self.tmp)
        ctx = sa.Ctx(sa.parse(["--msys2", os.path.join(self.tmp, "msys")] + list(argv)))
        ctx.disc = ""
        return ctx


class Disc(Tmp):
    def refused(self, path, *words):
        with self.assertRaises(sa.SetupError) as cm:
            sa.load_exe(path)
        for w in words:
            self.assertIn(w, str(cm.exception))

    def test_image_and_folder(self):
        self.fake_exe()
        self.assertEqual(sa.load_exe(self.put("a.iso", build_iso(sa.EXE_NAME, PAYLOAD))), PAYLOAD)
        self.put("files/" + sa.EXE_NAME, PAYLOAD)
        self.assertEqual(sa.load_exe(os.path.join(self.tmp, "files")), PAYLOAD)

    def test_refusals(self):
        self.fake_exe()
        self.refused(self.put("eu.iso", build_iso("SLES_528.01", PAYLOAD)), "US release")
        self.refused(self.put("mod.iso", build_iso(sa.EXE_NAME, PAYLOAD[::-1])), "SHA-256")
        self.refused(self.put("size.iso", build_iso(sa.EXE_NAME, b"x")), "size is 1 bytes")
        self.refused(self.put("a.zip", b"PK\x03\x04" + bytes(100)), "ZIP archive", "Extract")
        self.refused(self.put("a.bin", bytes(100000)), "not an ISO image")
        cut = build_iso(sa.EXE_NAME, PAYLOAD)[:21 * 2048 + 10]
        self.refused(self.put("cut.iso", cut), "cut short")
        self.refused(os.path.join(self.tmp, "nope.iso"), "not found")
        self.refused(self.tmp, "no " + sa.EXE_NAME)

    def test_constants_match_the_readme(self):
        with open(os.path.join(REPO, "README.md"), encoding="utf-8") as f:
            readme = f.read()
        self.assertIn(sa.EXPECTED_SHA256.upper(), readme)
        self.assertIn(format(sa.EXPECTED_SIZE, ","), readme)


class Resume(Tmp):
    def test_disc_is_asked_for_once_and_remembered(self):
        self.fake_exe()
        iso = self.put("a.iso", build_iso(sa.EXE_NAME, PAYLOAD))
        ctx = self.ctx()
        with mock.patch("builtins.input", side_effect=["", "no such file", '"%s"' % iso]):
            sa.stage_disc(ctx)
        self.assertEqual(ctx.disc, iso)
        with mock.patch("builtins.input", side_effect=AssertionError("asked again")):
            sa.stage_disc(ctx)
        os.rename(iso, iso + ".moved")
        with mock.patch("builtins.input", side_effect=[iso + ".moved"]):
            sa.stage_disc(ctx)
        self.assertEqual(ctx.disc, iso + ".moved")

    def test_recompiler_runs_again_only_when_needed(self):
        ctx = self.ctx()
        for name in sa.config_args()[1::2]:
            self.put(os.path.relpath(name, self.tmp), b"{}")
        self.put("tools/ps2recomp/emit.py", b"one")

        def recompile(ctx, cmd, log, cwd=None):
            for n in ("ps2_image.bin", "ps2_func_table.c", "ps2_code_0000.c"):
                self.put("generated/" + n, b"")
            return 0
        with mock.patch.object(sa, "run", side_effect=recompile) as run:
            stale = self.put("generated/ps2_code_0099.c", b"")
            keep = self.put("generated/ps2_vu1_progs.inc", b"")
            sa.stage_recomp(ctx)
            self.assertFalse(os.path.exists(stale))
            self.assertTrue(os.path.exists(keep))
            sa.stage_recomp(ctx)
            self.assertEqual(run.call_count, 1)
            self.put("tools/ps2recomp/emit.py", b"two")
            run.side_effect = lambda *a, **k: 1               # cut off
            self.assertRaises(sa.SetupError, sa.stage_recomp, ctx)
            run.side_effect = recompile
            sa.stage_recomp(ctx)
            self.assertEqual(run.call_count, 3)


class Outputs(Tmp):
    def test_readme_folders_and_flags(self):
        ctx = self.ctx()
        with mock.patch.object(sa, "run", return_value=0) as run:
            self.assertRaises(sa.SetupError, sa.stage_build, ctx)     # no ac5.exe
            self.put("build/gcc/ac5.exe", b"")
            sa.stage_build(ctx)
        configure, build = run.call_args_list[-2][0][1], run.call_args_list[-1][0][1]
        self.assertEqual(configure[configure.index("-B") + 1], os.path.join(self.tmp, "build", "gcc"))
        self.assertIn("-DCMAKE_BUILD_TYPE=Release", configure)
        self.assertIn("--target", build)

    def test_dlls(self):
        ctx = self.ctx()
        os.makedirs(ctx.bdir)
        for n in sa.BASE_DLLS + ["extra.dll", "vulkan-1.dll"]:
            self.put("msys/ucrt64/bin/" + n, b"")
        imports = {"ac5.exe": ["KERNEL32.dll", "SDL3.dll", "vulkan-1.dll"],
                   "SDL3.dll": ["extra.dll"]}
        with mock.patch.object(sa, "imported_dlls",
                               lambda c, b: imports.get(os.path.basename(b), [])):
            sa.copy_dlls(ctx)
        self.assertEqual(sorted(os.listdir(ctx.bdir)), sorted(sa.BASE_DLLS + ["extra.dll"]))

    def test_launcher(self):
        bat = sa.play_bat("D:\\My Games\\100% AC5.iso")
        self.assertIn('--disc "D:\\My Games\\100%% AC5.iso" --watchdog 0', bat)
        self.assertIn("--data generated", bat)
        self.assertNotIn("chcp", bat)
        self.assertIn('--disc "E:\\\\"', sa.play_bat("E:\\"))
        self.assertIn("chcp 65001", sa.play_bat("D:\\J\u00e9ux\\a.iso"))

    def test_dry_run_writes_nothing(self):
        repo = os.path.join(self.tmp, "repo")
        for d in ("tools", "config"):
            shutil.copytree(os.path.join(REPO, d), os.path.join(repo, d),
                            ignore=shutil.ignore_patterns("__pycache__"))
        before = sorted(os.walk(repo))
        r = subprocess.run([sys.executable, "-B", os.path.join(repo, "tools", "setup", "setup_ac5.py"),
                            "--dry-run", "--msys2", os.path.join(self.tmp, "none")],
                           capture_output=True, text=True, stdin=subprocess.DEVNULL)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("MISSING  gcc", r.stdout)
        self.assertIn("would ask for the disc image", r.stdout)
        self.assertIn("-m ps2recomp", r.stdout)
        self.assertEqual(sorted(os.walk(repo)), before)


@unittest.skipUnless(os.name == "nt", "Windows only")
class PowerShell(Tmp):
    def test_dry_run_lists_packages_and_installs_nothing(self):
        self.put("msys/usr/bin/bash.exe", b"")          # never run by a dry run
        env = dict(os.environ, MSYS2_ROOT=os.path.join(self.tmp, "msys"))
        env.pop("VULKAN_SDK", None)
        env["PATH"] = os.pathsep.join([os.path.dirname(sys.executable),
                                       os.path.join(os.environ["SystemRoot"], "System32")])
        r = subprocess.run(
            ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
             os.path.join(REPO, "tools", "setup", "setup_windows.ps1"), "-DryRun"],
            capture_output=True, text=True, env=env, stdin=subprocess.DEVNULL)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        for package in ("gcc", "pkgconf", "sdl3", "cmake", "ninja", "shaderc",
                        "vulkan-headers", "vulkan-loader"):
            self.assertIn("mingw-w64-ucrt-x86_64-" + package, r.stdout)
        self.assertIn("not installing", r.stdout)


if __name__ == "__main__":
    unittest.main()
