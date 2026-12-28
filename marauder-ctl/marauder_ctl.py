#!/usr/bin/env python3
"""marauder_ctl - a small serial controller for the ESP32 Marauder CLI.

What it does
------------
- Scans for access points and shows the list the device holds in RAM.
- Keeps your own target list on this computer (by SSID), since the device
  forgets its AP list and selections the moment it loses power.
- Re-applies your targets after a scan: it matches by SSID and sends the
  right `select -a <indices>` for the current scan.
- Turns the persistent deauth flags on or off (these the device remembers).
- Launches a targeted EAPOL/PMKID capture (active-list mode).

The device talks plain text at 115200 baud over its USB serial port. There is
no Bluetooth control path in the firmware, so this is USB only (that includes
Android over a USB-OTG cable).

Persistence, so it is not a surprise:
- Target SSIDs:        kept here, in the targets file (survives anything).
- Device AP list:      RAM only, gone on unplug and rebuilt on every scan.
- Device selections:   RAM only, gone on unplug.
- Deauth flags:        saved in the device's flash, survive unplug.

Usage:
    ./marauder_ctl.py                 # autodetect the port, open the menu
    ./marauder_ctl.py --port /dev/ttyUSB0
    ./marauder_ctl.py --targets my_targets.json

Needs: pip install pyserial
"""

import argparse
import json
import os
import re
import sys
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    sys.exit("pyserial is required: pip install pyserial")


# A line from `list -a` looks like:  [3][CH:6] MyNetwork -54 (selected)
# ESSID may contain spaces and may be empty (hidden networks).
_LIST_RE = re.compile(r"^\[(\d+)\]\[CH:(\d+)\]\s?(.*)$")


class AP:
    __slots__ = ("index", "channel", "ssid", "rssi", "selected")

    def __init__(self, index, channel, ssid, rssi, selected):
        self.index = index
        self.channel = channel
        self.ssid = ssid
        self.rssi = rssi
        self.selected = selected

    def label(self):
        return self.ssid if self.ssid else "<hidden>"


def parse_list_line(line):
    """Parse one `list -a` row into an AP, or return None if it isn't one."""
    m = _LIST_RE.match(line.strip())
    if not m:
        return None
    index = int(m.group(1))
    channel = int(m.group(2))
    rest = m.group(3).rstrip()

    selected = rest.endswith("(selected)")
    if selected:
        rest = rest[: -len("(selected)")].rstrip()

    # The RSSI is the last whitespace-separated token; the SSID is the rest.
    rssi = None
    ssid = rest
    if " " in rest or rest.lstrip("-").isdigit():
        head, _, tail = rest.rpartition(" ")
        try:
            rssi = int(tail)
            ssid = head.strip()
        except ValueError:
            # No trailing integer; treat the whole thing as the SSID.
            ssid = rest
    return AP(index, channel, ssid, rssi, selected)


class Marauder:
    def __init__(self, port, baud=115200, verbose=False):
        self.verbose = verbose
        self.ser = serial.Serial(port, baud, timeout=0.2)
        time.sleep(0.3)
        self.ser.reset_input_buffer()

    def close(self):
        try:
            self.ser.close()
        except Exception:
            pass

    def send(self, cmd, settle=0.15):
        """Send one command line to the device."""
        if self.verbose:
            print(f"  >> {cmd}")
        self.ser.reset_input_buffer()
        self.ser.write((cmd + "\n").encode("utf-8", "replace"))
        self.ser.flush()
        time.sleep(settle)

    def read_reply(self, total_timeout=4.0, quiet_gap=0.5):
        """Read output until the device goes quiet or the timeout is hit.

        The firmware prints a '> ' prompt after each command; we stop on that
        or after `quiet_gap` seconds with no new bytes.
        """
        lines = []
        buf = ""
        deadline = time.time() + total_timeout
        last_data = time.time()
        while time.time() < deadline:
            chunk = self.ser.read(256).decode("utf-8", "replace")
            if chunk:
                last_data = time.time()
                buf += chunk
                while "\n" in buf:
                    line, buf = buf.split("\n", 1)
                    line = line.rstrip("\r")
                    if self.verbose and line:
                        print(f"  << {line}")
                    lines.append(line)
                if buf.strip() == ">":
                    break
            else:
                if time.time() - last_data > quiet_gap:
                    break
        if buf.strip() and buf.strip() != ">":
            lines.append(buf.strip())
        return lines

    def command(self, cmd, total_timeout=4.0):
        self.send(cmd)
        return self.read_reply(total_timeout=total_timeout)

    def scan_aps(self, dwell=6.0):
        """Run an AP scan for `dwell` seconds, then read the list back."""
        print(f"Scanning for access points ({dwell:.0f}s)...")
        self.send("scanall")
        time.sleep(dwell)
        self.send("stopscan")
        time.sleep(0.5)
        lines = self.command("list -a", total_timeout=6.0)
        aps = []
        for line in lines:
            ap = parse_list_line(line)
            if ap is not None:
                aps.append(ap)
        return aps

    def select_indices(self, indices):
        if not indices:
            return
        self.command("select -a " + ",".join(str(i) for i in indices))

    def set_deauth(self, enabled):
        """Set the persistent deauth flags (survive a power cycle)."""
        state = "enable" if enabled else "disable"
        self.command(f"settings -s ForcePMKID {state}")
        self.command(f"settings -s EPDeauth {state}")

    def start_capture(self, deauth, channel=None):
        cmd = "sniffpmkid"
        if deauth:
            cmd += " -d -l"       # active, selected targets only
        if channel:
            cmd += f" -c {int(channel)}"
        self.send(cmd)
        return cmd

    def stop(self):
        self.command("stopscan")


def autodetect_port():
    """Find a likely USB-serial adapter (CP210x / CH340 / FTDI)."""
    candidates = []
    for p in list_ports.comports():
        text = f"{p.description} {p.manufacturer or ''} {p.hwid}".lower()
        if any(k in text for k in ("cp210", "ch340", "ch910", "ftdi", "silicon labs", "usb serial", "usb-serial")):
            candidates.append(p.device)
    if not candidates:
        # Fall back to any ttyUSB/ttyACM.
        for p in list_ports.comports():
            if "ttyusb" in p.device.lower() or "ttyacm" in p.device.lower():
                candidates.append(p.device)
    return candidates[0] if candidates else None


class Targets:
    """Your saved target SSIDs, kept on this computer."""

    def __init__(self, path):
        self.path = path
        self.ssids = []
        self.load()

    def load(self):
        if os.path.exists(self.path):
            try:
                with open(self.path) as f:
                    data = json.load(f)
                self.ssids = list(dict.fromkeys(data.get("ssids", [])))
            except (json.JSONDecodeError, OSError) as e:
                print(f"Could not read targets file ({e}); starting empty.")

    def save(self):
        os.makedirs(os.path.dirname(os.path.abspath(self.path)), exist_ok=True)
        with open(self.path, "w") as f:
            json.dump({"ssids": self.ssids}, f, indent=2)

    def add(self, ssid):
        if ssid and ssid not in self.ssids:
            self.ssids.append(ssid)
            self.save()
            return True
        return False

    def remove_at(self, n):
        if 0 <= n < len(self.ssids):
            ssid = self.ssids.pop(n)
            self.save()
            return ssid
        return None


HELP = """
Commands:
  scan                 scan for APs and show them
  list                 show the last scan again
  targets              show your saved target SSIDs
  add <n> [n...]       add scan rows (by their number) to your targets
  addname <ssid>       add a target SSID by name
  rm <n>               remove target number n from your saved list
  apply                rescan and select every target found this scan
  deauth on|off        set the persistent deauth flags on the device
  capture [channel]    start targeted EAPOL capture (optionally pin a channel)
  stop                 stop the current scan/capture
  raw <command>        send a raw CLI command to the device
  help                 this help
  quit                 exit (leaves the device as-is)
"""


def print_aps(aps, targets):
    if not aps:
        print("No APs. Run 'scan' first.")
        return
    tset = set(targets.ssids)
    print(f"\n{'#':>3}  {'idx':>3}  {'ch':>3}  {'rssi':>5}  sel  tgt  SSID")
    for row, ap in enumerate(aps):
        mark_sel = "*" if ap.selected else " "
        mark_tgt = "T" if ap.ssid in tset else " "
        rssi = "" if ap.rssi is None else str(ap.rssi)
        print(f"{row:>3}  {ap.index:>3}  {ap.channel:>3}  {rssi:>5}   {mark_sel}    {mark_tgt}   {ap.label()}")
    print()


def repl(dev, targets):
    last_aps = []
    print(HELP)
    while True:
        try:
            raw = input("marauder> ").strip()
        except (EOFError, KeyboardInterrupt):
            print()
            break
        if not raw:
            continue
        parts = raw.split()
        cmd, args = parts[0].lower(), parts[1:]

        if cmd in ("quit", "exit", "q"):
            break
        elif cmd == "help":
            print(HELP)
        elif cmd == "scan":
            last_aps = dev.scan_aps()
            print_aps(last_aps, targets)
        elif cmd == "list":
            print_aps(last_aps, targets)
        elif cmd == "targets":
            if not targets.ssids:
                print("No saved targets. Use 'add' or 'addname'.")
            else:
                for i, s in enumerate(targets.ssids):
                    print(f"  {i}: {s or '<hidden/empty>'}")
        elif cmd == "add":
            if not last_aps:
                print("Run 'scan' first.")
                continue
            added = 0
            for a in args:
                if a.isdigit() and int(a) < len(last_aps):
                    ssid = last_aps[int(a)].ssid
                    if not ssid:
                        print(f"  row {a} has no SSID (hidden); can't match it later — skipped")
                        continue
                    if targets.add(ssid):
                        print(f"  added: {ssid}")
                        added += 1
                else:
                    print(f"  not a valid row number: {a}")
            if added:
                print(f"{added} target(s) saved to {targets.path}")
        elif cmd == "addname":
            ssid = raw.split(" ", 1)[1].strip() if len(parts) > 1 else ""
            if targets.add(ssid):
                print(f"  added: {ssid}")
            else:
                print("  nothing added (empty or already present)")
        elif cmd == "rm":
            if args and args[0].isdigit():
                removed = targets.remove_at(int(args[0]))
                print(f"  removed: {removed}" if removed else "  no such target")
            else:
                print("  usage: rm <number>  (see 'targets')")
        elif cmd == "apply":
            last_aps = dev.scan_aps()
            tset = set(targets.ssids)
            hits = [ap for ap in last_aps if ap.ssid in tset]
            if not hits:
                print("None of your targets were seen in this scan.")
                print_aps(last_aps, targets)
                continue
            dev.select_indices([ap.index for ap in hits])
            print("Selected on device:")
            for ap in hits:
                print(f"  idx {ap.index}  ch {ap.channel}  {ap.label()}")
            print_aps(last_aps, targets)
        elif cmd == "deauth":
            if args and args[0].lower() in ("on", "off"):
                on = args[0].lower() == "on"
                dev.set_deauth(on)
                print(f"Deauth flags set {'ON' if on else 'OFF'} (saved in device flash).")
            else:
                print("  usage: deauth on|off")
        elif cmd == "capture":
            channel = args[0] if args and args[0].isdigit() else None
            tset = set(targets.ssids)
            selected = [ap for ap in last_aps if ap.selected]
            if not selected:
                print("No APs selected on the device. Run 'apply' first.")
                continue
            cmdline = dev.start_capture(deauth=True, channel=channel)
            print(f"Started: {cmdline}")
            print("Handshakes are written to eapol_*.pcap on the SD card.")
            print("Use 'stop' when done.")
        elif cmd == "stop":
            dev.stop()
            print("Stopped.")
        elif cmd == "raw":
            if len(parts) > 1:
                for line in dev.command(raw.split(" ", 1)[1]):
                    print(line)
            else:
                print("  usage: raw <command>")
        else:
            print(f"Unknown command: {cmd}  (type 'help')")


def main():
    ap = argparse.ArgumentParser(description="Serial controller for the ESP32 Marauder CLI.")
    ap.add_argument("--port", help="serial port (default: autodetect)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--targets", default="marauder_targets.json",
                    help="file for your saved target SSIDs")
    ap.add_argument("--verbose", "-v", action="store_true", help="echo serial traffic")
    ap.add_argument("--selftest", action="store_true", help="run the parser self-test and exit")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    port = args.port or autodetect_port()
    if not port:
        sys.exit("No serial port found. Plug in the Marauder, or pass --port.")
    print(f"Opening {port} at {args.baud} baud.")
    try:
        dev = Marauder(port, args.baud, verbose=args.verbose)
    except serial.SerialException as e:
        sys.exit(f"Could not open {port}: {e}")

    targets = Targets(args.targets)
    print(f"Targets file: {os.path.abspath(targets.path)} ({len(targets.ssids)} saved)")
    try:
        repl(dev, targets)
    finally:
        dev.close()
    print("Bye.")


def selftest():
    samples = [
        ("[0][CH:6] HomeNet -42", (0, 6, "HomeNet", -42, False)),
        ("[12][CH:11] My Cafe WiFi -71 (selected)", (12, 11, "My Cafe WiFi", -71, True)),
        ("[3][CH:1]  -88", (3, 1, "", -88, False)),
        ("[7][CH:149] Edge-5G -55", (7, 149, "Edge-5G", -55, False)),
        ("not an ap line", None),
    ]
    ok = True
    for line, expect in samples:
        ap = parse_list_line(line)
        got = None if ap is None else (ap.index, ap.channel, ap.ssid, ap.rssi, ap.selected)
        status = "ok" if got == expect else "FAIL"
        if got != expect:
            ok = False
        print(f"[{status}] {line!r} -> {got}")
    print("self-test passed" if ok else "self-test FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main() or 0)
