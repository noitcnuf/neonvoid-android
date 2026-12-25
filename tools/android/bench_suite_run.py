#!/usr/bin/env python3
"""
Runs the in-app Benchmark Suite using a single canonical matrix source.

Source of truth:
- app/src/main/assets/benchmark_suite_matrix.json

Outputs (runtime only, not committed):
- artifacts/bench_suite/<timestamp>/results.json (metadata + benchmark rows)
- artifacts/bench_suite/<timestamp>/benchmark_results.raw.json (raw app output)
- artifacts/bench_suite/<timestamp>/benchmark_report.app.html (if pulled)
- artifacts/bench_suite/<timestamp>/report.html (links to JSON used)
"""

import json
import re
import subprocess
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Optional


SCRIPT_DIR = Path(__file__).resolve().parent
PROJECT_ROOT = SCRIPT_DIR.parents[1]
OUT_ROOT = PROJECT_ROOT / "artifacts" / "bench_suite"
MATRIX_PATH = PROJECT_ROOT / "app" / "src" / "main" / "assets" / "benchmark_suite_matrix.json"

PACKAGE = "com.phantom.neonrunner"
ACTIVITY = "com.phantom.neonrunner.GameActivity"
DEVICE_RESULTS_JSON = f"/sdcard/Android/data/{PACKAGE}/files/benchmark_results.json"
DEVICE_RESULTS_HTML = f"/sdcard/Android/data/{PACKAGE}/files/benchmark_report.html"


VERSION_RE = re.compile(r"versionName=([^\s]+)")


def find_adb() -> str:
    import os

    candidates = [
        Path(os.environ.get("LOCALAPPDATA", "")) / "Android" / "Sdk" / "platform-tools" / "adb.exe",
        Path(os.environ.get("ANDROID_HOME", "")) / "platform-tools" / "adb.exe",
    ]
    for candidate in candidates:
        if candidate.exists():
            return str(candidate)
    return "adb"


def adb(device: Optional[str], *args: str, timeout: int = 120) -> subprocess.CompletedProcess:
    cmd = [find_adb()]
    if device:
        cmd += ["-s", device]
    cmd += list(args)
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)


def detect_device_serial(requested: Optional[str]) -> Optional[str]:
    if requested:
        return requested
    result = adb(None, "devices", timeout=30)
    if result.returncode != 0:
        return None
    serials = []
    for line in (result.stdout or "").splitlines():
        line = line.strip()
        if not line or line.startswith("List of devices"):
            continue
        if "\tdevice" in line:
            serials.append(line.split("\t", 1)[0])
    if len(serials) == 1:
        return serials[0]
    return None


def load_matrix(path: Path) -> dict:
    data = json.loads(path.read_text(encoding="utf-8"))
    configs = data.get("configs")
    if not isinstance(configs, list) or not configs:
        raise RuntimeError(f"Invalid matrix file: missing non-empty configs array: {path}")
    for idx, cfg in enumerate(configs):
        if not isinstance(cfg, dict):
            raise RuntimeError(f"Invalid matrix item at index {idx}: expected object")
        for key in ("collision", "math", "prepare", "draw"):
            if key not in cfg:
                raise RuntimeError(f"Invalid matrix item at index {idx}: missing '{key}'")
    return data


def get_git_commit() -> Optional[str]:
    result = subprocess.run(
        ["git", "rev-parse", "HEAD"],
        cwd=PROJECT_ROOT,
        capture_output=True,
        text=True,
        timeout=30,
    )
    if result.returncode == 0:
        return (result.stdout or "").strip() or None
    return None


def get_app_version(device: Optional[str]) -> Optional[str]:
    result = adb(device, "shell", "dumpsys", "package", PACKAGE, timeout=120)
    if result.returncode != 0:
        return None
    match = VERSION_RE.search(result.stdout or "")
    return match.group(1) if match else None


def run_or_raise(device: Optional[str], *args: str, timeout: int = 120) -> subprocess.CompletedProcess:
    result = adb(device, *args, timeout=timeout)
    if result.returncode != 0:
        stderr = (result.stderr or "").strip()
        stdout = (result.stdout or "").strip()
        msg = stderr or stdout or "command failed"
        raise RuntimeError(f"adb {' '.join(args)} failed: {msg}")
    return result


def wait_for_suite_results(
    device: Optional[str],
    expected_count: int,
    out_dir: Path,
    timeout_sec: int,
    poll_sec: int = 5,
) -> list:
    tmp_path = out_dir / "_benchmark_results_tmp.json"
    deadline = time.time() + timeout_sec

    while time.time() < deadline:
        pull = adb(device, "pull", DEVICE_RESULTS_JSON, str(tmp_path), timeout=30)
        if pull.returncode == 0 and tmp_path.exists():
            try:
                rows = json.loads(tmp_path.read_text(encoding="utf-8"))
                if isinstance(rows, list) and len(rows) == expected_count:
                    return rows
            except Exception:
                pass
        time.sleep(poll_sec)

    raise TimeoutError(
        f"Timed out waiting for benchmark results ({expected_count} configs) at {DEVICE_RESULTS_JSON}"
    )


def write_report_html(path: Path, metadata_json_name: str, raw_json_name: str, app_html_name: Optional[str]) -> None:
    app_html_link = (
        f'<li><a href="{app_html_name}">App-generated benchmark_report.html</a></li>'
        if app_html_name
        else "<li>App-generated benchmark_report.html: not available</li>"
    )
    html = f"""<!DOCTYPE html>
<html lang=\"en\">
<head>
  <meta charset=\"utf-8\">
  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">
  <title>NeonVoid Benchmark Artifacts</title>
  <style>
    body {{ font-family: sans-serif; margin: 20px; }}
    code {{ background: #f3f3f3; padding: 2px 4px; }}
  </style>
</head>
<body>
  <h1>NeonVoid Benchmark Artifacts</h1>
  <p>This report links to the JSON used for regression analysis.</p>
  <ul>
    <li><a href=\"{metadata_json_name}\">Metadata results JSON</a></li>
    <li><a href=\"{raw_json_name}\">Raw benchmark results JSON</a></li>
    {app_html_link}
  </ul>
</body>
</html>
"""
    path.write_text(html, encoding="utf-8")


def main() -> None:
    import argparse

    parser = argparse.ArgumentParser(description="Run app Benchmark Suite using canonical matrix asset")
    parser.add_argument("--device", type=str, default=None, help="ADB device serial/IP:PORT")
    parser.add_argument("--dry-run", action="store_true", help="Only print canonical matrix summary")
    parser.add_argument("--timeout", type=int, default=1200, help="Max seconds to wait for suite completion")
    args = parser.parse_args()

    matrix = load_matrix(MATRIX_PATH)
    matrix_configs = matrix.get("configs", [])
    expected_count = len(matrix_configs)

    if args.dry_run:
        print(f"Matrix file: {MATRIX_PATH}")
        print(f"Matrix config count: {expected_count}")
        defaults = matrix.get("defaults", {})
        print(f"Defaults: framesPerRun={defaults.get('framesPerRun')}, multiplierIndex={defaults.get('multiplierIndex')}")
        return

    timestamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%SZ")
    out_dir = OUT_ROOT / timestamp
    out_dir.mkdir(parents=True, exist_ok=True)

    serial = detect_device_serial(args.device)
    if serial is None:
        raise RuntimeError("Unable to determine target device serial. Pass --device explicitly.")

    # Clean old files on device to avoid stale reads.
    adb(serial, "shell", "rm", "-f", DEVICE_RESULTS_JSON, DEVICE_RESULTS_HTML, timeout=30)
    run_or_raise(serial, "shell", "am", "force-stop", PACKAGE, timeout=30)

    # Trigger in-app benchmark suite (app uses the same matrix asset).
    run_or_raise(
        serial,
        "shell",
        "am",
        "start",
        "-n",
        f"{PACKAGE}/{ACTIVITY}",
        "--ez",
        "run_benchmark_suite",
        "true",
        timeout=30,
    )

    rows = wait_for_suite_results(serial, expected_count=expected_count, out_dir=out_dir, timeout_sec=args.timeout)

    raw_json_path = out_dir / "benchmark_results.raw.json"
    raw_json_path.write_text(json.dumps(rows, ensure_ascii=False), encoding="utf-8")

    app_html_path = out_dir / "benchmark_report.app.html"
    pulled_html = adb(serial, "pull", DEVICE_RESULTS_HTML, str(app_html_path), timeout=30)
    app_html_name = app_html_path.name if pulled_html.returncode == 0 and app_html_path.exists() else None

    metadata = {
        "timestampUtc": datetime.now(timezone.utc).isoformat(),
        "gitCommit": get_git_commit(),
        "device": {
            "requested": args.device,
            "serial": serial,
        },
        "appVersion": get_app_version(serial),
        "matrix": {
            "path": str(MATRIX_PATH.relative_to(PROJECT_ROOT)).replace("\\", "/"),
            "schemaVersion": matrix.get("schemaVersion"),
            "defaults": matrix.get("defaults", {}),
            "expectedConfigCount": expected_count,
        },
        "resultsCount": len(rows),
        "rawResultsJson": raw_json_path.name,
        "results": rows,
    }

    results_path = out_dir / "results.json"
    results_path.write_text(json.dumps(metadata, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    report_path = out_dir / "report.html"
    write_report_html(report_path, metadata_json_name=results_path.name, raw_json_name=raw_json_path.name, app_html_name=app_html_name)

    print("Done. Metadata results:", results_path)
    print("Report:", report_path)


if __name__ == "__main__":
    main()
