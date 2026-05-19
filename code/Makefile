# ============================================================
# Makefile for HW_BP Kernel Module
# ============================================================
# Usage:
#   make                  - Build against running kernel
#   make KERN_SRC=/path   - Build against specific kernel source
#   make clean            - Clean build artifacts
#   make load             - Load module (needs root)
#   make unload           - Unload module (needs root)
#   make reload           - Reload module
# ============================================================

# Kernel source directory
KERN_SRC ?= /lib/modules/$(shell uname -r)/build

# Module name
obj-m := hw_bp_driver.o

# Source files
hw_bp_driver-objs := hw_bp_driver.o

# Extra compile flags
ccflags-y += -Wno-declaration-after-statement
ccflags-y += -Wno-unused-function
ccflags-$(CONFIG_HW_BP_DEBUG) += -DHW_BP_DEBUG

# Default target
all: modules

modules:
	@echo "========================================"
	@echo "  Building HW_BP Driver"
	@echo "  Kernel: $(KERN_SRC)"
	@echo "========================================"
	$(MAKE) -C $(KERN_SRC) M=$(PWD) modules
	@echo ""
	@echo "  Build complete: hw_bp_driver.ko"
	@echo "========================================"

modules_install:
	$(MAKE) -C $(KERN_SRC) M=$(PWD) modules_install

clean:
	$(MAKE) -C $(KERN_SRC) M=$(PWD) clean
	rm -f Module.symvers Module.markers modules.order

# Load / unload helpers (requires root)
load:
	@if lsmod | grep -q hw_bp_driver; then \
		echo "[!] Module already loaded, use 'make reload'"; \
		exit 1; \
	fi
	@echo "[+] Loading hw_bp_driver.ko..."
	insmod hw_bp_driver.ko || sudo insmod hw_bp_driver.ko
	@echo "[+] Done. Check dmesg for status."

unload:
	@echo "[-] Unloading hw_bp_driver..."
	rmmod hw_bp_driver 2>/dev/null || sudo rmmod hw_bp_driver 2>/dev/null || true
	@echo "[-] Done."

reload: unload load

# Device node helper
node:
	@echo "[+] Creating device node..."
	@MAJOR=$$(grep hw_bp_class /proc/devices | awk '{print $$1}' | head -1); \
	if [ -n "$$MAJOR" ]; then \
		mknod /dev/niuto01 c $$MAJOR 0 2>/dev/null || sudo mknod /dev/niuto01 c $$MAJOR 0 2>/dev/null; \
		chmod 666 /dev/niuto01 2>/dev/null || sudo chmod 666 /dev/niuto01; \
		echo "[+] /dev/niuto01 created (major=$$MAJOR)"; \
	else \
		echo "[!] Driver not loaded or major number not found"; \
		exit 1; \
	fi

# Quick status check
status:
	@echo "=== HW_BP Driver Status ==="
	@if lsmod | grep -q hw_bp_driver; then \
		echo "Module: LOADED"; \
		lsmod | grep hw_bp_driver | head -1; \
	else \
		echo "Module: NOT LOADED"; \
	fi
	@echo ""
	@if [ -e /dev/niuto01 ]; then \
		echo "Device: EXISTS"; \
		ls -la /dev/niuto01 2>/dev/null; \
	else \
		echo "Device: NOT FOUND"; \
	fi
	@echo ""
	@echo "Recent dmesg:"
	@dmesg | grep "HW_BP" | tail -5 || echo "(no HW_BP messages)"

.PHONY: all modules modules_install clean load unload reload node status
