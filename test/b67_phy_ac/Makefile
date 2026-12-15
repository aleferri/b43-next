# SPDX-License-Identifier: GPL-2.0
#
# b67's AC-PHY (b67-next/phy_ac.c) against the BCM4366c0's own firmware, the
# efw-monitor-dbg captures of b43-next-traces bcm43664-rev4/askey-rtv1907
# (traces/efw-full, efw-sweep and efw-sweep-dfs20). The driver's files are
# compiled as they are, against the kernel headers, as ../integration does
# (KVER, K and KG as there); the bus under them is bus.c and user.c, which
# log the accesses and answer the reads from the capture.
#
#   make check     every segment of SEGMENTS, scored; fails under MIN
#   make gen       tables_phy_ac.[ch] from the captures
#   make b67-phy-ac

include ../paths.mk
include $(REPO)/b67-next/files.mk

KVER    ?= $(shell ls /usr/src/ | grep -oE '^linux-headers-[0-9.]+-[0-9]+$$' | head -1 | sed 's/linux-headers-//')
K       ?= /usr/src/linux-headers-$(KVER)
KG      ?= /usr/src/linux-headers-$(KVER)-generic
B       := build

KINC := -I$(REPO)/include -I$(KG)/include -I$(K)/include -I$(K)/include/uapi \
        -I$(KG)/include/generated/uapi \
        -I$(K)/arch/x86/include -I$(K)/arch/x86/include/uapi \
        -I$(KG)/arch/x86/include/generated \
        -I$(KG)/arch/x86/include/generated/uapi

KFLAGS := -nostdinc -I$(REPO)/b67-next -I$(REPO) $(KINC) -D__KERNEL__ -DMODULE \
          -DKBUILD_MODNAME=\"b43_next\" \
          -include $(K)/include/linux/kconfig.h \
          -include $(K)/include/linux/compiler_types.h \
          -O2 -fno-strict-aliasing -fno-common -std=gnu11 \
          -Wall -Werror -Wno-pointer-sign -Wno-address-of-packed-member \
          -Wno-unused-function -mno-red-zone -mgeneral-regs-only \
          -include $(REPO)/compat/compat.h

AUTOCONF := $(KG)/include/config/auto.conf
KFLAGS += $(shell sed -n 's/^CONFIG_CC_MS_EXTENSIONS=//p' $(AUTOCONF))
KFLAGS += $(if $(shell grep -s '^CONFIG_FUNCTION_TRACER=y' $(AUTOCONF)),-DCC_USING_FENTRY)

UFLAGS := -O2 -g -Wall -Werror -std=gnu11

DRIVER := phy_common.c phy_ac.c tables_phy_ac.c
OBJS := $(addprefix $(B)/,$(DRIVER:.c=.o)) $(B)/bus.o $(B)/kshim.o \
        $(B)/user.o

EFW := $(TRACES)/bcm43664-rev4/askey-rtv1907/traces
CAPTURE := efw-full/full

SWEEP := efw-sweep
DFS := efw-sweep-dfs20
APS := ap-01:ap:d028:d024:$(SWEEP)/01-ch40-bw20:311da:3e7fd \
       ap-02:ap:d02c:d028:$(SWEEP)/02-ch44-bw20:5d272:6a895 \
       ap-03:ap:d826:d02c:$(SWEEP)/03-ch36-bw40:85c63:93249 \
       ap-04:ap:d82e:d826:$(SWEEP)/04-ch44-bw40:b1459:bea3b \
       ap-05:ap:d897:d82e:$(SWEEP)/05-ch149-bw40:dd922:eaf04 \
       ap-06:ap:d89f:d897:$(SWEEP)/06-ch157-bw40:1048a2:111e84 \
       ap-07:ap:e02a:d89f:$(SWEEP)/07-ch36-bw80:137a28:14503f \
       ap-08:ap:e09b:e02a:$(SWEEP)/08-ch149-bw80:16ee5c:17c475 \
       ap-09:ap:e03a:e09b:$(SWEEP)/09-ch52-bw80:1a8df7:1b641f \
       ap-10:ap:e06a:e03a:$(SWEEP)/10-ch100-bw80:1fbf08:20952d \
       ap-11:ap:e08a:e06a:$(SWEEP)/11-ch132-bw80:2552bf:2628e4 \
       ap-12:ap:d024:e08a:$(SWEEP)/12-ch36-bw20:2b1fa1:2bf5d0 \
       ap-13:ap:d028:d024:$(SWEEP)/13-ch40-bw20:2da432:2e7a61 \
       ap-14:ap:d02c:d028:$(SWEEP)/14-ch44-bw20:3069aa:313fd9 \
       ap-15:ap:d030:d02c:$(SWEEP)/15-ch48-bw20:330809:33de3c \
       ap-16:ap:d090:d030:$(SWEEP)/16-ch144-bw20:35b09e:3686cf \
       ap-17:ap:d095:d090:$(SWEEP)/17-ch149-bw20:3794af:386ad4 \
       ap-dfs-01:ap:d038:d034:$(DFS)/01-ch56-bw20:56311:63944 \
       ap-dfs-02:ap:d03c:d038:$(DFS)/02-ch60-bw20:a3210:b0843

# A segment: name, mode, chanspec, the one programmed before, capture, first
# and last seq. An ap is the init of an up as an AP (capture_efw_ap.sh), from
# its chanspec to the MAC's enable; the first up after the firmware's boot
# (00 of each sweep) is not one.
SEGMENTS := up-36:init:d024:d024:$(CAPTURE):18426:258ed \
	    sw-40:switch:d028:d024:$(CAPTURE):26519:2cf06 \
	    sw-44:switch:d02c:d028:$(CAPTURE):2da75:34462 \
	    sw-48:switch:d030:d02c:$(CAPTURE):34fc2:3b9af \
	    sw-149:switch:d095:d030:$(CAPTURE):3c598:42f8b \
	    sw-153:switch:d099:d095:$(CAPTURE):43aeb:4a4d8 \
	    sw-157:switch:d09d:d099:$(CAPTURE):4b037:51a24 \
	    sw-161:switch:d0a1:d09d:$(CAPTURE):525f9:58fe6 \
	    sw-165:switch:d0a5:d0a1:$(CAPTURE):59b4b:60534 \
	    sw-52:switch:d034:d0a5:$(CAPTURE):6109a:67a87 \
	    sw-56:switch:d038:d034:$(CAPTURE):6861d:6f010 \
	    sw-60:switch:d03c:d038:$(CAPTURE):6fb33:76520 \
	    sw-64:switch:d040:d03c:$(CAPTURE):77042:7da2f \
	    sw-100:switch:d064:d040:$(CAPTURE):7e5c6:84fb3 \
	    sw-104:switch:d068:d064:$(CAPTURE):85adb:8c4c8 \
	    sw-108:switch:d06c:d068:$(CAPTURE):8cfeb:939de \
	    sw-112:switch:d070:d06c:$(CAPTURE):94576:9af63 \
	    sw-116:switch:d074:d070:$(CAPTURE):9ba86:a2473 \
	    sw-120:switch:d078:d074:$(CAPTURE):a2f9a:a9987 \
	    sw-124:switch:d07c:d078:$(CAPTURE):aa51e:b0f0b \
	    sw-128:switch:d080:d07c:$(CAPTURE):b1a2d:b841a \
	    sw-132:switch:d084:d080:$(CAPTURE):b8f3d:bf92a \
	    sw-136:switch:d088:d084:$(CAPTURE):c0c89:c7676 \
	    sw-140:switch:d08c:d088:$(CAPTURE):c8199:ceb86 \
	    sw-144:switch:d090:d08c:$(CAPTURE):cf6a8:d6095 \
	    ret-36:switch:d024:d090:$(CAPTURE):d6c38:dd62c \
	    $(APS)

# Every capture a segment reads, decoded
OPS := $(sort $(foreach s,$(SEGMENTS),$(B)/$(word 5,$(subst :, ,$(s))).ops))

# The least score of an init (without the up's calibration), of a switch
# and of an ap (also without the measured values of an AP that runs), in
# percent of the capture's ops
MIN_init := 89.6
MIN_switch := 99.9
MIN_ap := 89.1

.PHONY: check gen clean
check: b67-phy-ac $(OPS)
	@fail=0; for s in $(SEGMENTS); do \
	    set -- $$(echo $$s | tr : ' '); \
	    ops=$(B)/$$5.ops; \
	    python3 trace.py oracle $$ops $$6 $$7 $(B)/$$1.oracle && \
	    python3 trace.py cut $$ops $$6 $$7 $(B)/$$1.want && \
	    { ./b67-phy-ac $(B)/$$1.oracle \
		$$([ $$2 = switch ] && echo switch || echo init) $$3 $$4 \
		> $(B)/$$1.raw || true; } && \
	    python3 trace.py ops $(B)/$$1.raw $(B)/$$1.ops && \
	    python3 trace.py cut $(B)/$$1.ops 0 ffffffff $(B)/$$1.got && \
	    printf '%-10s ' $$1 && \
	    python3 trace.py score $(B)/$$1.want $(B)/$$1.got \
		--min $$(case $$2 in init) echo $(MIN_init);; \
			ap) echo $(MIN_ap);; *) echo $(MIN_switch);; esac) \
		|| fail=1; \
	done; exit $$fail

# The aps are gen.py's INITs
gen: $(OPS)
	python3 gen.py $(B)/$(CAPTURE).ops $(REPO) \
	    $(foreach s,$(APS),$(B)/$(word 5,$(subst :, ,$(s))).ops:$(word 3,$(subst :, ,$(s))):$(word 6,$(subst :, ,$(s))):$(word 7,$(subst :, ,$(s))))

$(B)/%.ops: $(EFW)/%.txt.gz
	@mkdir -p $(dir $@)
	python3 trace.py ops $< $@

b67-phy-ac: $(OBJS)
	gcc -no-pie -o $@ $(OBJS)

$(B)/%.o: $(REPO)/b67-next/%.c | $(B)
	gcc $(KFLAGS) -c $< -o $@

$(B)/bus.o: bus.c harness.h | $(B)
	gcc $(KFLAGS) -I. -c $< -o $@

$(B)/kshim.o: kshim.c harness.h | $(B)
	gcc $(KFLAGS) -c $< -o $@

$(B)/user.o: user.c harness.h | $(B)
	gcc $(UFLAGS) -c $< -o $@

$(B):
	mkdir -p $@

clean:
	rm -rf $(B) b67-phy-ac
