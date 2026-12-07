#!/usr/bin/env python3
"""Run the DSi build headless-ish in melonDS and print what it logged.

    python3 tools/dsi_run.py [build/dsi/nights.nds] [--bios-dir DIR] [--timeout 60] [--keep]

melonDS still opens a window, but nothing is read from it: the ROM keeps its log, a
result flag and its labelled screen captures in `dsi_report`
(port/dsi/platform_dsi.c), and this script reads them over melonDS's GDB stub and
saves each capture as <label>.png. Exit status 0 means the ROM reported success.

The user's own melonDS setup is never touched. The script runs a separate instance:
an APFS clone of /Applications/melonDS.app in build/dsi/melonds/ with a portable/
config next to it (melonDS 1.x reads <dir of the .app>/portable/ instead of
~/Library/Preferences/melonDS). From the user's config it only reads the DS and DSi
BIOS, firmware and NAND file names, which DSi mode needs, and copies those files
from --bios-dir (default: where the config says) into portable/bios/, so melonDS
never writes to the originals. macOS keeps a new app out of ~/Downloads, so dumps
kept there need copying somewhere else first. The emulated SD card is
build/dsi/sd/, holding clones of extracted/<region>/files/ under nights/, and under
nights/port/ the data tools/vdp2_snapshot.py derives from them.

The GDB client is tools/gdb_poke.py from a ds-bug-lab checkout next to this repo
(or the one named by DS_BUG_LAB).
"""
from __future__ import annotations

import argparse
import os
import shutil
import signal
import subprocess
import sys
import struct
import time
import tomllib
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE_APP = Path("/Applications/melonDS.app")
INSTANCE = ROOT / "build" / "dsi" / "melonds"
APP = INSTANCE / "melonDS.app"
EXE = APP / "Contents" / "MacOS" / "melonDS"
PORTABLE = INSTANCE / "portable"
SD_DIR = ROOT / "build" / "dsi" / "sd"
USER_CONFIG = Path.home() / "Library" / "Preferences" / "melonDS" / "melonDS.toml"
NM = Path(os.environ.get("DEVKITARM", "/opt/devkitpro/devkitARM")) / "bin" / "arm-none-eabi-nm"
GDB_PORT = 3333

REPORT_MAGIC = b"NIGHTSLG"
REPORT_STATUS = {0: "running", 1: "ok", 2: "failed"}
SHOT_W, SHOT_H = 256, 192
SHOT_BYTES = SHOT_W * SHOT_H * 2
MAX_SHOTS = 8
TEXT_OFS = 20 + MAX_SHOTS * 16          # struct report in port/dsi/platform_dsi.c


def write_png(path: Path, rgb555: bytes) -> None:
    """A display capture (little-endian RGB555, red in the low bits) as an RGB PNG."""
    rows = []
    for y in range(SHOT_H):
        row = bytearray(b"\0")
        for v in struct.unpack_from(f"<{SHOT_W}H", rgb555, y * SHOT_W * 2):
            r, g, b = v & 31, v >> 5 & 31, v >> 10 & 31
            row += bytes((r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2))
        rows.append(bytes(row))

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", SHOT_W, SHOT_H, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def die(msg: str) -> None:
    print(f"dsi_run: {msg}", file=sys.stderr)
    sys.exit(2)


def gdb_poke():
    lab = Path(os.environ.get("DS_BUG_LAB", ROOT.parent / "ds-bug-lab"))
    tools = lab / "tools"
    if not (tools / "gdb_poke.py").exists():
        die(f"no ds-bug-lab checkout at {lab} (set DS_BUG_LAB)")
    sys.path.insert(0, str(tools))
    import gdb_poke as mod
    return mod


def symbol(elf: Path, name: str) -> int:
    out = subprocess.run([str(NM), str(elf)], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    die(f"{name} not found in {elf}")


def toml_value(v) -> str:
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, int):
        return str(v)
    return '"' + str(v).replace("\\", "\\\\").replace('"', '\\"') + '"'


def toml_dumps(d: dict, prefix: tuple = ()) -> str:
    out = []
    scalars = {k: v for k, v in d.items() if not isinstance(v, dict)}
    if prefix:
        out.append(f"\n[{'.'.join(prefix)}]")
    out += [f"{k} = {toml_value(v)}" for k, v in scalars.items()]
    for k, v in d.items():
        if isinstance(v, dict):
            out.append(toml_dumps(v, prefix + (k,)))
    return "\n".join(out)


def ensure_instance() -> None:
    if not EXE.exists():
        if not (SOURCE_APP / "Contents" / "MacOS" / "melonDS").exists():
            die(f"{SOURCE_APP} not found")
        INSTANCE.mkdir(parents=True, exist_ok=True)
        if subprocess.run(["cp", "-cR", str(SOURCE_APP), str(APP)]).returncode != 0:
            shutil.copytree(SOURCE_APP, APP, symlinks=True)
        # A quarantined copy can be App-Translocated, and then it would not find portable/.
        subprocess.run(["xattr", "-dr", "com.apple.quarantine", str(APP)], capture_output=True)
    PORTABLE.mkdir(parents=True, exist_ok=True)


def ensure_sd(region: str) -> None:
    """Clone the extracted game files into the emulated SD card (no extra disk space on APFS)."""
    src = ROOT / "extracted" / region / "files"
    if not src.is_dir():
        die(f"{src} missing; run `make setup` first")
    dst = SD_DIR / "nights"
    dst.mkdir(parents=True, exist_ok=True)
    for f in sorted(src.iterdir()):
        if not f.is_file():
            continue                                    # EXTRA/: PC wallpapers
        g = dst / f.name
        if g.exists() and g.stat().st_size == f.stat().st_size:
            continue
        if subprocess.run(["cp", "-c", str(f), str(g)], capture_output=True).returncode != 0:
            shutil.copy2(f, g)
    # Data the port derives from those files, until the ported game code builds it itself.
    port = dst / "port"
    tools = [ROOT / "tools" / "vdp2_snapshot.py", ROOT / "tools" / "vdp2_dump.py"]
    newest = max(t.stat().st_mtime for t in tools)
    if not (port / "VDP2_13.BIN").exists() or (port / "VDP2_13.BIN").stat().st_mtime < newest:
        subprocess.run([sys.executable, str(tools[0]), str(port)], check=True)


def setup_bios(paths: dict, bios_dir: str | None) -> dict:
    """Clone each dump into portable/bios/ and return the new paths."""
    dest = PORTABLE / "bios"
    dest.mkdir(parents=True, exist_ok=True)
    out = {}
    for key, p in paths.items():
        src = Path(bios_dir) / Path(p).name if bios_dir else Path(p)
        try:
            src.stat()
            with open(src, "rb"):
                pass
        except OSError as e:
            die(f"cannot read {src} ({e.strerror}); copy your dumps out of a protected folder "
                f"like ~/Downloads and pass --bios-dir (or set DSI_BIOS_DIR)")
        dst = dest / src.name
        if not dst.exists() or dst.stat().st_size != src.stat().st_size:
            dst.unlink(missing_ok=True)
            if subprocess.run(["cp", "-c", str(src), str(dst)], capture_output=True).returncode != 0:
                shutil.copy2(src, dst)
        out[key] = str(dst)
    return out


def write_config(bios_dir: str | None) -> None:
    try:
        user = tomllib.loads(USER_CONFIG.read_text())
    except (OSError, tomllib.TOMLDecodeError) as e:
        die(f"cannot read {USER_CONFIG} for the BIOS/NAND paths ({e})")
    ds, dsi = user.get("DS", {}), user.get("DSi", {})
    need = {"DS.BIOS9Path": ds.get("BIOS9Path"), "DS.BIOS7Path": ds.get("BIOS7Path"),
            "DS.FirmwarePath": ds.get("FirmwarePath"), "DSi.BIOS9Path": dsi.get("BIOS9Path"),
            "DSi.BIOS7Path": dsi.get("BIOS7Path"), "DSi.FirmwarePath": dsi.get("FirmwarePath"),
            "DSi.NANDPath": dsi.get("NANDPath")}
    missing = [k for k, v in need.items() if not v]
    if missing:
        die(f"set these in your melonDS (DSi mode needs them): {', '.join(missing)}")
    b = setup_bios(need, bios_dir)
    cfg = {
        "LimitFPS": False, "PauseLostFocus": False,
        "Emu": {"ConsoleType": 1, "DirectBoot": True, "ExternalBIOSEnable": True},
        "JIT": {"Enable": False},                       # the GDB stub only works without the JIT
        "Mic": {"InputType": 0},
        "DS": {"BIOS9Path": b["DS.BIOS9Path"], "BIOS7Path": b["DS.BIOS7Path"], "FirmwarePath": b["DS.FirmwarePath"]},
        "DSi": {"BIOS9Path": b["DSi.BIOS9Path"], "BIOS7Path": b["DSi.BIOS7Path"],
                "FirmwarePath": b["DSi.FirmwarePath"], "NANDPath": b["DSi.NANDPath"], "FullBIOSBoot": False,
                "SD": {"Enable": True, "FolderSync": True, "FolderPath": str(SD_DIR) + "/",
                       "ImagePath": str(INSTANCE / "sd.bin"), "ImageSize": 3, "ReadOnly": False}},
        "Instance0": {
            "Gdb": {"Enabled": True, "ARM9": {"Port": GDB_PORT, "BreakOnStartup": False},
                    "ARM7": {"Port": GDB_PORT + 1, "BreakOnStartup": False}},
            "Audio": {"Volume": 0, "DSiVolumeSync": False},
        },
    }
    (PORTABLE / "melonDS.toml").write_text(toml_dumps(cfg).lstrip("\n") + "\n")


def running_pids() -> list[int]:
    r = subprocess.run(["pgrep", "-f", str(EXE)], capture_output=True, text=True)
    return [int(x) for x in r.stdout.split() if x.isdigit()]


def stop() -> None:
    for pid in running_pids():
        os.kill(pid, signal.SIGTERM)
    for _ in range(50):
        if not running_pids():
            return
        time.sleep(0.1)
    for pid in running_pids():
        os.kill(pid, signal.SIGKILL)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("rom", nargs="?", default=str(ROOT / "build" / "dsi" / "nights.nds"))
    ap.add_argument("--region", default="usa")
    ap.add_argument("--timeout", type=float, default=60, help="seconds to wait for a result")
    ap.add_argument("--keep", action="store_true", help="leave melonDS running afterwards")
    ap.add_argument("--shots", default=str(ROOT / "build" / "dsi" / "shots"),
                    help="folder for the screenshots the ROM captures (<label>.png)")
    ap.add_argument("--bios-dir", default=os.environ.get("DSI_BIOS_DIR"),
                    help="folder holding the DS/DSi BIOS, firmware and NAND files named in your melonDS config")
    a = ap.parse_args()

    rom = Path(a.rom).resolve()
    elf = rom.with_suffix(".elf")
    if not rom.exists() or not elf.exists():
        die(f"{rom} or {elf} missing; run `make dsi`")
    addr = symbol(elf, "dsi_report")
    gp = gdb_poke()

    stop()                                              # a previous run left behind
    ensure_instance()
    ensure_sd(a.region)
    write_config(a.bios_dir)
    log = open(INSTANCE / "melonds.log", "wb")
    subprocess.Popen([str(EXE), str(rom)], stdout=log, stderr=subprocess.STDOUT,
                     start_new_session=True, cwd=INSTANCE)
    try:
        # SD folder sync builds the card image before the ROM starts.
        with gp.GdbTarget.connect(port=GDB_PORT, wait=60) as t:
            def status() -> int:
                if t.read_bytes(addr, 8) != REPORT_MAGIC:
                    return 0
                return t.read32(addr + 8)
            finished = t.run(until=lambda: status() != 0, timeout=a.timeout, raise_on_timeout=False)
            st = status() if finished else 0
            valid = t.read_bytes(addr, 8) == REPORT_MAGIC
            length = min(t.read32(addr + 12), 4096) if valid else 0
            text = b"".join(t.read_bytes(addr + TEXT_OFS + o, min(512, length - o)) for o in range(0, length, 512))
            shots = []
            for i in range(min(t.read32(addr + 16), MAX_SHOTS) if valid else 0):
                entry = t.read_bytes(addr + 20 + i * 16, 16)
                shot_addr = struct.unpack_from("<I", entry)[0]
                label = entry[4:].split(b"\0")[0].decode("ascii", "replace") or f"shot{i}"
                data = b"".join(t.read_bytes(shot_addr + o, 512) for o in range(0, SHOT_BYTES, 512))
                shots.append((label, data))
    except gp.RSPError as e:
        die(f"GDB: {e} (log: {INSTANCE / 'melonds.log'})")
    finally:
        if not a.keep:
            stop()

    for label, data in shots:
        out = Path(a.shots) / f"{label}.png"
        write_png(out, data)
        print(f"[dsi_run] screenshot: {out}")
    sys.stdout.write(text.decode("latin-1"))
    if not text.endswith(b"\n"):
        print()
    print(f"[dsi_run] result: {REPORT_STATUS.get(st, st) if finished else 'timeout'}")
    return 0 if st == 1 else 1


if __name__ == "__main__":
    sys.exit(main())
