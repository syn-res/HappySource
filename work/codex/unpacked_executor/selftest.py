"""Exercise exit-code capture, argument quoting, timeout cleanup and hash rejection."""
import json
import time

import run

results = []
fixture = r'''
public static class ExecutorFixture {
    public static int Main(string[] args) {
        if (args[0] == "wait") { System.Threading.Thread.Sleep(12000); return 0; }
        if (args.Length > 1) System.Console.WriteLine(args[1]);
        return int.Parse(args[0]);
    }
}
'''
for name, arguments, wrong_hash in [
    ("exit23", ["23", 'a "quoted" tail\\'], False),
    ("timeout", ["wait"], False),
    ("bad_hash", ["0"], True),
]:
    directory = run.GUEST_BASE + "\\selftest-" + str(time.time_ns()) + "-" + name
    request = {"schema_version": 1, "target": "executor_selftest",
               "executable": directory + "\\fixture.exe", "working_directory": directory,
               "arguments": arguments, "timeout_seconds": 2, "screenshot": False}
    script = "New-Item -ItemType Directory -Path " + run.ps_string(directory) + " | Out-Null\n"
    script += "$code=" + run.ps_string(fixture) + "\n"
    script += "Add-Type -TypeDefinition $code -OutputAssembly " + run.ps_string(request["executable"])
    script += " -OutputType ConsoleApplication\n"
    script += "$r=" + run.ps_string(json.dumps(request)) + " | ConvertFrom-Json\n"
    script += "$hash=(Get-FileHash -LiteralPath " + run.ps_string(request["executable"]) + ").Hash.ToLowerInvariant()\n"
    script += "$r | Add-Member -NotePropertyName expected_sha256 -NotePropertyValue "
    script += "('0'*64)\n" if wrong_hash else "$hash\n"
    script += "$r | ConvertTo-Json -Depth 5 | Set-Content -Encoding UTF8 -LiteralPath "
    script += run.ps_string(directory + "\\request.json") + "\n& "
    script += run.ps_string(run.SHARE + r"\work\codex\unpacked_executor\guest-execute.ps1")
    script += " -RequestPath " + run.ps_string(directory + "\\request.json")
    folder = run.HERE / "selftests" / (str(time.time_ns()) + "-" + name)
    folder.mkdir(parents=True)
    try:
        run.guest("HappyWars Rebuild", script, folder / "execution.log", timeout=35)
    except RuntimeError:
        pass
    report = run.retrieve("HappyWars Rebuild", directory, folder)
    if name == "exit23":
        assert report["exit_code"] == 23 and report["exit_code_hex"] == "0x00000017", report
        assert (folder / "stdout.log").read_text().strip() == arguments[1]
    if name == "timeout":
        assert report["timed_out"] and report["job_attached"] and not report.get("cleanup_error"), report
    if name == "bad_hash":
        assert report["attempt_result"] == "preflight_failed" and report["process_id"] is None, report
    results.append({"case": name, "passed": True, "result": report["attempt_result"]})
run.save(run.HERE / "selftest_results.json", results)
print(json.dumps(results, indent=2))
