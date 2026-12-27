#!/bin/sh
# Scores b43's LCN40-PHY against the HP 2230's BCM43142 attach capture, from
# the PHY init through wl's first MAC enable, as ../phy_lcn/gates.sh does for
# the LCN-PHY: the capture decoded by mmio2ops, the board values from its
# SROM through ../sprom/decode_r8, b43_phy_init() run with its reads served
# from the window, ../unit/cmp_skip.py --bus --rmw on the two streams.
#
#   ./gates.sh --min-block 8 --gap-tol 2
#
# The window runs from wl's first PHY operation after its ucode upload to
# the op before its first MAC enable. Then each of the 14 channels' first
# switch of wl's scans, flow switch after the init's: from wl's write of the
# channel to the SHM to its release of the forced HT clock, which ends the
# PHY's part of every switch. Then every turn of the watchdog's PHY part, and
# wl's down at the capture's end.
# GATE_TMP keeps the window's ops, the decoded SROM and b43's traces.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
. "$REPO/test/paths.sh"
cd "$(dirname "$0")"

B=
while [ $# -gt 0 ]; do
	case $1 in
	--min-block|--gap-tol) B="$B $1 $2"; shift 2 ;;
	*) break ;;
	esac
done
[ -n "$B" ] || { echo "usage: $0 --min-block N --gap-tol M"; exit 2; }

BOARD=$TRACES/bcm43142-rev1/hp-2230
T=${GATE_TMP:-$(mktemp -d)}
mkdir -p "$T"
[ -n "${GATE_TMP:-}" ] || trap 'rm -rf "$T"' EXIT

make -s -C ../sprom decode_r8 decode_r9 decode_r10 || exit 2
for d in decode_r8 decode_r9 decode_r10; do
	../sprom/$d "$BOARD/srom.txt" || exit 2
done > "$T/nvram.txt"
export LCN_NVRAM=$T/nvram.txt

ops=$T/attach.ops
zcat "$BOARD/traces/mmio-attach/attach.txt.gz" > "$T/attach.txt"
PYTHONPATH=$TRACE_TOOLS/src python3 -m b43trace.bus.mmio2ops "$T/attach.txt" \
	-o "$ops" 2>/dev/null || exit 2

first=$(awk '/ OBJ\.BULKW .* sel=0x0$/ { u = 1 }
	u && / (PHY|RAD)\./ { print substr($2, 2); exit }' "$ops")
last=$(awk -v i="$first" '{ n = substr($2, 2) + 0 }
	n > i && / MAC\.MCTRL val=0x[0-9a-f]*[13579bdf] *$/ { print n - 1; exit }' "$ops")

echo "== attach, ops $first:$last, channel ${LCN_CHANNEL:-1}, 20 MHz"
./lcn40-trace full "$ops" "$first" "$last" -o "$T/attach.trace" || exit 1
python3 ../unit/cmp_skip.py "$ops" "$T/attach.trace" "$first:$last" \
	--board hp-2230 --bus --rmw $B | grep -A2 '^raw '
grep -E ' (PHY|RAD)\.' "$ops" > "$T/attach.phy.ops"
grep -E ' (PHY|RAD)\.' "$T/attach.trace" > "$T/attach.phy.trace"
python3 ../unit/cmp_skip.py "$T/attach.phy.ops" "$T/attach.phy.trace" \
	"$first:$last" --board hp-2230 --bus --rmw $B | grep -A2 '^raw ' |
	sed '1s/^raw      /PHY+radio/'

# Each channel's first switch after the init: from wl's write of the channel
# to the SHM to the op before its release of the forced HT clock
python3 - "$ops" "$last" > "$T/switches" <<'PY'
import sys
last, start, seen = int(sys.argv[2]), 0, set()
for line in open(sys.argv[1]):
    f = line.split()
    if len(f) < 6:
        continue
    n = int(f[1][1:])
    if n <= last:
        continue
    if f[3:5] == ['OBJ.WR', 'addr=0x00a0'] and f[6:7] == ['sel=0x10000']:
        start, ch = n + 1, int(f[5].split('=')[1], 16) & 0xff
    elif f[3:5] == ['REG.WR', 'off=0x01e0'] and start:
        if ch not in seen:
            seen.add(ch)
            print(start, n - 1, ch)
        start = 0
PY
printf '\n%-8s %-14s %s\n' channel ops PHY+radio
sort -k3 -n "$T/switches" | while read sfirst slast ch; do
	LCN_PRIME=full:$first:$last LCN_CHANNEL=$ch \
		./lcn40-trace switch "$ops" "$sfirst" "$slast" \
		-o "$T/sw$ch.trace" 2>/dev/null || exit 1
	grep -E ' (PHY|RAD)\.' "$T/sw$ch.trace" > "$T/sw$ch.phy.trace"
	printf '%-8s %-14s %s\n' "$ch" "$sfirst:$slast" "$(python3 ../unit/cmp_skip.py \
		"$T/attach.phy.ops" "$T/sw$ch.phy.trace" "$sfirst:$slast" \
		--board hp-2230 --bus --rmw $B | sed -n 's/^raw *: //p' |
		cut -d' ' -f1-3)"
done || exit 1

# The PHY's part of wl's 1 s watchdog, every turn of the capture: from its
# read of the microcode's count (with the MAC suspended) to the last sense
# value (0x47a), flow watchdog, with the state wl holds before the turn: the
# frame count of the control's last turn-on, sense or move of its start
# index; the count's previous turn, none before the first; the RX gain's
# step, from 0xa57's high byte; the turns since its last write. Each turn's
# ops go to a file of their own, and its PHY and radio operations are
# compared value for value.
mkdir -p "$T/wd"
python3 - "$ops" "$T/wd" > "$T/watchdogs" <<'PY'
import re, sys
op = re.compile(r'#(\d+)\s+cpu\d+ (\S+) (?:addr|off)=0x([0-9a-f]+)(?: val=0x([0-9a-f]+))?')
lines, ops = [], []
for line in open(sys.argv[1]):
    m = op.search(line)
    if m and not (m[2] == 'REG.RD' and m[3] == '0160'):
        lines.append(line)
        ops.append((int(m[1]), m[2], int(m[3], 16), int(m[4] or '0', 16)))
phy = [i for i, o in enumerate(ops) if o[1][:4] in ('PHY.', 'RAD.')]
prev_phy = {}
for a, b in zip(phy, phy[1:]):
    for k in range(a + 1, b + 1):
        prev_phy[k] = ops[a]
cnt, ref, quiet, first, steps = 0, -1, 0, True, [(0, 0)]
for i, (n, cls, a, v) in enumerate(ops):
    p = prev_phy.get(i)
    if (cls, a) == ('OBJ.RD', 0xe0) and p and p[1:3] in \
            (('PHY.WR', 0x4e5), ('PHY.WR', 0x46e)):
        cnt = v
    if (cls, a) == ('PHY.WR', 0xa57) and p and p[1:3] == ('PHY.RD', 0xa57):
        steps.append((i, (v >> 8) - 0x63))
    if (cls, a) != ('PHY.RD', 0x476) or not p or p[2] != 0x4a4:
        continue
    j = next(k for k in range(i, len(ops)) if ops[k][1:3] == ('PHY.RD', 0x47a))
    s = next(k for k in range(i, 0, -1) if ops[k][1:3] == ('OBJ.RD', 0x10c))
    open('%s/%d.ops' % (sys.argv[2], ops[s][0]), 'w').writelines(lines[s:j + 1])
    adj = [d for k, d in steps if k < s][-1]
    print(ops[s][0], ops[j][0], cnt, ref, adj, quiet)
    wrote = any(o[1:3] == ('PHY.WR', 0x472) for o in ops[s:j])
    quiet = 0 if wrote or first else quiet + 1
    first, ref = False, ops[s][3]
    if any(o[1:3] == ('PHY.WR', 0x4a4) for o in ops[s:j]):
        cnt = next(o[3] for o in ops[s:j] if o[1:3] == ('OBJ.RD', 0xe0))
PY
pass=0 all=0
while read first last cnt ref adj quiet; do
	all=$((all + 1))
	LCN_TSSI_TX_CNT=$cnt LCN_RXGAIN_CNT=$ref LCN_RXGAIN_ADJ=$adj \
	LCN_RXGAIN_QUIET=$quiet ./lcn40-trace watchdog "$T/wd/$first.ops" \
		"$first" "$last" -o "$T/wd.trace" 2>/dev/null || exit 1
	grep -E ' (PHY|RAD)\.' "$T/wd.trace" | cut -d' ' -f2- > "$T/wd.b43"
	grep -E ' (PHY|RAD)\.' "$T/wd/$first.ops" |
		sed 's/.* cpu[0-9]* //' > "$T/wd.wl"
	if cmp -s "$T/wd.b43" "$T/wd.wl"; then
		pass=$((pass + 1))
	else
		echo "watchdog turn $first differs" >&2
	fi
done < "$T/watchdogs"
printf '\nwatchdog turns identical: %d/%d\n' "$pass" "$all"

# wl's down, flow down: the radio's and the analog's switch off, from the
# ChipCommon accesses before the last write of 0x577 to that write, compared
# value for value, ChipCommon's included
set -- $(awk '{ n = substr($2, 2) + 0 }
	/ CC\./ { if (!cc) start = n; cc = 1; next } { cc = 0 }
	/ PHY\.WR addr=0x0577 / { first = start; last = n }
	END { print first, last }' "$ops")
./lcn40-trace down "$ops" "$1" "$2" -o "$T/down.trace" 2>/dev/null || exit 1
grep -E ' (PHY|RAD|CC)\.' "$T/down.trace" | cut -d' ' -f2- > "$T/down.b43"
awk -v a="$1" -v b="$2" '{ n = substr($2, 2) + 0 } n >= a && n <= b' "$ops" |
	grep -E ' (PHY|RAD|CC)\.' | sed 's/.* cpu[0-9]* //' > "$T/down.wl"
if cmp -s "$T/down.b43" "$T/down.wl"; then
	printf 'down, ops %s:%s: identical, %d ops\n' "$1" "$2" "$(wc -l < "$T/down.wl")"
else
	printf 'down, ops %s:%s: differs\n' "$1" "$2"
fi
