# SPDX-License-Identifier: GPL-2.0
#
# b67's AC-PHY (b67-next/phy_ac.c) against the BCM4366c0's own firmware, the
# efw-monitor-dbg capture of b43-next-traces bcm43664-rev4/askey-rtv1907
# (traces/efw-full). The driver's files are compiled as they are, against
# the kernel headers, as ../integration does (KVER, K and KG as there); the
# bus under them is bus.c and user.c, which log the accesses and answer the
# reads from the capture.
#
#   make check     every segment of SEGMENTS, scored; fails under MIN
#   make gen       phy_ac.c's steps and tables_phy_ac.[ch] from the capture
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

BOARD := $(TRACES)/bcm43664-rev4/askey-rtv1907/traces/efw-full
CAPTURE := $(B)/full.ops

# A segment: name, mode, chanspec, first and last seq of the capture
SEGMENTS := up-36:init:d024:18426:258ed \
	    sw-40:switch:d028:26519:2cf06 \
	    sw-44:switch:d02c:2da75:34462 \
	    sw-48:switch:d030:34fc2:3b9af \
	    sw-149:switch:d095:3c598:42f8b \
	    sw-153:switch:d099:43aeb:4a4d8 \
	    sw-157:switch:d09d:4b037:51a24 \
	    sw-161:switch:d0a1:525f9:58fe6 \
	    sw-165:switch:d0a5:59b4b:60534 \
	    sw-52:switch:d034:6109a:67a87 \
	    sw-56:switch:d038:6861d:6f010 \
	    sw-60:switch:d03c:6fb33:76520 \
	    sw-64:switch:d040:77042:7da2f \
	    sw-100:switch:d064:7e5c6:84fb3 \
	    sw-104:switch:d068:85adb:8c4c8 \
	    sw-108:switch:d06c:8cfeb:939de \
	    sw-112:switch:d070:94576:9af63 \
	    sw-116:switch:d074:9ba86:a2473 \
	    sw-120:switch:d078:a2f9a:a9987 \
	    sw-124:switch:d07c:aa51e:b0f0b \
	    sw-128:switch:d080:b1a2d:b841a \
	    sw-132:switch:d084:b8f3d:bf92a \
	    sw-136:switch:d088:c0c89:c7676 \
	    sw-140:switch:d08c:c8199:ceb86 \
	    sw-144:switch:d090:cf6a8:d6095 \
	    ret-36:switch:d024:d6c38:dd62c

# The least score of an init (without the up's calibration) and a switch, in
# percent of the capture's ops
MIN_init := 89.6
MIN_switch := 99.9

.PHONY: check gen clean
check: b67-phy-ac $(CAPTURE)
	@fail=0; for s in $(SEGMENTS); do \
	    set -- $$(echo $$s | tr : ' '); \
	    python3 trace.py oracle $(CAPTURE) $$4 $$5 $(B)/$$1.oracle && \
	    python3 trace.py cut $(CAPTURE) $$4 $$5 $(B)/$$1.want && \
	    { ./b67-phy-ac $(B)/$$1.oracle $$2 $$3 > $(B)/$$1.raw || true; } && \
	    python3 trace.py ops $(B)/$$1.raw $(B)/$$1.ops && \
	    python3 trace.py cut $(B)/$$1.ops 0 ffffffff $(B)/$$1.got && \
	    printf '%-10s ' $$1 && \
	    python3 trace.py score $(B)/$$1.want $(B)/$$1.got \
		--min $$([ $$2 = init ] && echo $(MIN_init) || echo $(MIN_switch)) \
		|| fail=1; \
	done; exit $$fail

gen: $(CAPTURE)
	python3 gen.py $(CAPTURE) $(REPO)

$(CAPTURE): $(BOARD)/full.txt.gz | $(B)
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
