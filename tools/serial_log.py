#!/usr/bin/env python3
"""Record the Line21 box's USB serial output to a log file.

Replaces the Serial Monitor in VS Code during tests: every line from the box
is shown in the terminal and written to logs/<date>_<time>.txt with the
computer's time in front of it. The log can then be read straight from the
logs folder instead of being copied by hand.

Usage (from the repo folder):
    python tools/serial_log.py              finds the Pico by itself
    python tools/serial_log.py --port COM5  uses a given port
    python tools/serial_log.py --list       lists the serial ports

While it runs:
    Type a note and press Enter: it is written to the log as a NOTE line,
    for example "pressed Play" or "jump to chapter 12".
    Ctrl+C stops the recording.

The box may restart (new firmware, the reset button, USB out and in). The
script waits and reconnects by itself and writes a line about it in the log.

Only one program can have the port open at a time on Windows: close the
Serial Monitor in VS Code first. Keep the logs in the logs folder.

Needs pyserial:  python -m pip install pyserial

The logs folder is in .gitignore. A log can hold caption text from
commercial films, so logs must never be committed.
"""
import argparse
import datetime
import os
import queue
import sys
import threading
import time

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    sys.exit("pyserial is missing. Install it with:  python -m pip install pyserial")

PICO_VID = 0x2E8A          # Raspberry Pi
PICO_PID = 0x0009          # Pico SDK stdio over USB
RETRY_S = 0.2              # how often to look for the box: the first lines come 2 s after a restart
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def now_text():
    return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]


def find_pico():
    """(port, warning) for the Pico's USB serial port, or (None, None).
    A Pico running the SDK's USB stdio is preferred over other Raspberry Pi
    devices (a Debug Probe has the same vendor ID)."""
    ports = [p for p in serial.tools.list_ports.comports() if p.vid == PICO_VID]
    stdio = [p for p in ports if p.pid == PICO_PID] or ports
    if not stdio:
        return None, None
    warning = None
    if len(stdio) > 1:
        warning = ("several Pico ports found (" + ", ".join(p.device for p in stdio)
                   + "): using " + stdio[0].device + ", choose another with --port")
    return stdio[0].device, warning


def list_ports():
    ports = list(serial.tools.list_ports.comports())
    if not ports:
        print("No serial ports found.")
    for p in ports:
        vid = f"{p.vid:04X}" if p.vid is not None else "----"
        mark = "  <- Pico" if p.vid == PICO_VID else ""
        print(f"{p.device:12} VID {vid}  {p.description}{mark}")


def show(line):
    try:
        print(line, flush=True)
    except UnicodeEncodeError:          # output redirected to a file in another code page
        print(line.encode("ascii", "backslashreplace").decode("ascii"), flush=True)


class Log:
    """The log file. Lines from the box and from the keyboard are written
    from two threads, so writing is locked. The terminal is written by a
    thread of its own, so that a paused console window (a click in it on
    Windows) never stops the reading of the port: the box would then wait
    up to 2 ms on every printout."""

    def __init__(self, folder):
        os.makedirs(folder, exist_ok=True)
        stamp = datetime.datetime.now().strftime("%Y-%m-%d_%H%M%S")
        self.path = os.path.join(folder, stamp + ".txt")
        self.f = open(self.path, "a", encoding="utf-8", newline="\n")
        self.lock = threading.Lock()
        self.screen = queue.Queue()
        self.closed = False
        threading.Thread(target=self._show_lines, daemon=True).start()

    def _show_lines(self):
        while True:
            show(self.screen.get())

    def write(self, text, on_screen=True):
        line = f"{now_text()}  {text}"
        with self.lock:
            if self.closed:
                return
            self.f.write(line + "\n")
            self.f.flush()
        if on_screen:
            self.screen.put(line)

    def close(self):
        with self.lock:
            self.closed = True
            self.f.close()
        time.sleep(0.1)                 # let the terminal catch up


def read_notes(log, stop):
    """Each line typed in the terminal becomes a NOTE line in the log."""
    while not stop.is_set():
        try:
            text = input()
        except (EOFError, KeyboardInterrupt):
            return
        text = text.strip()
        if text:
            log.write("NOTE: " + text)


def decode(raw):
    # File names in CP1252 stay readable as \xNN instead of becoming ?
    return raw.decode("utf-8", errors="backslashreplace")


def record(port_arg, log, stop):
    connected_once = False
    last_state = None               # the last waiting message, written once until it changes

    def state(text):
        nonlocal last_state
        if text != last_state:
            log.write(text)
            last_state = text

    while not stop.is_set():
        if port_arg:
            port, warning = port_arg, None
        else:
            port, warning = find_pico()
        if not port:
            state("--- waiting for the box (no Pico found) ---")
            time.sleep(RETRY_S)
            continue
        try:
            ser = serial.Serial(port, 115200, timeout=0.2)
        except serial.SerialException as e:
            state(f"--- cannot open {port}: {e} ---")
            time.sleep(RETRY_S)
            continue
        last_state = None
        if warning:
            log.write("--- " + warning + " ---")
        log.write(f"--- {'reconnected to' if connected_once else 'connected to'} {port} ---")
        connected_once = True
        pending = b""
        try:
            while not stop.is_set():
                # Read what has arrived (at least one byte, at most 0.2 s wait),
                # so that every line gets the time it came, not the time of a block
                data = ser.read(ser.in_waiting or 1)
                if not data:
                    continue
                pending += data
                while b"\n" in pending:
                    raw, pending = pending.split(b"\n", 1)
                    log.write(decode(raw.rstrip(b"\r")))
        except (serial.SerialException, OSError):
            if pending:
                log.write(decode(pending))
            log.write("--- the box went away (restart or USB out) ---")
        finally:
            try:
                ser.close()
            except Exception:
                pass


def main():
    ap = argparse.ArgumentParser(description="Record the Line21 box's USB serial output.")
    ap.add_argument("--port", help="serial port, for example COM5 (default: find the Pico)")
    ap.add_argument("--list", action="store_true", help="list serial ports and stop")
    ap.add_argument("--folder", default=os.path.join(REPO, "logs"),
                    help="folder for the log files (default: logs in the repo)")
    a = ap.parse_args()
    if a.list:
        list_ports()
        return

    log = Log(a.folder)
    print(f"Logging to {log.path}")
    print("Type a note and press Enter to mark the log. Ctrl+C stops.")
    log.write("--- serial_log.py started ---", on_screen=False)
    stop = threading.Event()
    threading.Thread(target=read_notes, args=(log, stop), daemon=True).start()
    try:
        record(a.port, log, stop)
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        log.write("--- serial_log.py stopped ---")
        log.close()
        show(f"Saved: {log.path}")


if __name__ == "__main__":
    main()
