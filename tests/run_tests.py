#!/usr/bin/env python3
"""Line21's tests on a computer.

Builds each test with the computer's own gcc against the firmware's sources, runs it, and gives one answer:
exit code 0 when every test passed, 1 otherwise. Known faults are shown as KNOWN and do not fail the run (see
tests/files_power_test.c). Usage, from the repo's top folder:

    python3 tests/run_tests.py            the results
    python3 tests/run_tests.py -v         also everything each test printed

Needs gcc (not the ARM toolchain). Uses only made-up data from tests/data (make_synthetic.py, test.srt and
test-1252.srt): never anything from provfiler/.
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FLAGS = ["-O2", "-Wall", "-Wextra", "-I.", "-Itests/stubs", "-Itests"]
D = "tests/data/"

# name, sources, runs (arguments, text the output must hold)
TESTS = [
    ("cc", ["tools/cc_test.c", "cc.c"], [([], "All tests passed")]),
    ("parity", ["tools/parity_test.c"], [([], "0 errors")]),
    ("fieldpin", ["tools/fieldpin_test.c"], [([], "fieldpin: 0 errors")]),
    ("biphase", ["tools/biphase_test.c", "biphase.c", "cc.c"], [([], "biphase: 0 errors")]),
    ("ir", ["tools/ir_test.c", "ir_decode.c"], [([], "All tests passed")]),
    ("srt", ["tools/srt_test.c", "srt.c"], [
        ([D + "synthetic.srt"], "1374 captions, UTF-8"),
        ([D + "synthetic-1252.srt"], "200 captions, Windows-1252"),
        ([D + "test.srt"], "14 captions, UTF-8"),
        ([D + "test-1252.srt"], "7 captions, Windows-1252")]),
    ("magic", ["tools/magic_test.c", "magic.c"], [
        ([D + "synthetic-cc.srt", D + "synthetic.srt", "12.5"], "WRONG 0"),
        ([D + "synthetic-cc.srt", D + "synthetic.srt", "12.5", "1"], "WRONG 0"),
        # A four-hour film; the fingerprint alone (the start times come from the same file)
        ([D + "synthetic-4h-cc.srt", D + "synthetic-4h-cc.srt", "0", "1"], "Locked 150/150")]),
    ("files power loss", ["tests/files_power_test.c", "files.c", "magic.c", "srt.c", "tests/flash_sim.c"], [([], "OK:")]),
    ("settings power loss", ["tests/settings_power_test.c", "settings.c", "files.c", "magic.c", "srt.c", "tests/flash_sim.c"], [([], "OK:")]),
]

def main():
    verbose = "-v" in sys.argv
    os.chdir(ROOT)
    failed, warnings = 0, 0
    with tempfile.TemporaryDirectory() as tmp:
        for name, sources, runs in TESTS:
            exe = os.path.join(tmp, name.replace(" ", "_"))
            extra = ["-Wno-pointer-to-int-cast"] if "settings.c" in sources else []   # a firmware address check, host only
            b = subprocess.run(["gcc"] + FLAGS + extra + ["-o", exe] + sources + ["-lm"], capture_output=True, text=True)
            w = b.stderr.count("warning:")
            warnings += w
            if b.returncode:
                print("FAIL  %s: does not build\n%s" % (name, b.stderr))
                failed += 1
                continue
            if w:
                print("WARN  %s: %d compiler warnings\n%s" % (name, w, b.stderr if verbose else ""))
            for args, expect in runs:
                r = subprocess.run([exe] + args, capture_output=True, text=True, errors="replace")
                ok = r.returncode == 0 and expect in r.stdout
                label = name + (" " + " ".join(os.path.basename(a) for a in args) if args else "")
                print("%-5s %s" % ("PASS" if ok else "FAIL", label))
                lines = r.stdout.splitlines()
                for line in lines:
                    if verbose or line.startswith(("KNOWN", "FAIL", "  (")) or (not ok and line):
                        print("      " + line)
                if not ok:
                    failed += 1
                    if r.returncode and not lines:
                        print("      exit code %d, no output; %s" % (r.returncode, r.stderr.strip()))
    # The whole firmware against a made-up player (tests/sim/README.md)
    if sys.platform != "linux":
        print("SKIP  simulator (it needs Linux)")
    else:
        r = subprocess.run([sys.executable, os.path.join("tests", "sim", "scenarios.py")], capture_output=True, text=True, errors="replace")
        ok = r.returncode == 0 and "simulator:" in r.stdout
        print("%-5s simulator" % ("PASS" if ok else "FAIL"))
        for line in r.stdout.splitlines() + ([] if ok else r.stderr.splitlines()):
            if verbose or not ok or line.startswith(("KNOWN", "  (")):
                print("      " + line)
        failed += not ok
    print("\n%s: %d of %d test runs failed, %d compiler warnings" %
          ("FAILED" if failed else "ALL PASSED", failed, sum(len(t[2]) for t in TESTS) + (sys.platform == "linux"), warnings))
    return 1 if failed else 0

if __name__ == "__main__":
    sys.exit(main())
