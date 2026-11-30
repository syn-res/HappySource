"""Attempt the recovered Happy Wars native image in the existing test VM.

Usage: python -B work/codex/unpacked_executor/run.py [--runtime-smoke]
The native attempt is always reported separately from the optional source-built
runtime smoke test. Reports are saved under this directory's runs/ folder.
"""
from __future__ import annotations

import argparse
import base64
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import uuid

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[2]
RECOVERY = PROJECT / "work/codex/data_recovery_20261128"
IMAGE = PROJECT / "work/codex/unpack/HappyWars.analysis.pe"
EXPECTED_IMAGE = "67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa"
VBOX = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Oracle/VirtualBox/VBoxManage.exe"
PASSWORD = Path(os.environ["LOCALAPPDATA"]) / "RetroniumTest/Guest password.txt"
GUEST_BASE = r"C:\HW\Codex\UnpackedExecutor"
SHARE = r"\\vboxsvr\HappyWars"


def digest(path):
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


def save(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def ps_string(value):
    return "'" + str(value).replace("'", "''") + "'"


def vbox(*arguments, timeout=90):
    return subprocess.run([str(VBOX), *map(str, arguments)], capture_output=True,
                          encoding="utf-8", errors="replace", timeout=timeout)


def guest(vm, script, log, timeout=90):
    wrapped = "$ErrorActionPreference='Stop'\n" + script
    encoded = base64.b64encode(wrapped.encode("utf-16-le")).decode("ascii")
    result = vbox(
        "guestcontrol", vm, "run", "--username", "RetroniumTest", "--passwordfile", PASSWORD,
        "--timeout", str(timeout * 1000), "--exe",
        r"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe",
        "--wait-stdout", "--wait-stderr", "--", "powershell.exe",
        "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-EncodedCommand", encoded,
        timeout=timeout + 15,
    )
    log.write_text(result.stdout + result.stderr, encoding="utf-8")
    if result.returncode:
        raise RuntimeError(f"Guest command failed with {result.returncode}. See {log}")
    return result.stdout


def ready(vm, output):
    info = vbox("showvminfo", vm, "--machinereadable")
    if info.returncode:
        raise RuntimeError(info.stderr.strip())
    if 'VMState="running"' not in info.stdout:
        result = vbox("startvm", vm, "--type", "headless")
        if result.returncode:
            raise RuntimeError(result.stderr.strip())
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        try:
            guest(vm, "'Guest control ready'", output / "guest_ready.log", timeout=10)
            return
        except (RuntimeError, subprocess.TimeoutExpired):
            time.sleep(3)
    raise RuntimeError("Guest control did not become ready within 90 seconds")


def stage_inputs(output):
    if digest(IMAGE) != EXPECTED_IMAGE:
        raise ValueError("Recovered image differs from the independently verified recovery")
    inputs = output / "inputs"
    inputs.mkdir()
    originals = [IMAGE, PROJECT / "LauncherDll.dll", PROJECT / "steam_api.dll",
                 PROJECT / "sdkencryptedappticket.dll", PROJECT / "steam_appid.txt"]
    originals += [Path(os.environ["SystemRoot"]) / "SysWOW64" / name
                  for name in ("d3dx9_43.dll", "XINPUT1_3.dll", "X3DAudio1_7.dll")]
    records = []
    for source in originals:
        name = "HappyWars.exe" if source == IMAGE else source.name
        shutil.copy2(source, inputs / name)
        checksum = digest(source)
        if digest(inputs / name) != checksum:
            raise ValueError(f"Staged bytes differ for {source}")
        records.append({"source": str(source), "staged": name, "sha256": checksum})
    save(output / "input_manifest.json", records)
    return records


def retrieve(vm, guest_directory, output):
    artifacts = ("run_report.json", "stdout.log", "stderr.log", "window.png", "match.bmp", "profile.json")
    for name in artifacts:
        result = vbox("guestcontrol", vm, "copyfrom", "--username", "RetroniumTest",
                      "--passwordfile", PASSWORD, guest_directory + "\\" + name, output / name)
        if result.returncode and name == "run_report.json":
            raise RuntimeError(f"Could not retrieve the native report: {result.stderr}")
    return json.loads((output / "run_report.json").read_text(encoding="utf-8-sig"))


def outcome(report):
    if report.get("launch_error"):
        return "launch_error"
    code = report.get("exit_code_hex", "").lower()
    known = {"0xc0000135": "missing_dependency", "0xc000007b": "invalid_image_or_architecture",
             "0xc0000139": "missing_import_entrypoint", "0xc0000142": "dll_initialization_failed",
             "0xc0000005": "access_violation", "0xc000001d": "illegal_instruction"}
    if code in known:
        return known[code]
    if report.get("timed_out"):
        return "window_observed_at_deadline" if report.get("window_observed") else "alive_without_observed_window"
    return "normal_exit" if code == "0x00000000" else "nonzero_exit"


def smoke_evidence(directory, report):
    stdout = (directory / "stdout.log").read_text("utf-8", errors="replace")
    screenshot = directory / "match.bmp"
    checks = {
        "exit_zero": report.get("exit_code") == 0,
        "original_hud_loaded": "play: original HUD UI_NewHUD/HUD.sgfx" in stdout,
        "simulation_completed": "test-match: still running after 5.0s" in stdout,
        "screenshot_saved": screenshot.is_file() and screenshot.read_bytes()[:2] == b"BM",
    }
    return {"passed": all(checks.values()), "checks": checks}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vm", default="HappyWars Rebuild")
    parser.add_argument("--timeout", type=int, default=30, choices=range(1, 601), metavar="SECONDS")
    parser.add_argument("--runtime-smoke", action="store_true",
                        help="Also test the separately source-built VM runtime with the same assets")
    args = parser.parse_args()
    run_id = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ") + "-" + uuid.uuid4().hex[:8]
    output = HERE / "runs" / run_id
    output.mkdir(parents=True)
    summary = {"run_id": run_id, "vm": args.vm, "status": "preparing",
               "primary_target": "unpacked_native", "image_sha256": EXPECTED_IMAGE,
               "assets": str(RECOVERY / "Data"), "native_gameplay_verified": False}
    try:
        if not VBOX.is_file() or not PASSWORD.is_file():
            raise FileNotFoundError("VirtualBox and the existing VM account credential file are required")
        records = stage_inputs(output)
        ready(args.vm, output)
        manifest = RECOVERY / "manifest.json"
        dataset_id = digest(manifest)
        guest_directory = GUEST_BASE + "\\" + run_id
        host_share = SHARE + "\\" + output.relative_to(PROJECT).as_posix().replace("/", "\\")
        recovery_share = SHARE + r"\work\codex\data_recovery_20261128"
        prepare = (HERE / "guest-stage.ps1").read_text("utf-8")
        # Parameters are inserted only as escaped PowerShell literal strings.
        script = ("& {\n" + prepare + "\n} -RunDirectory " + ps_string(guest_directory)
                  + " -HostRunShare " + ps_string(host_share)
                  + " -RecoveryShare " + ps_string(recovery_share)
                  + " -DatasetId " + ps_string(dataset_id))
        print(f"Staging verified assets in {args.vm}; report directory {output}", flush=True)
        guest(args.vm, script, output / "staging.log", timeout=1200)
        request = {
            "schema_version": 1, "target": "unpacked_native",
            "executable": guest_directory + r"\HappyWars.exe",
            "expected_sha256": EXPECTED_IMAGE, "working_directory": guest_directory,
            "data_root": guest_directory + r"\Data", "arguments": [],
            "timeout_seconds": args.timeout, "poll_interval_ms": 250, "screenshot": True,
        }
        save(output / "request.json", request)
        script = ("Copy-Item -LiteralPath " + ps_string(host_share + r"\request.json")
                  + " -Destination " + ps_string(guest_directory + r"\request.json") + "\n& "
                  + ps_string(SHARE + r"\work\codex\unpacked_executor\guest-execute.ps1")
                  + " -RequestPath " + ps_string(guest_directory + r"\request.json"))
        print("Attempting the unchanged recovered native image", flush=True)
        try:
            guest(args.vm, script, output / "execution.log", timeout=args.timeout + 60)
        except RuntimeError:
            # A failed launch still produces the requested diagnostic report.
            pass
        native = retrieve(args.vm, guest_directory, output)
        summary["native_result"] = outcome(native)
        summary["native_report"] = str(output / "run_report.json")
        summary["status"] = "attempt_completed"
        if args.runtime_smoke:
            runtime_dir = GUEST_BASE + "\\" + run_id + "-runtime"
            smoke = output / "runtime"
            smoke.mkdir()
            request.update(
                target="source_built_reconstruction",
                executable=runtime_dir + r"\hwrt.exe", working_directory=runtime_dir,
                data_root=guest_directory + r"\Data", timeout_seconds=max(args.timeout, 60),
                arguments=[guest_directory + r"\Data\stage\mini\sligB.bres",
                           "--data", guest_directory + r"\Data", "--play", "--class", "warrior",
                           "--countdown", "0", "--test-match", "5", "--test-match-log", "1",
                           "--size", "640x360", "--screenshot", runtime_dir + r"\match.bmp",
                           "--save-file", runtime_dir + r"\profile.json"],
            )
            runtime_script = (
                "New-Item -ItemType Directory -Path " + ps_string(runtime_dir) + " | Out-Null\n"
                "$exe=" + ps_string(runtime_dir + r"\hwrt.exe") + "\n"
                "Copy-Item -LiteralPath " + ps_string(r"C:\HW\HappyWars\build\vm\Release\hwrt.exe") + " -Destination $exe\n"
                "$hash=(Get-FileHash -LiteralPath $exe).Hash.ToLowerInvariant()\n"
                + "$request=" + ps_string(json.dumps(request)) + " | ConvertFrom-Json\n"
                "$request.expected_sha256=$hash\n"
                "$request | ConvertTo-Json -Depth 8 | Set-Content -Encoding UTF8 -LiteralPath "
                + ps_string(runtime_dir + r"\request.json") + "\n& "
                + ps_string(SHARE + r"\work\codex\unpacked_executor\guest-execute.ps1")
                + " -RequestPath " + ps_string(runtime_dir + r"\request.json")
            )
            print("Testing the separate source-built runtime with the recovered assets", flush=True)
            try:
                guest(args.vm, runtime_script, smoke / "execution.log", timeout=max(args.timeout, 60) + 60)
                runtime = retrieve(args.vm, runtime_dir, smoke)
                summary["runtime_result"] = outcome(runtime)
                summary["runtime_image_sha256"] = runtime["executable_sha256"]
                summary["runtime_smoke"] = smoke_evidence(smoke, runtime)
            except RuntimeError as error:
                summary["runtime_error"] = str(error)
        for row in records:
            if digest(Path(row["source"])) != row["sha256"]:
                raise ValueError(f"Source changed during execution: {row['source']}")
        summary["source_inputs_preserved"] = True
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        summary["status"] = "executor_failed"
        summary["error"] = str(error)
    save(output / "summary.json", summary)
    print(json.dumps(summary, indent=2), flush=True)
    if summary["status"] != "attempt_completed":
        return 2
    return 0 if summary["native_result"] == "window_observed_at_deadline" else 1


if __name__ == "__main__":
    raise SystemExit(main())
