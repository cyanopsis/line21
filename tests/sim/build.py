#!/usr/bin/env python3
"""Builds the simulator with the computer's own gcc: the firmware's modules as they are, and tests/sim around them.

    python3 tests/sim/build.py <folder> [--check]     makes <folder>/sim (--check: with gcc's memory and overflow checks)

What line21.c itself decides (the disc picture, the CC status, the status dot) cannot be built on a computer, since the rest of
that file is hardware. Those parts are cut out of line21.c here. If line21.c has changed so that a part is not found, the
build stops and says which one: then update PARTS.
"""
import concurrent.futures
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FIRMWARE = "biphase cc disc_log files ir_decode magic menu player selftest settings srt text web".split()
OWN = "sim sim_deck sim_net".split()

# file: (what, first line starts with, last line starts with), the last line included
PARTS = {
    "line21_parts.h": [
        ("the search for CC", "#define SEARCH_LOOPS", "#define CC_GONE_US"),
        ("the disc picture's limits", "#define PIC_FIELDS", "#define SYNC_GONE_US"),
        ("status_t", "typedef struct {\n    float hz, lines;", "} status_t;"),
        ("the CC status and the status dot", "#define CC_WINDOW_S", "const char *log_rv_text"),
    ],
    "line21_picture.h": [("the disc picture in a field", "                bool white_bits", "                field.disc_picture")],
    "line21_nosync.h": [("no sync", "        if (!sync_gone && t_field", "        }")],
}

def cut(source, what, first, last):
    a = source.find("\n" + first)
    b = source.find("\n" + last, a + 1) if a >= 0 else -1
    if a < 0 or b < 0:
        sys.exit("tests/sim/build.py: %s was not found in line21.c. Update PARTS." % what)
    return source[a + 1:source.index("\n", b + 1) + 1]

def build(folder, check=False):
    """Returns (the program, compiler output)."""
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(ROOT, "line21.c"), encoding="utf-8") as f:
        source = f.read()
    for name, parts in PARTS.items():
        with open(os.path.join(folder, name), "w", encoding="utf-8") as f:
            f.write("// Cut out of line21.c by tests/sim/build.py\n" + "".join(cut(source, *p) for p in parts))
    inc = ["-I" + p for p in (folder, HERE, os.path.join(HERE, "stubs"), os.path.join(ROOT, "tests", "stubs"), os.path.join(ROOT, "tests"), ROOT)]
    flags = ["-O1", "-g", "-D_GNU_SOURCE", "-Wall", "-Wextra"] + (["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"] if check else [])
    # RAM's size, for the System figures; pointers are 64 bits here, so a cast of a firmware address warns
    firmware = ["-DSRAM_BASE=0x20000000u", "-DSRAM_END=0x20082000u", "-Wno-pointer-to-int-cast", "-Wno-format-truncation", "-include", "stdio.h",
                "-include", os.path.join(HERE, "stubs", "sim_printf.h")]
    jobs = [(os.path.join(ROOT, n + ".c"), firmware) for n in FIRMWARE] + [(os.path.join(HERE, n + ".c"), []) for n in OWN]
    jobs.append((os.path.join(ROOT, "tests", "flash_sim.c"), ["-Dtime_us_64=flash_sim_time_unused"]))   # the clock is sim.c's
    def one(job):
        obj = os.path.join(folder, os.path.basename(job[0])[:-2] + ".o")
        r = subprocess.run(["gcc", "-c"] + flags + inc + job[1] + ["-o", obj, job[0]], capture_output=True, text=True)
        return obj, r.returncode, r.stderr
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        done = list(pool.map(one, jobs))
    out = "".join(d[2] for d in done)
    exe = os.path.join(folder, "sim")
    if any(d[1] for d in done):
        return None, out
    # settings_load checks that the firmware fits in its half of the flash: here it ends 4 kB in
    end = ["-no-pie", "-Wl,--defsym=__flash_binary_end=sim_flash-0x3ff000"]
    r = subprocess.run(["gcc"] + flags + end + ["-o", exe] + [d[0] for d in done] + ["-lm"], capture_output=True, text=True)
    return (None if r.returncode else exe), out + r.stderr

if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--check"]
    if len(args) != 1:
        sys.exit(__doc__)
    program, output = build(os.path.abspath(args[0]), "--check" in sys.argv)
    print(output, end="")
    print("built " + program if program else "does not build")
    sys.exit(0 if program else 1)
