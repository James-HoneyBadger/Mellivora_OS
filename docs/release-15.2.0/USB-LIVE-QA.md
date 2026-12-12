# Live USB — experimental physical boot medium

The optical ISO is not an isohybrid image. `install/tools/build_live_usb.py`
wraps the exact live ISO in a raw BIOS USB-HDD image with a dedicated stage 1
and the same live loader compiled for 512-byte EDD reads. The archive and
kernel bytes are unchanged. No UEFI or Secure Boot support. Some firmware
requires a partitioned USB device; this initial raw image has no partition table.

Build (new output file only):

```
python3 install/tools/build_live_usb.py --iso mellivora-live.iso --out mellivora-live-usb.img
python3 tests/test_live.py --usb --iso mellivora-live-usb.img
```

Boot menu: 1 Try (RAM root), 2 Install (destructive, explicit target selection),
3 Diagnostics, 4 instructions to remove the USB and restart. Option 4 does
not guess the internal BIOS drive number. The installer supports ATA targets;
AHCI-only, NVMe and physical hardware have not been qualified for installation.

For first bare-metal trial use a spare USB drive, verified backups, legacy
BIOS boot (USB-HDD), and only option 1. Do not change SATA mode, partition or
format any internal drive. If feasible disconnect internal storage for the
first boot. Reboot without the USB to return to the original OS. A VM test is
not proof of physical hardware compatibility.

## Dell first boot (2026-12-11)

BIOS boot from USB and native kernel execution succeeded. Core 2 6600 at
2.40 GHz with SSE2, 504 MB reported RAM, ATA hard disk and ATAPI CD-ROM were
identified. RAM root formatting reported success, but population failed and
the protective halt worked. Internal disk integrity has not been independently
verified on the Dell. Do not install yet.

DX2 diagnostic build: detailed VGA and serial error codes. Code 1 = invalid
header/size, 2 = unreasonable entry count, 3 = checksum mismatch (expected and
actual CRC on screen), 4 = entry bounds/type/string validation, 5 = parent
lookup, 6 = file creation, 7 = directory creation. The loader now passes the
E820 count as a zero-extended word and bounds the map entries. These are
hardening changes, not a demonstrated fix for the Dell's failure.

DX3: independently reserve 8–52 MiB from physical allocation in live mode;
record archive header before/after PMM. All three USB live regression cases
passed. Dell firmware subsequently refused the USB; Mac did not enumerate the
suspect stick. This does not establish that DX3 damaged the stick.

DX4: rebuild from source; retry short/failed BIOS EDD reads; preserve DS/ES
around disk and extended-memory BIOS calls; record archive magic at the loader
handoff, before PMM, after PMM and on failure. Expected magic 5241564D.
Retain raw BIOS USB image layout; no writes to host disks. Physical hardware
remains experimental; Try only, preferably with internal storage disconnected.
