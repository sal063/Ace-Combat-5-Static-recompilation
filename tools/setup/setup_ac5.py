#!/usr/bin/env python3
"""Windows setup: README steps 1 to 4, from your own disc image.

    python tools/setup/setup_ac5.py --disc "C:\\path\\to\\game.iso"
    python tools/setup/setup_ac5.py --dry-run

Setup-AC5.bat gets the build tools and then runs this. It checks the disc,
runs the recompiler into generated/, builds into build/gcc, and writes
Play-AC5.bat. Running it again carries on where it stopped. Nothing from the
game is downloaded. Python 3 standard library only.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

EXE_NAME = "SLUS_208.51"
# Size and SHA-256 of the US executable the config files were made from.
EXPECTED_SIZE = 3634092
EXPECTED_SHA256 = "c3594227605307806592416dbd723bf5771952e279ee281a40da305426667385"
SECTOR = 2048          # the game reads plain 2048-byte sector images only
BASE_DLLS = ["SDL3.dll", "libwinpthread-1.dll"]
# Never copied next to the game: the graphics driver provides it.
DRIVER_DLLS = {"vulkan-1.dll"}
PLAY_BAT = "Play-AC5.bat"


class SetupError(Exception):
    pass


def say(msg=""):
    print(msg, flush=True)


# ---------------------------------------------------------------- the disc

def _records(data):
    """(name, lba, size, is_dir) for each entry of an ISO 9660 directory."""
    pos = 0
    while pos < len(data):
        ln = data[pos]
        if ln == 0:                                  # padding to the next sector
            pos = (pos // SECTOR + 1) * SECTOR
            continue
        r = data[pos:pos + ln]
        pos += ln
        if len(r) < 34:
            raise SetupError("the disc image's directory is damaged")
        name = r[33:33 + r[32]].decode("ascii", "replace").split(";")[0]
        yield (name, struct.unpack_from("<I", r, 2)[0],
               struct.unpack_from("<I", r, 10)[0], bool(r[25] & 2))


def _extent(f, lba, size):
    f.seek(lba * SECTOR)
    data = f.read(size)
    if len(data) != size:
        raise SetupError("the disc image is cut short; make or copy it again")
    return data


def exe_from_image(path):
    """The bytes of the game's executable, from the root of a disc image."""
    with open(path, "rb") as f:
        head = f.read(8)
        for magic, kind in ((b"PK\x03\x04", "ZIP"), (b"7z\xbc\xaf\x27\x1c", "7z"),
                            (b"Rar!\x1a\x07", "RAR")):
            if head.startswith(magic):
                raise SetupError(
                    "%s is a %s archive, not a disc image. Extract the .iso from "
                    "it first, and keep the .iso: the game reads it every time it "
                    "starts." % (path, kind))
        f.seek(16 * SECTOR)
        pvd = f.read(SECTOR)
        if len(pvd) != SECTOR or pvd[1:6] != b"CD001":
            raise SetupError(
                "%s is not an ISO image the game can read. It needs a plain .iso "
                "(2048 bytes per sector), not a .bin/.cue or a compressed image."
                % path)
        root_lba = struct.unpack_from("<I", pvd, 158)[0]
        root_size = struct.unpack_from("<I", pvd, 166)[0]
        for name, lba, size, is_dir in _records(_extent(f, root_lba, root_size)):
            if name.upper() == EXE_NAME and not is_dir:
                # A wrong size is reported by check_exe without reading it all.
                if size != EXPECTED_SIZE:
                    raise SetupError(wrong_build("size is %d bytes, expected %d"
                                                 % (size, EXPECTED_SIZE)))
                return _extent(f, lba, size)
    raise SetupError("%s has no %s in its root. Only the US release of Ace Combat 5 "
                     "(SLUS-20851) works." % (path, EXE_NAME))


def wrong_build(why):
    return ("%s is not the supported build: %s. Another region or a modified "
            "executable cannot be used." % (EXE_NAME, why))


def check_exe(data):
    """Return None if `data` is the supported executable, else why not."""
    if len(data) != EXPECTED_SIZE:
        return "size is %d bytes, expected %d" % (len(data), EXPECTED_SIZE)
    h = hashlib.sha256(data).hexdigest()
    if h != EXPECTED_SHA256:
        return "SHA-256 is %s, expected %s" % (h, EXPECTED_SHA256)
    return None


def load_exe(disc):
    """Verified executable from an ISO or a folder of extracted disc files."""
    if os.path.isdir(disc):
        path = os.path.join(disc, EXE_NAME)
        if not os.path.isfile(path):
            raise SetupError("there is no %s in the folder %s" % (EXE_NAME, disc))
        with open(path, "rb") as f:
            data = f.read(EXPECTED_SIZE + 1)
    elif os.path.isfile(disc):
        data = exe_from_image(disc)
    else:
        raise SetupError("not found: %s" % disc)
    why = check_exe(data)
    if why:
        raise SetupError(wrong_build(why))
    return data


# ---------------------------------------------------------------- context

class Ctx:
    def __init__(self, args):
        self.args = args
        self.dry = args.dry_run
        self.jobs = max(1, args.jobs)
        self.msys = os.path.abspath(
            args.msys2 or os.environ.get("MSYS2_ROOT") or "C:\\msys64")
        self.mbin = os.path.join(self.msys, "ucrt64", "bin")
        self.tools = {}
        # The folders the README uses.
        self.gen = os.path.join(REPO, "generated")
        self.bdir = os.path.join(REPO, "build", "gcc")
        self.work = os.path.join(REPO, "build", "setup")
        self.game = os.path.join(self.bdir, "ac5.exe")
        self.exe_copy = os.path.join(self.work, EXE_NAME)

    def p(self, *parts):
        return os.path.join(self.work, *parts)

    def env(self):
        e = dict(os.environ)
        extra = [self.mbin]
        if e.get("VULKAN_SDK"):
            extra.append(os.path.join(e["VULKAN_SDK"], "Bin"))
        e["PATH"] = os.pathsep.join(extra + [e.get("PATH", "")])
        e["PYTHONPATH"] = os.path.join(REPO, "tools")
        e["PYTHONDONTWRITEBYTECODE"] = "1"
        return e


def read_text(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read().strip()
    except OSError:
        return ""


def write_text(path, text, newline=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline=newline) as f:
        f.write(text)


def run(ctx, cmd, log, cwd=None):
    """Run a command, copying its output to a log. Returns the exit code."""
    say("  $ " + " ".join('"%s"' % c if " " in c else c for c in cmd))
    if ctx.dry:
        return 0
    os.makedirs(os.path.dirname(log), exist_ok=True)
    with open(log, "w", encoding="utf-8", errors="replace") as lf:
        p = subprocess.Popen(cmd, cwd=cwd, env=ctx.env(), stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True,
                             encoding="utf-8", errors="replace")
        for line in p.stdout:
            lf.write(line)
            s = line.rstrip()
            m = re.match(r"\[(\d+)/(\d+)\]", s)
            if m and int(m.group(1)) % 10 and m.group(1) != m.group(2):
                continue                              # thin out ninja progress
            say("    " + s)
        p.wait()
    if p.returncode:
        say("  (full output: %s)" % log)
    return p.returncode


# ---------------------------------------------------------------- stages

def probe(cmd, env):
    try:
        r = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=60)
        return r.returncode, r.stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return 1, ""


def stage_tools(ctx):
    env = ctx.env()
    found, missing = {}, []

    for name in ("gcc", "c++", "pkg-config"):        # these must be MSYS2's
        path = os.path.join(ctx.mbin, name + ".exe")
        if os.path.isfile(path):
            found[name] = path
        else:
            missing.append("%s (MSYS2 UCRT64, in %s)" % (name, ctx.mbin))
    for name in ("cmake", "ninja", "glslc"):
        path = shutil.which(name, path=env["PATH"])
        if path:
            found[name] = path
        else:
            missing.append(name)
    if "gcc" in found:
        rc, ver = probe([found["gcc"], "-dumpfullversion"], env)
        m = re.match(r"(\d+)\.", ver)
        if rc or not m or int(m.group(1)) < 15:
            missing.append("gcc 15 or newer (found %s)" % (ver or "one that does not run"))
    if "pkg-config" in found and probe([found["pkg-config"], "--exists", "sdl3"], env)[0]:
        missing.append("SDL3")
    ucrt = os.path.join(ctx.msys, "ucrt64")
    sdk = os.environ.get("VULKAN_SDK")
    if not (os.path.isfile(os.path.join(ucrt, "include", "vulkan", "vulkan.h"))
            and os.path.isfile(os.path.join(ucrt, "lib", "libvulkan-1.dll.a"))) \
            and not (sdk and os.path.isfile(os.path.join(sdk, "Include", "vulkan", "vulkan.h"))):
        missing.append("Vulkan headers and loader")

    for k, v in found.items():
        say("  ok       %-11s %s" % (k, v))
    for what in missing:
        say("  MISSING  %s" % what)
    if missing:
        if not ctx.dry:
            raise SetupError("build tools are missing. Run Setup-AC5.bat, which gets them.")
        say("  (dry run: continuing)")
    ctx.tools = found


def ask_disc():
    say("Where is your Ace Combat 5 (US) disc image? Type the full path, or drag")
    say("the ISO into this window, then press Enter.")
    try:
        return input("> ").strip().strip("\"'").strip()
    except EOFError:
        raise SetupError("no disc image given; pass --disc PATH")


def stage_disc(ctx):
    remembered = ctx.p("disc_path.txt")
    disc = ctx.args.disc
    if not disc:
        disc = read_text(remembered)
        if disc and not os.path.exists(disc):
            say("The disc image used last time is gone: %s" % disc)
            disc = ""
    while True:
        asked = not disc
        if asked:
            if ctx.dry:
                say("  would ask for the disc image")
                return
            disc = ask_disc()
            if not disc:
                continue
        disc = os.path.abspath(disc)
        try:
            data = load_exe(disc)
            break
        except (SetupError, OSError) as e:
            if not asked or ctx.dry:
                raise SetupError(str(e))
            say(str(e))
            disc = ""
    ctx.disc = disc
    say("  %s: size and SHA-256 match the supported US release." % EXE_NAME)
    if ctx.dry:
        say("  would copy it to %s" % ctx.exe_copy)
        return
    os.makedirs(ctx.work, exist_ok=True)
    with open(ctx.exe_copy, "wb") as f:
        f.write(data)
    write_text(remembered, disc + "\n")


def config_args():
    cfg = lambda n: os.path.join(REPO, "config", n)
    return ["--ida-db", cfg("ida_db.json"), "--ida-seeds", cfg("ida_seeds.json"),
            "--symbols", cfg("sdk_symbols.json"), "--symbols", cfg("manual_symbols.json"),
            "--overrides", cfg("overrides.json"), "--hooks", cfg("hooks.json")]


def fingerprint():
    """Changes when anything that decides the generated code changes."""
    files = config_args()[1::2]
    rec = os.path.join(REPO, "tools", "ps2recomp")
    files += [os.path.join(rec, n) for n in os.listdir(rec) if n.endswith(".py")]
    h = hashlib.sha256(EXPECTED_SHA256.encode())
    for path in sorted(files):
        h.update(os.path.basename(path).encode())
        with open(path, "rb") as f:
            h.update(f.read())
    return h.hexdigest()


def stage_recomp(ctx):
    marker = ctx.p("recomp.json")
    fp = fingerprint()
    try:
        current = json.loads(read_text(marker))["fingerprint"] == fp
    except (ValueError, KeyError, TypeError):
        current = False
    outputs = [os.path.join(ctx.gen, n) for n in ("ps2_image.bin", "ps2_func_table.c")]
    if current and all(map(os.path.isfile, outputs)):
        say("  generated/ is up to date. (skipping)")
        return
    cmd = ([sys.executable, "-B", "-m", "ps2recomp", ctx.exe_copy, "-o", ctx.gen]
           + config_args())
    if not ctx.dry:
        if os.path.isfile(marker):
            os.remove(marker)
        # The build compiles every ps2_code_*.c, so none may be left over.
        if os.path.isdir(ctx.gen):
            for n in os.listdir(ctx.gen):
                if re.fullmatch(r"ps2_code_\d{4}\.c", n):
                    os.remove(os.path.join(ctx.gen, n))
    if run(ctx, cmd, ctx.p("recomp.log"), cwd=REPO):
        raise SetupError("the recompiler failed (see %s)" % ctx.p("recomp.log"))
    if not ctx.dry:
        if not all(map(os.path.isfile, outputs)):
            raise SetupError("the recompiler finished but generated/ is incomplete")
        write_text(marker, json.dumps({"fingerprint": fp}))


def stage_build(ctx):
    t = ctx.tools
    slash = lambda name, default: t.get(name, default).replace("\\", "/")
    cmake = t.get("cmake", "cmake")
    cmd = [cmake, "-S", REPO, "-B", ctx.bdir, "-G", "Ninja",
           "-DCMAKE_BUILD_TYPE=Release",
           "-DCMAKE_C_COMPILER=" + slash("gcc", os.path.join(ctx.mbin, "gcc.exe")),
           "-DCMAKE_CXX_COMPILER=" + slash("c++", os.path.join(ctx.mbin, "c++.exe"))]
    if "ninja" in t:
        cmd.append("-DCMAKE_MAKE_PROGRAM=" + slash("ninja", ""))
    if run(ctx, cmd, ctx.p("configure.log")):
        raise SetupError("CMake configure failed (see %s). If build\\gcc was set up "
                         "with other tools, delete that folder and run setup again."
                         % ctx.p("configure.log"))
    say("  Compiling with %d job(s). This is the long step, often 15 minutes or "
        "more. It is safe to stop it: running setup again carries on." % ctx.jobs)
    cmd = [cmake, "--build", ctx.bdir, "--target", "ac5", "-j", str(ctx.jobs)]
    if run(ctx, cmd, ctx.p("build.log")):
        raise SetupError("the build failed (see %s). If it ran out of memory, run "
                         "Setup-AC5.bat -Jobs 1." % ctx.p("build.log"))
    if not ctx.dry and not os.path.isfile(ctx.game):
        raise SetupError("the build finished but %s is missing" % ctx.game)


def imported_dlls(ctx, binary):
    objdump = os.path.join(ctx.mbin, "objdump.exe")
    if not os.path.isfile(objdump):
        return []
    rc, out = probe([objdump, "-p", binary], ctx.env())
    return re.findall(r"DLL Name:\s*(\S+)", out) if rc == 0 else []


def copy_dlls(ctx):
    """Put the MSYS2 DLLs the game needs next to it, so it starts anywhere."""
    names = list(BASE_DLLS)
    seen = {n.lower() for n in names} | DRIVER_DLLS
    queue = [ctx.game] + [os.path.join(ctx.mbin, n) for n in names]
    while queue:
        for d in imported_dlls(ctx, queue.pop()):
            src = os.path.join(ctx.mbin, d)
            if d.lower() not in seen and os.path.isfile(src):
                seen.add(d.lower())
                names.append(d)
                queue.append(src)
    for name in names:
        src = os.path.join(ctx.mbin, name)
        say("  %s" % name)
        if ctx.dry:
            continue
        if not os.path.isfile(src):
            raise SetupError("%s is missing from %s" % (name, ctx.mbin))
        shutil.copy2(src, os.path.join(ctx.bdir, name))


def play_bat(disc):
    """The launcher. It runs from the repository root, as README step 5 does, so
    saves/ and mods/ are where the README says."""
    q = disc.replace("%", "%%")
    if q.endswith("\\"):
        q += "\\"                       # a lone \ would escape the closing quote
    lines = ["@echo off"]
    if not q.isascii():
        lines.append("chcp 65001 >nul")
    lines += [
        "rem Written by Setup-AC5.bat. Run setup again to change the disc image.",
        'cd /d "%~dp0"',
        "echo The window stays black for about 20 seconds before the first picture.",
        '"%~dp0build\\gcc\\ac5.exe" --data generated --disc "' + q
        + '" --watchdog 0 %* 2> ac5_log.txt',
        "if errorlevel 1 (",
        "  echo The game stopped with an error. See ac5_log.txt in this folder.",
        "  pause",
        ")",
    ]
    return "\r\n".join(lines) + "\r\n"


def stage_package(ctx):
    copy_dlls(ctx)
    path = os.path.join(REPO, PLAY_BAT)
    say("  %s" % PLAY_BAT)
    if not ctx.dry:
        write_text(path, play_bat(ctx.disc), newline="")


# ---------------------------------------------------------------- main

STAGES = [("tools", stage_tools), ("disc", stage_disc), ("recomp", stage_recomp),
          ("build", stage_build), ("package", stage_package)]


def parse(argv):
    ap = argparse.ArgumentParser(description="Build Ace Combat 5 from your own disc image.")
    ap.add_argument("--disc", help="your disc image, or a folder of the disc's files")
    ap.add_argument("--jobs", type=int, default=max(1, min(6, (os.cpu_count() or 2) // 2)),
                    help="parallel compile jobs (default %(default)s; 1 if memory is tight)")
    ap.add_argument("--msys2", help="MSYS2 folder (default: MSYS2_ROOT or C:\\msys64)")
    ap.add_argument("--dry-run", action="store_true",
                    help="check the tools and the disc, show what would run, write nothing")
    return ap.parse_args(argv)


def main(argv=None):
    ctx = Ctx(parse(argv))
    ctx.disc = ""
    say("Ace Combat 5 setup%s in %s" % (" (dry run)" if ctx.dry else "", REPO))
    try:
        for name, stage in STAGES:
            say("")
            say("== %s ==" % name)
            stage(ctx)
    except (SetupError, OSError) as e:
        say("")
        say("ERROR: %s" % e)
        return 1
    except KeyboardInterrupt:
        say("\nStopped. Run setup again to carry on.")
        return 130
    say("")
    say("Dry run finished; nothing was changed." if ctx.dry else
        "Done. Double-click %s to play." % PLAY_BAT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
