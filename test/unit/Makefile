# SPDX-License-Identifier: GPL-2.0
#
# Userspace build of the b43 AC-PHY driver, with a linker-time
# --wrap shim (wrap.c) that replaces every low-level HW accessor with a
# tracer that emits wl-diag-style lines on stdout. No source file under
# repository root is modified.
#
# Targets:
#   make          build the trace binary
#   make trace    run it (D6220 rxiq_est_debug) and dump to trace.out
#   make clean

# The AC-PHY files of ../../b43 are copied into build/b43 and compiled from
# there. A quoted #include looks in the including file's own directory first,
# and ../../b43 also holds the real b43.h, main.h and phy_common.h, which
# would win over the stubs without a word.
B43     := ../../b43-next
include $(B43)/files.mk
SCRATCH := build/b43
STUBS   := stubs
AC_HDRS := $(addprefix $(SCRATCH)/,phy_ac.h phy_ac_common.h tables_phy_ac.h \
            radio_2069.h \
            ppr.h radar_ac.h fw_layout.h calstat.h \
            calibrate.h)
AC_HDRS += $(SCRATCH)/rates.h

# We include our stubs FIRST (via -I) so kernel headers <linux/*.h> and
# the b43 project headers resolve to our minimal versions. The copied AC-PHY
# directory comes next for its own headers ("phy_ac.h" etc.).
CFLAGS  := -O0 -g -Wall -Werror -Wno-unused-parameter \
           -Wno-pointer-sign -Wno-sign-compare -DCONFIG_B43_NEXT_CALSTAT=1 \
           -include ../ac_trace.h -include core_sites.h \
           -I$(STUBS) -I$(SCRATCH) \
           -include stubs/linux/types.h \
           -include stubs/linux/errno.h \
           -include stubs/linux/delay.h

# Every symbol below is replaced at link time: callers see __wrap_<sym>,
# and __real_<sym> resolves to the original implementation (only useful
# for actab_* which we compile from tables_phy_ac.c).
WRAP_SYMS := \
    b43_phy_read b43_phy_write b43_phy_mask b43_phy_set \
    b43_phy_maskset b43_phy_force_clock \
    b43_radio_read b43_radio_write b43_radio_mask b43_radio_set \
    b43_radio_maskset \
    b43_read16 b43_write16 b43_write16f \
    b43_mac_enable b43_mac_try_suspend b43_mac_suspend b43_mac_suspend_enable \
    b43_mac_bw_set \
    b43_mac_phy_clock_set \
    b43_phyop_switch_analog_generic \
    b43_current_band b43_phy_init \
    b43_actab_read_bulk b43_actab_write_bulk \
    b43_actab_write_bulk_scoped b43_actab_zerofill \
    b43_actab_write_bulk_locked b43_actab_zerofill_locked

LDFLAGS := $(foreach s,$(WRAP_SYMS),-Wl,--wrap=$(s))

# --- Source lists --------------------------------------------------------
# The AC-PHY files of the driver, copied into $(SCRATCH).
SCRATCH_SRCS_FULL := $(addprefix $(SCRATCH)/, \
    $(filter-out phy_ac.c,$(b43n-phy-ac)) \
    $(filter-out phy_common.c,$(b43n-phy)) fw_layout.c $(b43n-calstat))

# phy_ac_test.c compiles the driver's phy_ac.c together with what only the
# harness needs: its RX-IQ estimator (rxiqcal_phy_ac.c), which validates the
# solve against the captures, and the PHY's share of the core writes it emits.
SRCS := $(SCRATCH_SRCS_FULL) phy_ac_test.c wrap.c main.c
OBJS := $(patsubst %.c,build/%.o,$(notdir $(SRCS)))

vpath %.c .

BIN := ac_trace

all: $(BIN)

build:
	mkdir -p build

$(SCRATCH)/%: $(B43)/%
	@mkdir -p $(SCRATCH)
	cp $< $@

# b43_mac_bw_set() is the capture's MAC.BW, which wrap.c emits for it, and
# phy_ac.c calls it within its own object too: the copy declares it instead
# of defining it, so that the call reaches the wrap.
MACBW = /^static void b43_mac_bw_set\(/ { skip = 1; \
	print "void b43_mac_bw_set(struct b43_wldev *dev, u32 bw);" } \
	!skip { print } \
	skip && /^\}/ { skip = 0 }

$(SCRATCH)/phy_ac.c: $(B43)/phy_ac.c
	@mkdir -p $(SCRATCH)
	awk '$(MACBW)' $< > $@

# The copies are what the objects and gdb point at: not intermediates.
.PRECIOUS: $(SCRATCH)/%

build/%.o: $(SCRATCH)/%.c $(AC_HDRS) | build
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

build/%.o: %.c $(AC_HDRS) | build
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

build/phy_ac_test.o: $(SCRATCH)/phy_ac.c

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) $^ -o $@

-include $(OBJS:.o=.d)

trace: $(BIN)
	./$(BIN) rxiq_est_debug d6220 > trace.d6220.out
	@echo "wrote trace.d6220.out ($$(wc -l < trace.d6220.out) lines)"

# The self-tests of ac_trace, which fail with a non-zero exit.
# Build the production helpers with a register model in place of the bus.
build/mac_suspend.inc: $(B43)/main.c | build
	sed -n '/^static void b43_mac_resume(/,/^void b43_mac_suspend(/{ /^void b43_mac_suspend(/!p; }' $< > $@

build/mac_suspend_test: mac_suspend_test.c build/mac_suspend.inc $(B43)/b43.h
	awk '/^#define B43_(MACCTL_ENABLED|IRQ_MAC_SUSPENDED|MMIO_MACCTL|MMIO_GEN_IRQ_REASON)[[:space:]]/' $(B43)/b43.h > build/mac_regs.h
	$(CC) -Wall -Werror -Ibuild -include build/mac_regs.h $< -o $@

build/tx_cookie.inc: $(B43)/dma.c $(B43)/dma.h | build
	sed -n '/^#define B43_TX_MAX_FRAGS[[:space:]]/p' $(B43)/dma.h > $@
	sed -n -e '/^#define TX_SLOTS_M/p' \
	    -e '/^static inline int next_slot(/,/^}/p' \
	    -e '/^#define B43_COOKIE_FIFO_NR/,/^}/p' \
	    -e '/^static int first_used_slot(/,/^static void dma_tx_wake(/{ /^static void dma_tx_wake(/!p; }' \
	    $(B43)/dma.c >> $@

build/tx_cookie_test: tx_cookie_test.c build/tx_cookie.inc
	$(CC) -Wall -Werror -Ibuild $< -o $@

# The template writer of beacon.c with the layouts of fw_layout.c.
build/beacon_tpl_types.inc: $(B43)/fw_layout.h $(B43)/fw_layout.c $(B43)/main.h | build
	sed -n '/^struct b43_tpl_layout {/,/^};/p' $(B43)/fw_layout.h > $@
	sed -n '/^struct b43_ram_seq {/,/^};/p' $(B43)/main.h >> $@
	sed -n -e '/^#define B43_SHM_SH_BT_BASE/p' \
	    -e '/^static const struct b43_tpl_layout b43_tpl_layout_ac_832 /,/^};/p' \
	    -e '/^static const struct b43_tpl_layout b43_tpl_layout_ac_937 /,/^};/p' \
	    $(B43)/fw_layout.c >> $@

build/beacon_tpl.inc: $(B43)/beacon.c $(B43)/main.c | build
	sed -n -e '/^static void b43_ram_write(/,/^}/p' \
	    -e '/^static void b43_ram_seq_write(/,/^}/p' \
	    -e '/^void b43_tpl_write(/,/^}/p' $(B43)/main.c > $@
	sed -n -e '/^static u8 b43_tpl_byte(/,/^}/p' \
	    -e '/^static void b43_write_template_common(/,/^}/p' $(B43)/beacon.c >> $@

build/beacon_tpl_test: beacon_tpl_test.c build/beacon_tpl_types.inc build/beacon_tpl.inc $(B43)/b43.h
	awk '/^#define[[:space:]]+B43_(MMIO_MACCTL|MMIO_RAM_CONTROL|MMIO_RAM_DATA|MACCTL_BE)[[:space:]]/' $(B43)/b43.h > build/beacon_tpl_regs.h
	$(CC) -Wall -Werror -Ibuild -include build/beacon_tpl_regs.h $< -o $@

check: $(BIN) build/mac_suspend_test build/tx_cookie_test build/beacon_tpl_test
	./build/mac_suspend_test
	./build/tx_cookie_test
	./build/beacon_tpl_test
	./$(BIN) periodic-suspend-timeout > /dev/null
	./$(BIN) crsmin d6220 > /dev/null
	./$(BIN) txpwr-limit dsl > /dev/null
	./$(BIN) tx-limits bcm43602 > /dev/null
	./$(BIN) adc-band bcm43602 > /dev/null

clean:
	rm -rf build $(BIN) trace.*.out

.PHONY: all check clean trace

# The scores of the port against the R7000's captures (PHY rev 1), one segment
# for each sweep. TRACES and TRACE_TOOLS as in ../paths.sh.
TRACES      ?= $(abspath ../../../b43-next-traces)
TRACE_TOOLS ?= $(abspath ../../../b43-next-trace-tools)
export TRACES TRACE_TOOLS
R7000 := $(TRACES)/bcm4360-rev3/r7000/traces
SPLIT  = PYTHONPATH=$(TRACE_TOOLS)/src python3 -m b43trace.pipeline.split_trace

# make fills in only the first % of a prerequisite, hence the $$*.
.SECONDEXPANSION:
build/sweep/cold-%: $(R7000)/cold-$$*/cold-$$*.txt.gz | build
	mkdir -p build/sweep
	rm -rf $@ $@.part
	gzip -dc $< > $@.txt
	$(SPLIT) --on mod --prefix cold $@.txt $@.part > /dev/null
	mv $@.part $@

build/sweep/hot-%: $(R7000)/hot-$$*/hot-$$*.txt.gz | build
	mkdir -p build/sweep
	rm -rf $@ $@.part
	gzip -dc $< > $@.txt
	$(SPLIT) --on chanspec $@.txt $@.part > /dev/null
	mv $@.part $@

rev1-%: $(BIN)
	COLD=$(dir $(SEG)) HOT=$(dir $(SEG)) ./gates.sh $(COND) --score \
		--board $(BOARD) --min-block 8 --gap-tol 2 $(SEG)

BOARD = r7000-5g
COND  = --cold
rev1-cold-2g20: build/sweep/cold-2g20
rev1-cold-2g20: BOARD = r7000-2g
rev1-cold-2g20: SEG = build/sweep/cold-2g20/cold06-ch6-bw20.txt
rev1-hot-2g20: build/sweep/hot-2g20
rev1-hot-2g20: BOARD = r7000-2g
rev1-hot-2g20: COND = --hot
rev1-hot-2g20: SEG = build/sweep/hot-2g20/01-up-ch1-bw20.txt
rev1-cold-5g20: build/sweep/cold-5g20
rev1-cold-5g20: SEG = build/sweep/cold-5g20/cold01-ch36-bw20.txt
rev1-cold-5g40: build/sweep/cold-5g40
rev1-cold-5g40: SEG = build/sweep/cold-5g40/cold01-ch36-bw40.txt
rev1-cold-5g80: build/sweep/cold-5g80
rev1-cold-5g80: SEG = build/sweep/cold-5g80/cold01-ch36-bw80.txt
rev1-hot-5g20: build/sweep/hot-5g20
rev1-hot-5g20: COND = --hot
rev1-hot-5g20: SEG = build/sweep/hot-5g20/01-up-ch36-bw20.txt

gate-ac-rev1: rev1-cold-2g20 rev1-hot-2g20 rev1-cold-5g20 rev1-cold-5g40 \
	      rev1-cold-5g80 rev1-hot-5g20

.PHONY: gate-ac-rev1
