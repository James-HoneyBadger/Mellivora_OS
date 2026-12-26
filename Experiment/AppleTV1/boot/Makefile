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

.PHONY: all check clean handoff payload check-handoff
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

# Explicit, separate target: never replace the original HDMI-only probe.
HANDOFF_OBJS = $(BUILD)/entry.o $(BUILD)/bootargs.o $(BUILD)/console.o \
               $(BUILD)/handoff.o $(BUILD)/plan.o $(BUILD)/trampoline.o $(BUILD)/payload.o

payload: | $(BUILD)
	@test -n "$(KERNEL)" -a -n "$(ARCHIVE)" || { echo "Provide KERNEL and ARCHIVE"; exit 1; }
	$(PYTHON) handoff/prepare_payload.py "$(KERNEL)" "$(ARCHIVE)" $(BUILD)

$(BUILD)/handoff.o: handoff/handoff.c handoff/plan.h handoff/layout.h bootargs.h console.h | $(BUILD)
	$(CC) $(CFLAGS_PROBE) -c $< -o $@

$(BUILD)/plan.o: handoff/plan.c handoff/plan.h handoff/layout.h bootargs.h | $(BUILD)
	$(CC) $(CFLAGS_PROBE) -c $< -o $@

$(BUILD)/trampoline.o: handoff/trampoline.S | $(BUILD)
	$(CC) $(CFLAGS_PROBE) -c $< -o $@

$(BUILD)/payload.o: handoff/payload.S payload
	$(CC) $(CFLAGS_PROBE) -c $< -o $@

$(BUILD)/handoff.elf: $(HANDOFF_OBJS) probe.ld
	$(LD) -m elf_i386 --build-id=none -T probe.ld -o $@ $(HANDOFF_OBJS)

handoff: $(BUILD)/handoff.elf
	$(PYTHON) pack_macho.py --handoff $< $(BUILD)/mach_kernel.handoff

$(BUILD)/test_plan: handoff/test_plan.c handoff/plan.c handoff/plan.h handoff/layout.h bootargs.c bootargs.h | $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror handoff/test_plan.c handoff/plan.c bootargs.c -o $@

check-handoff: $(BUILD)/test_plan
	$(BUILD)/test_plan
	$(PYTHON) -m unittest -v handoff/test_payload.py

clean:
	rm -rf $(BUILD)
