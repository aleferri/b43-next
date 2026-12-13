# SPDX-License-Identifier: GPL-2.0
#
#   make [KVER=...] [KSRC=...] [B67_BCMA=...]
#   make install          the module, in extra/b67
#   make uninstall
#
# B67_BCMA is the b67-bcma tree, built first: b67 takes its headers and its
# Module.symvers. The build itself is in Kbuild.

KVER ?= $(shell uname -r)
KSRC ?= /lib/modules/$(KVER)/build
B67_BCMA ?= $(CURDIR)/../b67-bcma
MODDIR := extra/b67

b67-bcma := $(abspath $(B67_BCMA))
kbuild := -C $(KSRC) M=$(CURDIR) B67_BCMA=$(b67-bcma) \
	  KBUILD_EXTRA_SYMBOLS=$(b67-bcma)/Module.symvers

all: modules

modules:
	$(MAKE) $(kbuild) modules

install: modules
	$(MAKE) $(kbuild) INSTALL_MOD_DIR=$(MODDIR) modules_install
	depmod -a $(KVER)

uninstall:
	rm -f /lib/modules/$(KVER)/$(MODDIR)/b67.ko*
	depmod -a $(KVER)

clean:
	$(MAKE) $(kbuild) clean

.PHONY: all modules install uninstall clean
