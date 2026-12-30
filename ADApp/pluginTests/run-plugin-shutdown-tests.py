"""Run each plugin lifecycle in a fresh process with temporary output files."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("program", type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    program = args.program.resolve()
    plugins = subprocess.check_output([str(program), "--list"], text=True, timeout=15).split()
    results = []
    for plugin in plugins:
        modes = ["live", "stopped", "source-first", "disabled", "blocking-stopped", "queued"]
        if plugin in ("process", "timeseries"):
            modes += ["cache-stopped"]
        if plugin.startswith("file"):
            modes += ["capture", "capture-source-first"]
        if plugin in ("file-hdf5", "file-netcdf", "file-tiff", "file-jpeg", "file-nexus", "file-magick"):
            modes += ["stream", "stream-queued", "stream-stopped"]
        for mode in modes:
            with tempfile.TemporaryDirectory(prefix="adcore-shutdown-") as directory:
                try:
                    run = subprocess.run([str(program), plugin, mode], cwd=directory,
                                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                         text=True, timeout=15)
                    passed = run.returncode == 0 and "PASS:" in run.stdout
                    output = run.stdout
                    code = run.returncode
                except subprocess.TimeoutExpired as error:
                    passed, code = False, "timeout"
                    output = error.stdout or b""
                    if isinstance(output, bytes):
                        output = output.decode(errors="replace")
            results.append(dict(plugin=plugin, mode=mode, passed=passed, exit=code, output=output))
            if not passed:
                print(f"FAIL: {plugin} {mode}\n{output}", flush=True)
        count = sum(row["passed"] for row in results if row["plugin"] == plugin)
        print(f"{plugin}: {count}/{len(modes)} passed", flush=True)
    if args.report:
        args.report.write_text(json.dumps(results, indent=2) + "\n")
    passed = sum(row["passed"] for row in results)
    print(f"Plugin shutdown matrix: {passed}/{len(results)} passed", flush=True)
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
