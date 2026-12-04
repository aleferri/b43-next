#!/bin/sh
# Scores b43's LCN-PHY on boards the capture does not cover: wl's attach on
# the virtual CQ57, b43-tools' x86 board (QEMU's bcm-board, pmap/boot.sh)
# that replays the CQ57's capture, with words of its SROM changed, against
# b43's flow full on the same SROM, as gates.sh scores it against the
# capture; with a scan, flow switch on each of wl's channel switches too.
#
#   QEMU=.../qemu-system-x86_64 ./vboard.sh --min-block 8 --gap-tol 2 [VARIANT...]
#
# A run of the guest takes about 30 s (40 with a scan) under TCG; GATE_TMP
# keeps the runs, and a later invocation with the same GATE_TMP takes them
# from there. The guest and QEMU's firmware are pmap.py's (pmap/README.md).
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

# The variants: SROM words (rev 8, byte offset=value) and whether wl scans.
# boardflags is at 0x84 (low) and 0x86 (high), the board rev at 0x82,
# tempsense_option in 0xb6 bits 8-9, maxpwr in 0xc0's low byte, cck2gpo at
# 0x140, the ccode at 0x92; the CQ57 has boardflags 0x402201 (BFH_FEM_BT, no
# BFL_FEM), board rev 0x1107, tempsense_option 3, maxpwr 0x44, cck2gpo 0 and
# ccode XV. With JP wl scans channel 14 too.
variant() {
	case $1 in
	cq57)		echo "-" ;;
	nobt)		echo "0x86=0x0000" ;;
	epa)		echo "0x84=0x2a01 0x86=0x0000" ;;
	epa-mp60)	echo "0x84=0x2a01 0x86=0x0000 0xc0=0x003c" ;;
	epa-mp72)	echo "0x84=0x2a01 0x86=0x0000 0xc0=0x0048" ;;
	epa-cck3)	echo "0x84=0x2a01 0x86=0x0000 0x140=0x3333" ;;
	btepa)		echo "0x84=0x2a01" ;;
	btepa-p250)	echo "0x84=0x2a01 0x82=0x1250" ;;
	temp)		echo "0xb6=0xe098" ;;
	jp)		echo "0x92=0x4a50" ;;
	*)		return 1 ;;
	esac
}
VARIANTS=${*:-cq57 nobt epa epa-mp60 epa-mp72 epa-cck3 btepa btepa-p250 temp
	cq57-scan epa-scan temp-scan jp-scan}

BOARD=$TRACES/bcm4313-rev1/compaq-cq57
DEVICE=device-id=0x4727,subsys-vendor=0x103c,subsys-id=0x1795,revision=1
# Where wl reads the CQ57's SROM in BAR0
SROM_BAR0=0x830
T=${GATE_TMP:-$(mktemp -d)}
mkdir -p "$T"
[ -n "${GATE_TMP:-}" ] || trap 'rm -rf "$T"' EXIT

make -s -C ../sprom decode_r8 || exit 2
[ -s "$T/attach.txt" ] ||
	zcat "$BOARD/traces/mmio-attach/attach.txt.gz" > "$T/attach.txt"

printf '%-12s %-12s %s\n' variant ops PHY+radio
for v in $VARIANTS; do
	words=$(variant "${v%-scan}") || { echo "$0: $v: no such variant" >&2; exit 2; }
	scan=0
	[ "$v" = "${v%-scan}" ] || scan=1
	W=$T/$v
	mkdir -p "$W"

	sets=
	cp "$BOARD/srom.txt" "$W/srom.txt"
	for s in $words; do
		[ "$s" = - ] && continue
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
	../sprom/decode_r8 "$W/srom.txt" > "$W/nvram.txt" || exit 2

	if [ ! -s "$W/run/access.log" ]; then
		if [ $scan = 1 ]; then
			d11="--d11 0x18001000 --corerev 24"
			wait=4
		else
			d11= wait=5
		fi
		SCAN=$scan WAIT=$wait "$B43_TOOLS/pmap/boot.sh" "$QEMU" "$T/attach.txt" \
			"$DEVICE" "$W/run" $sets $d11 ||
			{ echo "$0: $v: the guest did not get to its end, see $W/run"; exit 1; }
	fi
	python3 "$B43_TOOLS/pmap/acc2mmiotrace.py" "$W/run/access.log" > "$W/run.mt"
	ops=$W/ops
	b43trace bus.mmio2ops "$W/run.mt" -o "$ops" 2>/dev/null || exit 2
	export LCN_NVRAM=$W/nvram.txt

	if [ $scan = 0 ]; then
		# The window of gates.sh's attach
		init=$(awk '/ PHY\.WR addr=0x06d0 / { print substr($2, 2); exit }' "$ops")
		first=$(awk -v i="$init" '{ n = substr($2, 2) + 0 } n >= i { exit }
			prev && / PHY\.WR addr=0x043b / { a[k++] = prev }
			{ prev = / PHY\.RD addr=0x043b / ? n : 0 }
			END { print a[k - 3] }' "$ops")
		last=$(awk -v i="$init" '{ n = substr($2, 2) + 0 }
			n > i && / MAC\.MCTRL val=0x[0-9a-f]*[13579bdf] *$/ { print n - 1; exit }' "$ops")
		LCN_CHANNEL=1 ./lcn-trace full "$ops" "$first" "$last" \
			-o "$W/b43.trace" 2>/dev/null || exit 1
		grep -E ' (PHY|RAD)\.' "$ops" > "$W/wl.phy"
		grep -E ' (PHY|RAD)\.' "$W/b43.trace" > "$W/b43.phy"
		printf '%-12s %-12s %s\n' "$v" "$first:$last" "$(python3 ../unit/cmp_skip.py \
			"$W/wl.phy" "$W/b43.phy" "$first:$last" --board compaq-cq57 \
			--bus --rmw $B | sed -n 's/^raw *: //p' | cut -d' ' -f1-3)"
		continue
	fi

	# The scan's switches, channels 2-13 and back to 1, after the init's tune
	python3 switches.py "$ops" "$W" 1 > "$W/switches"
	while read first last ch cal; do
		env $cal LCN_CHANNEL=$ch ./lcn-trace switch "$W/sw$ch.ops" "$first" \
			"$last" -o "$W/sw$ch.trace" 2>/dev/null || exit 1
		grep -E ' (PHY|RAD)\.' "$W/sw$ch.ops" > "$W/sw$ch.phy.ops"
		grep -E ' (PHY|RAD)\.' "$W/sw$ch.trace" > "$W/sw$ch.phy.trace"
		printf '%-12s %-12s %s\n' "$v $ch" "$first:$last" "$(python3 ../unit/cmp_skip.py \
			"$W/sw$ch.phy.ops" "$W/sw$ch.phy.trace" "$first:$last" \
			--board compaq-cq57 --bus --rmw $B | sed -n 's/^raw *: //p' |
			cut -d' ' -f1-3)"
	done < "$W/switches"
done
