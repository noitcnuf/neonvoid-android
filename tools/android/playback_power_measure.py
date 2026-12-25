#!/usr/bin/env python3
"""
Batterystats ile uygulama enerji tahmini olcum.
Reset -> N dakika bekle (uygulamayi calistir) -> dumpsys batterystats kaydet.
Kablosuz: --device IP:PORT
"""
import argparse
import subprocess
import sys
from pathlib import Path
from datetime import datetime
from typing import Optional

PROJECT_ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = PROJECT_ROOT / "artifacts"
PACKAGE = "com.phantom.neonrunner"


def find_adb():
    import os
    candidates = [
        os.environ.get("ANDROID_HOME", "") + "/platform-tools/adb.exe",
        Path(os.environ.get("LOCALAPPDATA", "")) / "Android" / "Sdk" / "platform-tools" / "adb.exe",
    ]
    for c in candidates:
        p = Path(c)
        if p.exists():
            return str(p)
    return "adb"


def adb_cmd(adb: str, device: Optional[str], *args: str) -> subprocess.CompletedProcess:
    base = [adb]
    if device:
        base += ["-s", device]
    return subprocess.run(base + list(args), capture_output=True, text=True, timeout=60)


def main():
    ap = argparse.ArgumentParser(description="Batterystats reset + wait + dump for app power estimate")
    ap.add_argument("--duration", type=int, default=120, help="Wait seconds while app is used")
    ap.add_argument("--device", type=str, default=None, help="Device IP:PORT for wireless")
    ap.add_argument("--adb", type=str, default=None)
    ap.add_argument("--bugreport", action="store_true", help="Also run adb bugreport (large file)")
    args = ap.parse_args()

    adb = args.adb or find_adb()
    out_dir = ARTIFACTS / ("power_measure_" + datetime.now().strftime("%Y%m%d-%H%M%S"))
    out_dir.mkdir(parents=True, exist_ok=True)

    print("ADB:", adb)
    if args.device:
        print("Device:", args.device)
    print("Package:", PACKAGE)
    print("Duration:", args.duration, "sec")
    print("Output:", out_dir)

    # Reset
    r = adb_cmd(adb, args.device, "shell", "dumpsys", "batterystats", "--reset")
    if r.returncode != 0:
        print("Reset failed:", r.stderr or r.stdout, file=sys.stderr)
    else:
        print("Batterystats reset.")

    print("Run the app on the phone for", args.duration, "seconds...")
    import time
    time.sleep(args.duration)

    # Full dump
    r = adb_cmd(adb, args.device, "shell", "dumpsys", "batterystats")
    full_path = out_dir / "batterystats_full.txt"
    full_path.write_text(r.stdout or "", encoding="utf-8", errors="replace")
    print("Saved:", full_path)

    # Per-package dump (some devices support this)
    r2 = adb_cmd(adb, args.device, "shell", "dumpsys", "batterystats", PACKAGE)
    pkg_path = out_dir / "batterystats_package.txt"
    pkg_path.write_text(r2.stdout or "", encoding="utf-8", errors="replace")
    print("Saved:", pkg_path)

    # Short summary: lines that mention our package or UID
    full_text = full_path.read_text(encoding="utf-8", errors="replace")
    summary_lines = []
    for line in full_text.splitlines():
        if PACKAGE in line or "Uid " in line and "neon" in line.lower():
            summary_lines.append(line)
    summary_path = out_dir / "summary.txt"
    summary_path.write_text("\n".join(summary_lines) or "(no matching lines)", encoding="utf-8", errors="replace")
    print("Saved:", summary_path)

    if args.bugreport:
        print("Running bugreport (can take 1-2 min)...")
        bug_path = out_dir / "bugreport.zip"
        r3 = subprocess.run(
            [adb] + (["-s", args.device] if args.device else []) + ["bugreport", str(bug_path)],
            capture_output=True,
            text=True,
            timeout=300,
            cwd=str(out_dir),
        )
        if bug_path.exists():
            print("Saved:", bug_path)
        else:
            print("Bugreport failed or saved elsewhere.", r3.stderr, file=sys.stderr)

    print("Done.", out_dir)


if __name__ == "__main__":
    main()
