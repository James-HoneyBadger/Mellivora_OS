# SPDX-License-Identifier: GPL-3.0-only
CC ?= gcc
LD ?= ld
HOST_CC ?= cc
PYTHON ?= python3
BUILD = build
CFLAGS_PROBE = -m32 -march=pentium-m -Os -ffreestanding -fno-builtin \
  -fno-pie -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables \
  -fno-unwind-tables -mno-sse -mno-mmx -msoft-float -Wall -Wextra -Werror
OBJS = $(BUILD)/entry.o $(BUILD)/probe.o $(BUILD)/bootargs.o $(BUILD)/console.o

.PHONY: all check clean
all: $(BUILD)/mach_kernel

$(BUILD):
	mkdir -p $@

$(BUILD)/entry.o: entry.S | $(BUILD)
	$(CC) $(CFLAGS_PROBE) -c $< -o $@

$(BUILD)/%.o: %.c bootargs.h console.h probe.h | $(BUILD)
	$(CC) $(CFLAGS_PROBE) -c $< -o $@

$(BUILD)/probe.elf: $(OBJS) probe.ld
	$(LD) -m elf_i386 --build-id=none -T probe.ld -o $@ $(OBJS)

$(BUILD)/mach_kernel: $(BUILD)/probe.elf pack_macho.py
	$(PYTHON) pack_macho.py $< $@

$(BUILD)/test_console: test_console.c bootargs.c console.c probe.c bootargs.h console.h probe.h | $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror test_console.c bootargs.c console.c probe.c -o $@

check: $(BUILD)/mach_kernel $(BUILD)/test_console
	$(BUILD)/test_console
	$(PYTHON) -m unittest -v test_pack_macho.py

clean:
	rm -rf $(BUILD)
