#!/usr/bin/env python3
"""The PHY port's chip start on the BCM43602 against a macOS bus capture.

The capture holds repeated chip starts, so this script reads from it what the
other gates take as given, and prints each choice:

  window      the last full start: from the first core reset of the start that
              loads PHY table 0x0a last, to the op before the next MAC enable.
              With --first, the first start that loads table 0x0002 instead
  first init  AC_FIRST_INIT=1 if the window loads table 0x0002, which the port
              writes at a first bring-up only, else 0
  channel     the first chanspec cookie of the window

The port is ../unit's `ac_trace full`, cut at its own first MAC enable. The
score is cmp_skip.py's, with the options of r6400.sh: all the operations,
then the PHY's, radio's and MAC's. Without --rmw: `ac_trace` gives a PHY
read-modify-write as a value and a mask, which never equals the capture's
folded pair.

Usage: bcm43602_sta.py [--first] [--baseline FILE] [CAPTURE-ops.txt.gz]
                                                (default: vfio-sta-2g6-20)
--baseline holds both scores to the rows bcm43602/FOLDER/CAPTURE/all and
bcm43602/FOLDER/CAPTURE/phy of FILE (../unit/baseline.tsv) and exits 1 on a
drop. FOLDER is the capture's directory. With --first, CAPTURE ends in -first.
GATE_TMP keeps the working files.
"""
import argparse
import gzip
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
UNIT = os.path.join(HERE, os.pardir, "unit")
sys.path.insert(0, os.path.join(HERE, os.pardir))
import paths  # noqa: E402

BOARD = "bcm43602"
DEFAULT = ("bcm43602-rev1/macbook-pro-2015/traces/vfio-sta-2g6-20/"
           "vfio-sta-redacted-ops.txt.gz")
# Resets closer than this are one group: a start has up to 12 of them within
# a few hundred ops, and the next group is more than 15000 ops away.
RESET_GAP = 2000
# Registers that the port reads back from its own writes: the table write gate,
# the TX power control register 0x0070, and on each core the registers that the
# temperature and idle-TSSI readings save and restore. Only the driver changes
# them, apart from a reset, and the port does not read them as often as the
# capture does.
OWN_WRITES = ",".join(["0x019e", "0x0070"] + [
    f"{reg + core * 0x200:#06x}" for core in range(3)
    for reg in (0x0721, 0x0722, 0x0725, 0x0727, 0x0728, 0x0729, 0x0739,
                0x073a)])

OP = re.compile(r"\s*[\d.]+\s+#(\d+)\s")
RESET = re.compile(r" WRAP\.WR +off=0x0800 ")
ENABLE = re.compile(r" MAC\.MCTRL +val=0x[0-9a-f]*[13579bdf](\s|$)")
CHANSPEC = re.compile(r" OBJ\.WR +addr=0x00a0 val=0x([0-9a-f]+) sel=0x10000")
TABLE = re.compile(r" PHY\.WR +addr=0x000d val=0x([0-9a-f]+)")
PHYSEL = re.compile(r" (PHY|RAD)\.| MAC\.MCTRL | WRAP\.(RD|WR) +off=0x0408 ")


def find_window(lines, *, first):
    """(first op, last op, tables selected, first chanspec) of the last start,
    or of the first one that loads table 0x0002."""
    group = last_reset = start = end = None
    loaded = False
    for line in lines:
        m = OP.match(line)
        if not m:
            continue
        n = int(m.group(1))
        if RESET.search(line):
            if last_reset is None or n - last_reset > RESET_GAP:
                group = n
            last_reset = n
        table = TABLE.search(line)
        if table and int(table.group(1), 16) == 0x0002:
            loaded = True
        if table and int(table.group(1), 16) == 0x0a and group is not None:
            start, end = group, None
        elif start is not None and end is None and ENABLE.search(line):
            end = n - 1
            if first and loaded:
                break
    if first and not loaded:
        sys.exit("no start with a load of table 0x0002 in the capture")
    if start is None or end is None:
        sys.exit("no full chip start in the capture")

    tables, chanspec = set(), None
    for line in lines:
        m = OP.match(line)
        if not m or not start <= int(m.group(1)) <= end:
            continue
        table = TABLE.search(line)
        if table:
            tables.add(int(table.group(1), 16))
        cookie = CHANSPEC.search(line)
        if cookie and chanspec is None:
            chanspec = int(cookie.group(1), 16)
    return start, end, tables, chanspec


def score(*, title, cap, port, window, led_pins, hold):
    res = subprocess.run(
        [sys.executable, os.path.join(UNIT, "cmp_skip.py"), cap, port, window,
         "--board", BOARD, "--bus", "--anchor-values",
         "--led-pins", led_pins, "--min-block", "8", "--gap-tol", "2",
         "--by-kind", *hold],
        capture_output=True, text=True)
    out = res.stdout.splitlines()
    at = next((i for i, l in enumerate(out) if l.startswith("raw ")), None)
    if at is None:
        sys.exit(f"{title}: no score\n{res.stderr}")
    print(f"== {title}")
    end = next(i for i, l in enumerate(out) if l == "  end of by kind")
    print("\n".join(out[at:end]))
    return res.returncode == 0


def run(*, capture, tmp, baseline, first_start):
    with gzip.open(capture, "rt") as f:
        lines = f.readlines()
    start, end, tables, chanspec = find_window(lines, first=first_start)
    if chanspec is None or chanspec & 0xff00 != 0x1000:
        sys.exit(f"chanspec {chanspec}: the port has 2.4 GHz at 20 MHz only")
    window = f"{start}:{end}"
    first = int(0x0002 in tables)
    channel = chanspec & 0xff
    inside = [l for l in lines
              if (m := OP.match(l)) and start <= int(m.group(1)) <= end]
    print(f"window ops {window}, AC_FIRST_INIT={first}, channel {channel}")

    def path(name):
        return os.path.join(tmp, name)

    def write(name, text):
        with open(path(name), "w") as f:
            f.writelines(text)
        return path(name)

    subprocess.run(["make", "-s", "-C", UNIT, "ac_trace"], check=True,
                   stdout=subprocess.DEVNULL)
    ac_trace = os.path.join(UNIT, "ac_trace")
    cap = write("cap.m2o", lines)
    env = dict(os.environ, AC_CHANNEL=str(channel), AC_BW="20",
               AC_FIRST_INIT=str(first),
               AC_MAC_WIDTH=str(int(not any(" MAC.BW" in l for l in inside))),
               AC_READ_ORACLE=cap, AC_READ_ORACLE_FROM=str(start),
               AC_READ_MIRROR=OWN_WRITES)
    led = subprocess.run([ac_trace, "led_pins", BOARD], env=env,
                         capture_output=True, text=True).stdout.strip() or "0"
    res = subprocess.run([ac_trace, "full", BOARD], env=env,
                         capture_output=True, text=True)
    print(res.stderr.splitlines()[-1] if res.stderr else "no harness log")
    if res.returncode:
        sys.exit(f"ac_trace exit {res.returncode}")

    port = []
    for line in res.stdout.splitlines(keepends=True):
        if ENABLE.search(line):
            break
        port.append(line)
    name = os.path.basename(capture).removesuffix("-redacted-ops.txt.gz")
    if first_start:
        name += "-first"
    folder = os.path.basename(os.path.dirname(os.path.abspath(capture)))

    def hold(part):
        return ["--baseline", baseline, "--baseline-key",
                f"{BOARD}/{folder}/{name}/{part}"] if baseline else []

    every = score(title="chip start, all the operations", cap=cap,
                  port=write("port.cut", port), window=window, led_pins=led,
                  hold=hold("all"))
    phy = score(title="chip start, PHY+radio+MAC",
                cap=write("cap.phy", [l for l in lines if PHYSEL.search(l)]),
                port=write("port.phy", [l for l in port if PHYSEL.search(l)]),
                window=window, led_pins=led, hold=hold("phy"))
    return every and phy


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("capture", nargs="?",
                    default=os.path.join(paths.TRACES, DEFAULT))
    ap.add_argument("--baseline", help="TSV of the scores to hold")
    ap.add_argument("--first", action="store_true",
                    help="score the first bring-up, not the last start")
    args = ap.parse_args()
    keep = os.environ.get("GATE_TMP")
    if keep:
        os.makedirs(keep, exist_ok=True)
        return run(capture=args.capture, tmp=keep, baseline=args.baseline,
                   first_start=args.first)
    with tempfile.TemporaryDirectory() as tmp:
        return run(capture=args.capture, tmp=tmp, baseline=args.baseline,
                   first_start=args.first)


if __name__ == "__main__":
    sys.exit(0 if main() else 1)
