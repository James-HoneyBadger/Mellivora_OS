# SPDX-License-Identifier: GPL-3.0-only
CC=gcc
CXX=g++
LD=ld
FLAGS=-m32 -march=pentium-m -Os -ffreestanding -fno-builtin -fno-pie -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables -mno-sse -mno-mmx -msoft-float -Wall -Wextra -Werror
CPP=-std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -DHB_BOOT_MELLIVORA
SRC=entry.S wrapper.cpp uhci.cpp input.cpp runtime.c
HDR=$(wildcard *.h *.hpp)
.PHONY: all clean
all: build/usb.bin build/usb-qemu.bin
build:
	mkdir -p build
build/%.o: %.cpp $(HDR) | build
	$(CXX) $(FLAGS) $(CPP) -c $< -o $@
build/uhci-qemu.o: uhci.cpp $(HDR) | build
	$(CXX) $(FLAGS) $(CPP) -DHB_BOOT_QEMU -c $< -o $@
build/entry.o: entry.S | build
	$(CC) $(FLAGS) -c $< -o $@
build/runtime.o: runtime.c | build
	$(CC) $(FLAGS) -c $< -o $@
build/usb.elf: build/entry.o build/wrapper.o build/uhci.o build/input.o build/runtime.o blob.ld
	$(LD) -m elf_i386 --build-id=none -T blob.ld -o $@ $(filter %.o,$^)
build/usb-qemu.elf: build/entry.o build/wrapper.o build/uhci-qemu.o build/input.o build/runtime.o blob.ld
	$(LD) -m elf_i386 --build-id=none -T blob.ld -o $@ $(filter %.o,$^)
build/%.bin: build/%.elf
	objcopy -O binary $< $@
clean:
	rm -rf build
