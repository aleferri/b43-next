#!/bin/sh
# Scores b43's LP-PHY on boards the capture does not cover: wl's attach on
# the virtual HP 550, b43-tools' x86 board (QEMU's bcm-board, pmap/boot.sh)
# that replays the HP 550's capture, with words of its SROM changed, against
# b43's flow full on the same SROM, the window as gates.sh takes it.
#
#   QEMU=.../qemu-system-x86_64 ./vboard.sh --min-block 8 --gap-tol 2 [VARIANT...]
#
# A run of the guest takes about 20 s under TCG; GATE_TMP keeps the runs, and
# a later invocation with the same GATE_TMP takes them from there. The guest
# and QEMU's firmware are pmap.py's (pmap/README.md).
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
[ -n "$B" ] || { echo "usage: $0 --min-block N --gap-tol M [VARIANT...]"; exit 2; }
: "${QEMU:?the qemu-system-x86_64 with bcm-board}"

# The variants: SROM words (rev 8, byte offset=value), and the board's other
# reads changed (set:INPUT=VALUE[@READS], boardx.py's --set) with the
# harness's environment for them (env:NAME=VALUE). boardflags is at 0x84
# (low) and 0x86 (high), rssisav2g in 0xa4 bits 8-10; the HP 550 has
# boardflags 0x00060a01 (BFH_PAREF, BFL_FEM) and rssisav2g 0. rev0 and rev2
# fake the PHY's revision in PHY_VER, rev2 the radio 2063 rev 0 as well,
# whose identity is register 1's two reads, low half then high.
variant() {
	case $1 in
	hp550)		echo "-" ;;
	fembt)		echo "0x86=0x0046" ;;
	noparef)	echo "0x86=0x0002" ;;
	nopa)		echo "0x86=0x0007" ;;
	hgpa)		echo "0x84=0x2a01" ;;
	rssisav)	echo "0xa4=0x030f" ;;
	rev0)		echo "set:mmio16:0x3e0=0x6500 env:LP_PHY_REV=0" ;;
	rev0-nofem)	echo "set:mmio16:0x3e0=0x6500 env:LP_PHY_REV=0 0x84=0x0201" ;;
	rev2)		echo "set:mmio16:0x3e0=0x6502 set:radio:0x1=0x317f@1" \
			     "set:radio:0x25f=0x0002" \
			     "set:radio:0x1=0x0206@2 env:LP_PHY_REV=2" \
			     "env:LP_RADIO=0x2063 env:LP_RADIO_REV=0" ;;
	*)		return 1 ;;
	esac
}
VARIANTS=${*:-hp550 fembt noparef nopa hgpa rssisav rev0 rev0-nofem rev2}

BOARD=$TRACES/bcm4312-rev1/hp-550
DEVICE=device-id=0x4315,subsys-vendor=0x103c,subsys-id=0x137d,revision=1
# Where wl reads the HP 550's SROM in BAR0
SROM_BAR0=0x1000
T=${GATE_TMP:-$(mktemp -d)}
mkdir -p "$T"
[ -n "${GATE_TMP:-}" ] || trap 'rm -rf "$T"' EXIT

[ -s "$T/attach.txt" ] ||
	zcat "$BOARD/traces/mmio-attach/attach.txt.gz" > "$T/attach.txt"

printf '%-12s %-12s %s\n' variant ops PHY+radio
for v in $VARIANTS; do
	words=$(variant "$v") || { echo "$0: $v: no such variant" >&2; exit 2; }
	W=$T/$v
	mkdir -p "$W"

	sets= envs=
	cp "$BOARD/srom.txt" "$W/srom.txt"
	for s in $words; do
		case $s in
		-)	continue ;;
		set:*)	sets="$sets --set ${s#set:}"; continue ;;
		env:*)	envs="$envs ${s#env:}"; continue ;;
		esac
		sets="$sets --set mmio16:$(printf '%#x' $((SROM_BAR0 + ${s%=*})))=${s#*=}"
		python3 - "$W/srom.txt" "${s%=*}" "${s#*=}" <<'PY'
import sys
path, off, val = sys.argv[1], int(sys.argv[2], 0), int(sys.argv[3], 0)
lines = open(path).read().splitlines()
for k, line in enumerate(lines):
    addr, words = line.split(':')
    words = words.split()
    i = (off - int(addr, 16)) // 2
    if 0 <= i < len(words):
        words[i] = '%04x' % val
        lines[k] = '%s: %s' % (addr, ' '.join(words))
open(path, 'w').write('\n'.join(lines) + '\n')
PY
	done

	if [ ! -s "$W/run/access.log" ]; then
		WAIT=5 "$B43_TOOLS/pmap/boot.sh" "$QEMU" "$T/attach.txt" "$DEVICE" \
			"$W/run" $sets ||
			{ echo "$0: $v: the guest did not get to its end, see $W/run"; exit 1; }
	fi
	python3 "$B43_TOOLS/pmap/acc2mmiotrace.py" "$W/run/access.log" > "$W/run.mt"
	ops=$W/ops
	b43trace bus.mmio2ops "$W/run.mt" -o "$ops" 2>/dev/null || exit 2

	first=$(awk '/MAC\.MCTRL val=0x44020402$/ { u = 1; next }
		u && / PHY\./ { print substr($2, 2); exit }' "$ops")
	last=$(awk -v f="$first" 'substr($2, 2) + 0 > f &&
		/MAC\.MCTRL val=0x[0-9a-f]*[13579bdf]$/ { print substr($2, 2) - 1; exit }' "$ops")
	env $envs LP_SROM=$W/srom.txt LP_CHANNEL=1 ./lp-trace full "$ops" "$first" "$last" \
		-o "$W/b43.trace" 2>"$W/b43.err" || exit 1
	grep -E ' (PHY|RAD)\.' "$ops" > "$W/wl.phy"
	grep -E ' (PHY|RAD)\.' "$W/b43.trace" > "$W/b43.phy"
	printf '%-12s %-12s %s\n' "$v" "$first:$last" "$(python3 ../unit/cmp_skip.py \
		"$W/wl.phy" "$W/b43.phy" "$first:$last" --board hp-550 \
		--bus --rmw $B | sed -n 's/^raw *: //p' | cut -d' ' -f1-3)"
done
