;
; Mellivora OS - 32-bit Protected Mode Kernel
;
; Loaded at 0x00100000 (1MB) by stage 2.
; Flat memory model, full 4GB address space.
;
; Components:
;   Mellivora  - Kernel (this file + kernel/*.inc)
;   Ratel      - Init system (hardware & subsystem initialization)
;   HB Lair    - Interactive command shell (Honey Badger Lair)
;   HBFS       - Honey Badger File System
;   HBU        - Honey Badger Utilities (GNU-like user-space tools)
;
; Features:
;   - Physical memory manager (bitmap allocator, 4KB pages, up to 4GB)
;   - IDT with full ISR/IRQ handling
;   - PIC remapped to INT 0x20-0x2F
;   - PIT timer at 100 Hz
;   - PS/2 keyboard driver with scancode translation
;   - VGA text mode driver (80x25, 16 colors, scrolling)
;   - ATA PIO disk driver (LBA48, up to 64GB per drive)
;   - Custom filesystem (HBFS - Honey Badger File System)
;   - Syscall interface via INT 0x80
;   - Interactive command shell
;
; Target: Pentium 4
;

[BITS 32]

%ifdef ATV1_CONTROLLED_INIT
%ifndef ATV1_HANDOFF_PROBE
%error ATV1_CONTROLLED_INIT requires ATV1_HANDOFF_PROBE
%endif
%endif

; The shipping image is a flat binary with a fixed load address. The same
; source also assembles as ELF32 (make symbols) so GDB has a symbol table:
; without ORG the symbols are section-relative, and the debugger adds the
; 1 MB load base with `add-symbol-file kernel.elf 0x00100000`.
%ifdef ATV1_RESIDENT_G3
%define ATV1_LOAD_BASE 0x04000000
%else
%define ATV1_LOAD_BASE 0x00100000
%endif
%ifdef KERNEL_ELF
        ; no ORG: ELF symbols are offsets from the load base
%else
[ORG ATV1_LOAD_BASE]
%endif

;=======================================================================
; CONSTANTS
;=======================================================================

; Append a boot-log record without disturbing the caller. The boot path is a
; sequence of calls that each leave registers in use, and a diagnostic that has
; to be reasoned about at every call site is one that never gets added.
%macro LOGBOOT 2
        push eax
        push esi
        mov al, %1
        mov esi, %2
        call bootlog_write
        pop esi
        pop eax
%endmacro


; Memory layout — everything from KERNEL_BASE up to KERNEL_RESERVED_END is
; claimed by the kernel: image, program window, page tables, PMM bitmap/tags
; and the heap window.  pmm_init frees only memory at or above
; KERNEL_RESERVED_END; anything lower must never reach the buddy allocator or
; it will hand out the kernel's own metadata.
; Keep in sync with docs/TECHNICAL_REFERENCE.md and populate.py.
KERNEL_BASE         equ ATV1_LOAD_BASE
%ifdef ATV1_HANDOFF_PROBE
%ifdef ATV1_RESIDENT_G3
KERNEL_STACK        equ 0x046F0000      ; Apple TV guard: reserved high stack
%else
KERNEL_STACK        equ 0x007F0000      ; Apple TV guard: reserved high stack
%endif
%else
KERNEL_STACK        equ 0x009FC00       ; Top of conventional memory for kernel stack
%endif
; The image gets everything from KERNEL_BASE up to PROGRAM_BASE: a 4 MB window
; (8192 sectors on disk, guarded by the kernel_sectors.inc rule in the Makefile).
; It was 2 MB, which the tree had filled to the last sector; the wave's storage
; work needs the room. Growing it further means moving PROGRAM_BASE and every
; structure above it, not just this constant.
%ifdef ATV1_RESIDENT_G3
PROGRAM_BASE        equ 0x04400000      ; Programs load at 5MB
%else
PROGRAM_BASE        equ 0x00500000      ; Programs load at 5MB
%endif
KERNEL_MAX_SIZE     equ PROGRAM_BASE - KERNEL_BASE
%ifdef ATV1_RESIDENT_G3
PROGRAM_END_ADDR    equ 0x04500000      ; End of static program area (for sbrk)
%else
PROGRAM_END_ADDR    equ 0x00600000      ; End of static program area (for sbrk)
%endif
PROGRAM_MAX_SIZE    equ 0x00100000      ; Max 1MB per program = END - BASE
%ifdef ATV1_RESIDENT_G3
PMM_BITMAP          equ 0x04620000      ; Physical memory bitmap (128KB)
%else
PMM_BITMAP          equ 0x00720000      ; Physical memory bitmap (128KB)
%endif
                                        ; 0x611000-0x711000 is now 256 page tables
                                        ; (1MB): every frame the allocator owns is
                                        ; identity-mapped, so the bitmap and the
                                        ; heap window moved up.
%ifdef ATV1_RESIDENT_G3
HEAP_BASE           equ 0x04680000      ; Kernel heap window (currently unused)
%else
HEAP_BASE           equ 0x00780000      ; Kernel heap window (currently unused)
%endif
%ifdef ATV1_RESIDENT_G3
KERNEL_RESERVED_END equ 0x04700000      ; 8MB — lower bound of PMM-managed memory
%else
KERNEL_RESERVED_END equ 0x00800000      ; 8MB — lower bound of PMM-managed memory
%endif
BG_PROG_PAGES       equ 256             ; Pages per background program slot (1MB)
BG_STACK_PAGES      equ 16             ; Pages per background task user stack (64KB)

; User stack. It lives at the top of the program window, below the exit
; trampoline. Only the top USER_STACK_INIT_PAGES pages are mapped when a task
; starts; the pages below them are left unmapped so that
;   * a stack overflow faults instead of silently overwriting the heap, and
;   * the fault handler can grow the stack on demand (up to the hard cap).
; USER_STACK_BASE itself is a permanent guard page: it is never mapped, so the
; task that runs into it is killed while the rest of the system keeps running.
USER_STACK_MAX_PAGES  equ 64                                  ; 256 KB hard cap
USER_STACK_INIT_PAGES equ 16                                  ; 64 KB mapped at exec
USER_STACK_BASE       equ PROGRAM_END_ADDR - USER_STACK_MAX_PAGES * 4096
; Where a program's shared libraries are staged while their imports are
; resolved. A library lives in the task's own address space once it is mapped;
; the file has to sit somewhere readable first, and the top of the window above
; the program image is the only region free at that moment (the heap has not
; grown yet and the stack is below). LIB_MAX_MODULES slots of LIB_SLOT_SIZE.
LIB_MAX_MODULES       equ 4
LIB_SLOT_SIZE         equ 32768                               ; 32 KB per module
LIB_STAGE_BASE        equ USER_STACK_BASE - LIB_MAX_MODULES * LIB_SLOT_SIZE
; Stack ASLR: the stack top starts up to this many pages below the window top,
; and the trampoline and initial ESP move with it. It has to stay well under
; USER_STACK_MAX_PAGES - USER_STACK_INIT_PAGES so the stack can still grow.
STACK_ASLR_PAGES      equ 16
STACK_GROWTH_SLACK    equ 16                                  ; pages one fault may skip

; mmap protection bits (mirror of programs/syscalls.inc)
PROT_NONE           equ 0
PROT_READ           equ 1
PROT_WRITE          equ 2
PROT_EXEC           equ 4

; Per-task mmap area records (kernel/vm.inc, storage in kernel/data.inc).
; Defined here because sched.inc and paging.inc are included before vm.inc.
;
;   start    first virtual address (page aligned)
;   pages    page count
;   prot     PROT_* mask
;   sector   first file sector (LBA + 1) backing the area; 0 = anonymous
;   end      exclusive end address
;   blocks   file blocks present from `sector`; later pages read as zero
;            (a file mapping whose last page is short, or which runs past EOF)
;   flags    VM_MAP_* bits that are not a protection (currently VM_MAP_SHARED)
VM_AREA_SIZE        equ 40
VM_AREAS_PER_TASK   equ 32
VMA_START           equ 0
VMA_PAGES           equ 4
VMA_PROT            equ 8
VMA_SECTOR          equ 12
VMA_END             equ 16
VMA_BLOCKS          equ 20
VMA_FLAGS           equ 24
; Chunked file mappings (a compressed file) keep their own two words: the file's
; plaintext size and its chunk table's first block. A chunk is decoded straight
; into the faulting frame, so these pages are private and never shared.
VMA_CSIZE           equ 28
VMA_CSTART          equ 32
VMA_COFF            equ 36
; COW_MAX_PAGES (the copy-on-write refcount table size) is derived from
; USER_DEMAND_BASE_MAX in kernel/paging.inc; cow_ref in data.inc is that big.

; Same boot-info wire format, relocated away from the IVT/BDA for ATV1.
%ifdef ATV1_HANDOFF_PROBE
%ifdef ATV1_RESIDENT_G3
BOOTINFO_BASE       equ 0x046F0000
%else
BOOTINFO_BASE       equ 0x007F0000
%endif
%else
BOOTINFO_BASE       equ 0x500
%endif
BOOTINFO_DRIVE      equ BOOTINFO_BASE + 0x00
BOOTINFO_MMAP_CNT   equ BOOTINFO_BASE + 0x04
BOOTINFO_MMAP_PTR   equ BOOTINFO_BASE + 0x08
BOOTINFO_LIVE       equ BOOTINFO_BASE + 0x0C       ; 1 = booted from live optical media
BOOTINFO_ARC_BASE   equ BOOTINFO_BASE + 0x10       ; physical address of the live file archive
BOOTINFO_ARC_SIZE   equ BOOTINFO_BASE + 0x14       ; archive size in bytes
BOOTINFO_ROOT_BASE  equ BOOTINFO_BASE + 0x18       ; physical address of the RAM root volume
BOOTINFO_ROOT_SECS  equ BOOTINFO_BASE + 0x1C       ; RAM root size in 512-byte sectors
BOOTINFO_KERNEL_SIZE equ BOOTINFO_BASE + 0x20      ; kernel image size in bytes (native install
                                    ; copies the running kernel from memory)
BOOTINFO_BOOTMODE   equ BOOTINFO_BASE + 0x24       ; byte: 1 = auto-run installer, 2 = diagnostics
BOOTINFO_ARC_HEADER equ BOOTINFO_BASE + 0x28

; VGA text mode
VGA_BASE            equ 0xB8000
VGA_WIDTH           equ 80
VGA_HEIGHT          equ 25
VGA_SIZE            equ VGA_WIDTH * VGA_HEIGHT * 2

; Colors
COLOR_DEFAULT       equ 0x07           ; Light gray on black
COLOR_HEADER        equ 0x1F           ; White on blue
COLOR_ERROR         equ 0x4F           ; White on red
COLOR_SUCCESS       equ 0x2F           ; White on green
COLOR_PROMPT        equ 0x0A           ; Light green on black
COLOR_INFO          equ 0x0B           ; Light cyan on black
COLOR_EXEC          equ 0x0E           ; Yellow on black
COLOR_BATCH         equ 0x0D           ; Light magenta on black

; PIC ports
PIC1_CMD            equ 0x20
PIC1_DATA           equ 0x21
PIC2_CMD            equ 0xA0
PIC2_DATA           equ 0xA1
ELCR1               equ 0x4D0          ; edge/level control, IRQ 0-7
ELCR2               equ 0x4D1          ; edge/level control, IRQ 8-15

; PIT
PIT_FREQ            equ 1193182
PIT_HZ              equ 100
PIT_DIVISOR         equ PIT_FREQ / PIT_HZ
PIT_CH0             equ 0x40
PIT_CMD             equ 0x43

; Keyboard
KB_DATA             equ 0x60
KB_STATUS           equ 0x64
KB_BUFFER_SIZE      equ 256

; ATA PIO ports (primary). The secondary channel's equivalents are added for
; the multi-device driver; the primary names stay so callers that only ever
; addressed the first disk (the DMA path, the legacy port numbers) keep their
; meaning instead of silently changing device.
ATA_DATA            equ 0x1F0
ATA_ERROR           equ 0x1F1
ATA_SECCOUNT        equ 0x1F2
ATA_LBA_LO          equ 0x1F3
ATA_LBA_MID         equ 0x1F4
ATA_LBA_HI          equ 0x1F5
ATA_DRIVE           equ 0x1F6
ATA_CMD             equ 0x1F7
ATA_STATUS          equ 0x1F7
ATA_CONTROL         equ 0x3F6

; Secondary ATA PIO ports
ATA_DATA_SEC        equ 0x170
ATA_ERROR_SEC       equ 0x171
ATA_SECCOUNT_SEC    equ 0x172
ATA_LBA_LO_SEC      equ 0x173
ATA_LBA_MID_SEC     equ 0x174
ATA_LBA_HI_SEC      equ 0x175
ATA_DRIVE_SEC       equ 0x176
ATA_CMD_SEC         equ 0x177
ATA_STATUS_SEC      equ 0x177
ATA_CONTROL_SEC     equ 0x376

; Task-file register offsets from the DATA port base of a channel. The DATA
; register is base+0, so a device record stores the base and every other
; register is reached by adding one of these.
ATA_OFF_ERROR       equ 1
ATA_OFF_SECCOUNT    equ 2
ATA_OFF_LBA_LO      equ 3
ATA_OFF_LBA_MID     equ 4
ATA_OFF_LBA_HI      equ 5
ATA_OFF_DRIVE       equ 6
ATA_OFF_CMD         equ 7

; ATA commands
ATA_CMD_READ        equ 0x24           ; READ SECTORS EXT (LBA48)
ATA_CMD_WRITE       equ 0x34           ; WRITE SECTORS EXT (LBA48)
ATA_CMD_IDENTIFY    equ 0xEC
ATA_CMD_FLUSH       equ 0xE7

; Arrow key codes (returned by keyboard driver)
KEY_UP              equ 0x80
KEY_DOWN            equ 0x81
KEY_LEFT            equ 0x82
KEY_RIGHT           equ 0x83
KEY_PGUP            equ 0x84        ; v9.0: Page Up
KEY_PGDN            equ 0x85        ; v9.0: Page Down

; ATA status bits
ATA_SR_BSY          equ 0x80
ATA_SR_DRDY         equ 0x40
ATA_SR_DRQ          equ 0x08
ATA_SR_ERR          equ 0x01

; Filesystem constants (HBFS - Honey Badger File System)
HBFS_MAGIC           equ 0x48424653     ; 'HBFS'
HBFS_BLOCK_SIZE      equ 4096           ; 4KB blocks
HBFS_SECTORS_PER_BLK equ HBFS_BLOCK_SIZE / 512
HBFS_MAX_FILENAME    equ 252            ; 252 chars + null
HBFS_DIR_ENTRY_SIZE  equ 288            ; Filename(253) + type(1) + flags(2) + size(4) +
                                       ; start_block(4) + blocks(4) + created(4) +
                                       ; modified(4) + reserved(12) = 288
HBFS_ROOT_DIR_BLOCKS equ 32            ; Root directory uses 32 blocks (supports 455 entries)
HBFS_ROOT_DIR_SECTS  equ HBFS_ROOT_DIR_BLOCKS * HBFS_SECTORS_PER_BLK ; 256 sectors
HBFS_ROOT_DIR_SIZE   equ HBFS_ROOT_DIR_BLOCKS * HBFS_BLOCK_SIZE      ; 131072 bytes
HBFS_MAX_FILES       equ HBFS_ROOT_DIR_SIZE / HBFS_DIR_ENTRY_SIZE    ; 455 entries
HBFS_SUBDIR_BLOCKS   equ 32            ; Subdirectories are the size of the root (455
                                       ; entries each). At 16 blocks /bin filled up and
                                       ; the populator started dropping programs.
; HBFS on-disk layout — all LBAs derived from HBFS_SUPERBLOCK_LBA.
; HBFS_SUPERBLOCK_LBA must be > (33 + KERNEL_SECTORS).
; KERNEL_SECTORS is generated into kernel_sectors.inc by the Makefile from the
; assembled binary, and that rule hard-fails the build above 8192 sectors (the
; 4 MB window KERNEL_BASE..PROGRAM_BASE). Do NOT hard-code a sector count here —
; a number in a comment silently drifts out of date. If the kernel ever really
; does exceed 8192 sectors, move PROGRAM_BASE and the rest of the layout above
; it, then raise this value AND the matching constant in populate.py.
KERNEL_LBA           equ 33            ; First LBA of the kernel image
KERNEL_MAX_SECTORS   equ KERNEL_MAX_SIZE / 512                      ; 8192
; = KERNEL_LBA + KERNEL_MAX_SECTORS + 256: the end of the kernel's window plus
; 128 KiB of slack, so a kernel that outgrows the window fails in the loader
; instead of landing on the superblock.
HBFS_SUPERBLOCK_LBA  equ 8481          ; First LBA of HBFS (past the kernel window)
HBFS_BITMAP_START    equ HBFS_SUPERBLOCK_LBA + 1
HBFS_BITMAP_BLOCKS   equ 16            ; 16 blocks for bitmap (covers 524288 blocks)
HBFS_BITMAP_SECTS    equ HBFS_BITMAP_BLOCKS * HBFS_SECTORS_PER_BLK ; 128 sectors
HBFS_BITMAP_SIZE     equ HBFS_BITMAP_BLOCKS * HBFS_BLOCK_SIZE       ; 65536 bytes
HBFS_TOTAL_BLOCKS    equ 523179        ; Data blocks in a 2048 MiB image
                                       ; (523180 blocks would run 1 KiB past the
                                       ; end); must match populate.py
HBFS_ROOT_DIR_START  equ HBFS_BITMAP_START + HBFS_BITMAP_SECTS      ; = HBFS_SUPERBLOCK_LBA + 129
HBFS_DATA_START      equ HBFS_ROOT_DIR_START + HBFS_ROOT_DIR_SECTS  ; = HBFS_SUPERBLOCK_LBA + 385

; v9.0 HBFS v2 — Write-Ahead Journal constants
; The journal occupies the first HBFS_JOURNAL_BLOCKS data-area blocks.
; File allocation is forced to start at block HBFS_JOURNAL_BLOCKS, so
; journal sectors are never overwritten by file data.
HBFS_VERSION_V2      equ 2
HBFS_JOURNAL_BLOCKS  equ 4            ; 4 blocks × 4KB = 16KB journal area
HBFS_JOURNAL_SECTS   equ HBFS_JOURNAL_BLOCKS * HBFS_SECTORS_PER_BLK ; 32 sectors
HBFS_JOURNAL_LBA     equ HBFS_DATA_START  ; Journal starts at first data LBA
HBFS_JRNL_MAGIC      equ 0x4A524E4C   ; 'JRNL'
HBFS_JRNL_T_PRE      equ 1            ; Journal entry type: pre-image
HBFS_JRNL_T_COMMIT   equ 2            ; Journal entry type: commit
; Journal record field offsets, shared with the host reference. A PRE header
; stores the CRC-32C of its pre-image at offset 16. A v4 COMMIT header stores
; the number of PRE records at offset 20 and a CRC-32C of the whole 512-byte
; commit sector (with the CRC field read as zero) at offset 24; v2/v3 commit
; headers keep the shorter 16-byte CRC at offset 16 instead.
HBFS_JRNL_PRE_CRC          equ 16     ; dword: CRC-32C of the pre-image sector
HBFS_JRNL_COMMIT_RECORDS   equ 20     ; dword: PRE records the commit covers
HBFS_JRNL_COMMIT_CRC       equ 24     ; dword: CRC-32C of the commit sector
; Offsets within the 512-byte superblock for journal fields
HBFS_SB_JRNL_STATE   equ 40          ; dword: 0=clean 1=transaction-in-progress
HBFS_SB_JRNL_PTR     equ 44          ; dword: next journal sector index (0 = first)
; Every transaction increments this counter; each journal record is stamped with
; it. Recovery only replays records carrying the current epoch, so stale records
; from an older transaction (still sitting in the circular log) can never be
; applied again.
HBFS_SB_JRNL_EPOCH   equ 56          ; dword: journal transaction epoch

; v10.0 HBFS v3 — Permissions, UID/GID, xattr, extended filename
; Directory entry layout is unchanged in byte count (288 bytes) but the
; previously-reserved bytes [276-287] now carry permission metadata:
;
;   [276-277]  mode     word  : Unix-style permission bits (12 low bits used)
;                               bit 11 = setuid, bit 10 = setgid, bit 9 = sticky
;                               bits 8-6 = owner rwx, bits 5-3 = group rwx,
;                               bits 2-0 = world rwx
;   [278-279]  uid      word  : owner user  ID  (0 = root)
;   [280-281]  gid      word  : owner group ID  (0 = root)
;   [282-283]  xattr_count  word  : number of xattr entries (0 = none)
;   [284-287]  xattr_lba    dword : LBA of first xattr block (0 = none)
;
; xattr block layout (one 4 KB block per file, up to 16 xattr entries):
;   Each entry: key(64 bytes) + value(64 bytes) = 128 bytes; 32 entries / block
;
HBFS_VERSION_V3      equ 3

; Directory entry v3 field offsets (relative to entry start)
HBFS_DE_NAME         equ 0            ; filename  (253 bytes, null-terminated)
HBFS_DE_TYPE         equ 253          ; file type (byte)
HBFS_DE_FLAGS        equ 254          ; flags     (word)
HBFS_DE_SIZE         equ 256          ; file size (dword)
HBFS_DE_BLOCK        equ 260          ; start block (dword)
HBFS_DE_BLKCNT       equ 264          ; block count (dword)
HBFS_DE_CTIME        equ 268          ; created timestamp (dword)
HBFS_DE_MTIME        equ 272          ; modified timestamp (dword)
; Previously reserved [276-287] — now v3 permission fields:
HBFS_DE_MODE         equ 276          ; Unix permission bits (word)
HBFS_DE_UID          equ 278          ; owner UID (word)
HBFS_DE_GID          equ 280          ; owner GID (word)
HBFS_DE_XATTR_COUNT  equ 282          ; xattr count (word)
HBFS_DE_XATTR_LBA    equ 284          ; xattr block LBA (dword)

; Default permission modes
HBFS_MODE_FILE_DEF   equ 0o644        ; rw-r--r-- (default file)
HBFS_MODE_DIR_DEF    equ 0o755        ; rwxr-xr-x (default directory)
HBFS_MODE_EXEC_DEF   equ 0o755        ; rwxr-xr-x (executable)

; xattr block constants
HBFS_XATTR_KEY_LEN   equ 64
HBFS_XATTR_VAL_LEN   equ 64
HBFS_XATTR_ENTRY_SIZE equ (HBFS_XATTR_KEY_LEN + HBFS_XATTR_VAL_LEN)  ; 128 bytes
HBFS_XATTR_PER_BLOCK equ (HBFS_BLOCK_SIZE / HBFS_XATTR_ENTRY_SIZE)    ; 32 entries


; File types (stored at byte 253 of directory entry)
FTYPE_FREE          equ 0
FTYPE_TEXT          equ 1              ; Text file
FTYPE_FILE          equ 1              ; Alias for backward compat
FTYPE_DIR           equ 2              ; Directory
FTYPE_EXEC          equ 3              ; Executable (flat binary or ELF)
FTYPE_BATCH         equ 4              ; Batch script
FTYPE_LINK          equ 5              ; Symbolic link
FTYPE_STREAM        equ 6              ; Alternate data stream ("file:stream")

; Syscall numbers (via INT 0x80)
SYS_EXIT            equ 0
SYS_PUTCHAR         equ 1
SYS_GETCHAR         equ 2
SYS_PRINT           equ 3
SYS_READ_KEY        equ 4
SYS_OPEN            equ 5
SYS_READ            equ 6
SYS_WRITE           equ 7
SYS_CLOSE           equ 8
SYS_DELETE          equ 9
SYS_SEEK            equ 10
SYS_STAT            equ 11
SYS_MKDIR           equ 12
SYS_READDIR         equ 13
SYS_SETCURSOR       equ 14
SYS_GETTIME         equ 15
SYS_SLEEP           equ 16
SYS_CLEAR           equ 17
SYS_SETCOLOR        equ 18
SYS_MALLOC          equ 19
SYS_FREE            equ 20
SYS_EXEC            equ 21
SYS_DISK_READ       equ 22
SYS_SBRK            equ 23      ; Adjust program break: EBX=increment -> EAX=old_brk/-1

LINE_BUFFER_SIZE    equ 1024
BATCH_BUFFER_SIZE   equ 32768           ; 32KB max batch script

; Directory entry field offsets
DIRENT_NAME         equ 0
DIRENT_TYPE         equ 253
DIRENT_FLAGS        equ 254
DIRENT_SIZE         equ 256
DIRENT_START_BLOCK  equ 260
DIRENT_BLOCK_COUNT  equ 264
DIRENT_CREATED      equ 268
DIRENT_MODIFIED     equ 272
DIRENT_PERMS        equ 276            ; v3.0: Permission bits (2 bytes, rwxrwxrwx = 9 bits)
DIRENT_OWNER        equ 278            ; v3.0: Owner UID (2 bytes)
; Bytes 280-287 still reserved

; Serial port (COM1)
COM1_PORT           equ 0x3F8

; Directory stack (for multi-level subdirectory navigation)
DIR_STACK_MAX       equ 16             ; Max nesting depth
DIR_STACK_ENTRY_SIZE equ 264           ; lba(4) + sects(4) + name(256)
COM1_LSR            equ 0x3FD

; RTC (CMOS)
RTC_INDEX           equ 0x70
RTC_DATA            equ 0x71

; PC Speaker
PIT_CH2             equ 0x42
SPEAKER_PORT        equ 0x61

; New syscall numbers (extending 0-35)
SYS_BEEP            equ 24
SYS_DATE            equ 25
SYS_CHDIR           equ 26
SYS_GETCWD          equ 27
SYS_SERIAL          equ 28
SYS_GETENV          equ 29
SYS_FREAD           equ 30      ; Read entire file: EBX=name ECX=buf -> EAX=bytes
SYS_FWRITE          equ 31      ; Write entire file: EBX=name ECX=buf EDX=size ESI=type(0=text)
SYS_GETARGS         equ 32      ; Get command-line args: EBX=buf -> EAX=length
SYS_SERIAL_IN       equ 33      ; Read char from serial: -> EAX=char
SYS_STDIN_READ      equ 34      ; Read piped stdin: EBX=buf -> EAX=bytes (-1 if none)
SYS_YIELD           equ 35      ; Cooperative yield: switch to next ready task
SYS_MOUSE           equ 36      ; Read mouse state: -> EAX=x, EBX=y, ECX=buttons
SYS_FRAMEBUF        equ 37      ; Framebuffer: EBX=sub (0=info,1=set,2=restore)
SYS_GUI             equ 38      ; Burrows GUI: EBX=sub-function
SYS_SOCKET          equ 39      ; Create socket: EBX=type(1=TCP,2=UDP) -> EAX=fd
SYS_CONNECT         equ 40      ; Connect: EBX=fd ECX=ip EDX=port -> EAX=0/-1
SYS_SEND            equ 41      ; Send: EBX=fd ECX=buf EDX=len -> EAX=bytes
SYS_RECV            equ 42      ; Recv: EBX=fd ECX=buf EDX=maxlen -> EAX=bytes
SYS_BIND            equ 43      ; Bind: EBX=fd ECX=port -> EAX=0/-1
SYS_LISTEN          equ 44      ; Listen: EBX=fd -> EAX=0/-1
SYS_ACCEPT          equ 45      ; Accept: EBX=fd -> EAX=new_fd
SYS_DNS             equ 46      ; DNS resolve: EBX=hostname -> EAX=ip
SYS_SOCKCLOSE       equ 47      ; Close socket: EBX=fd -> EAX=0
SYS_PING            equ 48      ; Ping: EBX=ip -> EAX=rtt_ticks/-1
SYS_SETDATE         equ 49      ; Set RTC: EBX=buf[s,m,h,d,mo,yr] ECX=century
SYS_AUDIO_PLAY      equ 50      ; Play PCM: EBX=buf ECX=len EDX=fmt -> EAX=0/-1
SYS_AUDIO_STOP      equ 51      ; Stop playback: -> EAX=0
SYS_AUDIO_STATUS    equ 52      ; Query audio: -> EAX=state EBX=present
SYS_KILL            equ 53      ; Kill task: EBX=pid -> EAX=0/-1
SYS_GETPID          equ 54      ; Get PID: -> EAX=pid
SYS_CLIPBOARD_COPY  equ 55      ; Copy to clipboard: EBX=buf ECX=len -> EAX=0
SYS_CLIPBOARD_PASTE equ 56      ; Paste clipboard: EBX=buf ECX=maxlen -> EAX=len
SYS_NOTIFY          equ 57      ; Post notification: EBX=text EDX=color -> EAX=0
SYS_FILE_OPEN_DLG   equ 58      ; Open file dialog: EBX=title EDX=filter -> EAX=1/0 ECX=name_buf
SYS_FILE_SAVE_DLG   equ 59      ; Save file dialog: EBX=title EDX=filter -> EAX=1/0 ECX=name_buf
SYS_PIPE_CREATE     equ 60      ; Create pipe: -> EAX=pipe_id (-1=fail)
SYS_PIPE_WRITE      equ 61      ; Write pipe: EBX=pipe_id ECX=buf EDX=len -> EAX=bytes_written
SYS_PIPE_READ       equ 62      ; Read pipe: EBX=pipe_id ECX=buf EDX=maxlen -> EAX=bytes_read
SYS_PIPE_CLOSE      equ 63      ; Close pipe: EBX=pipe_id -> EAX=0
SYS_SHMGET          equ 64      ; Get shared mem: EBX=key ECX=size -> EAX=shm_id
SYS_SHMADDR         equ 65      ; Get shm address: EBX=shm_id -> EAX=pointer
SYS_PROCLIST        equ 66      ; Get task info: EBX=slot(0-15) ECX=buf(16 bytes) -> EAX=0/-1
SYS_MEMINFO         equ 67      ; Get mem info: -> EAX=free_pages, EBX=total_free_pages_at_boot
; v3.0 syscalls
SYS_CHMOD           equ 68      ; Change permissions: EBX=filename ECX=perms -> EAX=0/-1
SYS_CHOWN           equ 69      ; Change owner: EBX=filename ECX=uid -> EAX=0/-1
SYS_SYMLINK         equ 70      ; Create symlink: EBX=linkname ECX=target -> EAX=0/-1
SYS_READLINK        equ 71      ; Read link: EBX=linkname ECX=buf -> EAX=len/-1

; v4.0 syscalls
SYS_SETPRIORITY     equ 72      ; Set priority: EBX=pid(0=self) ECX=prio -> EAX=0/-1
SYS_GETPRIORITY     equ 73      ; Get priority: EBX=pid(0=self) -> EAX=prio/-1
SYS_SIGNAL          equ 74      ; Send signal: EBX=pid ECX=signum -> EAX=0/-1
SYS_SETPGID         equ 75      ; Set PGID: EBX=pid(0=self) ECX=pgid(0=own) -> EAX=0/-1
SYS_GETPGID         equ 76      ; Get PGID: EBX=pid(0=self) -> EAX=pgid/-1
SYS_SIGMASK         equ 77      ; Signal mask: EBX=op ECX=mask -> EAX=old_mask/-1
SYS_TASKNAME        equ 78      ; Set task name: EBX=name_ptr -> EAX=0
SYS_REALLOC         equ 79      ; Realloc: EBX=ptr ECX=new_size -> EAX=new_ptr/0

; v8.0 graphics/IO syscalls (slots 80-101)
SYS_GETENV_SLOT     equ 80
SYS_DMESG_WRITE     equ 81
SYS_DMESG_READ      equ 82
SYS_RENAME          equ 83
SYS_RMDIR           equ 84
SYS_TRUNCATE        equ 85
SYS_CONNECT_NB      equ 86
SYS_POLL            equ 87
SYS_SEM_CREATE      equ 88
SYS_SEM_WAIT        equ 89
SYS_SEM_POST        equ 90
SYS_SEM_CLOSE       equ 91
SYS_WAITPID         equ 92
SYS_GETMTIME        equ 93
SYS_SETMTIME        equ 94
SYS_DRAW_LINE       equ 95      ; Draw Bresenham line: EBX=x0 ECX=y0 EDX=x1 ESI=y1 EDI=color
SYS_DRAW_TRIANGLE   equ 96      ; Fill triangle: EBX=x0|(y0<<16) ECX=x1|(y1<<16) EDX=x2|(y2<<16) ESI=color
SYS_BLIT            equ 97      ; Sprite blit: EBX=src ECX=dx EDX=dy ESI=w|(h<<16) EDI=colorkey
SYS_DIRTY_PRESENT   equ 98      ; Present dirty rect to LFB
SYS_PSF_LOAD        equ 99      ; Load PSF2 font: EBX=filename -> EAX=0/-1
SYS_PSF_CHAR        equ 100     ; Draw PSF2 char: EBX=x ECX=y EDX=codepoint ESI=fg_color
SYS_PCI_FIND        equ 101     ; Find PCI device: EBX=vendor ECX=device_id -> EAX=bdf/-1
SYS_GETPPID         equ 102     ; Get parent PID -> EAX=ppid

; ---------------------------------------------------------------------
; v9.0 syscalls (103-115)
; Declared here as well as in programs/syscalls.inc so that
; tools/validate_syscalls.py can check the two headers against each other AND
; against the positional dispatch table in kernel/syscall.inc. These numbers
; used to exist only in the user header, which meant the whole v9.0/v10.0/v11.0
; range (103-180) was never cross-checked.
; ---------------------------------------------------------------------
SYS_FORK            equ 103     ; -> EAX=child_pid (parent) / 0 (child) / -1
SYS_DEFRAG          equ 104     ; Defragment HBFS: -> EAX=0/-1
SYS_TLS_CONNECT     equ 105     ; TLS 1.2 stub: EBX=fd -> EAX=0/-1
SYS_AUDIO_REC_START equ 106     ; Start AC97 recording: EBX=buf ECX=max -> EAX=0/-1
SYS_AUDIO_REC_READ  equ 107     ; Read recorded PCM: EBX=buf ECX=max -> EAX=bytes/-1
SYS_AUDIO_REC_STOP  equ 108     ; Stop recording -> EAX=0
SYS_AUDIO_OPEN      equ 109     ; Open mixer channel: EBX=fmt ECX=rate -> EAX=ch/-1
SYS_AUDIO_WRITE     equ 110     ; Write to mixer: EBX=ch ECX=buf EDX=len -> EAX=bytes
SYS_AUDIO_CLOSE_CHAN equ 111    ; Close mixer channel: EBX=ch -> EAX=0
SYS_MSGQ_CREATE     equ 112     ; Create message queue: EBX=key ECX=max_msgs -> EAX=qid/-1
SYS_MSGQ_SEND       equ 113     ; Send: EBX=qid ECX=buf EDX=len -> EAX=0/-1
SYS_MSGQ_RECV       equ 114     ; Recv: EBX=qid ECX=buf EDX=max -> EAX=bytes/-1
SYS_MSGQ_CLOSE      equ 115     ; Destroy queue: EBX=qid -> EAX=0/-1

; ---------------------------------------------------------------------
; v10.0 POSIX compatibility extensions + compositor surfaces (116-142)
; ---------------------------------------------------------------------
SYS_DUP             equ 116     ; dup(fd) -> EAX=new_fd/-1
SYS_DUP2            equ 117     ; dup2(src,dst) -> EAX=dst/-1
SYS_FCNTL           equ 118     ; fcntl(fd,cmd,arg) -> EAX=result/-1
SYS_IOCTL           equ 119     ; ioctl(fd,req,arg) -> EAX=0/-1
SYS_MMAP            equ 120     ; mmap(addr,len,prot) -> EAX=addr/-1
SYS_MUNMAP          equ 121     ; munmap(addr,len) -> EAX=0/-1
SYS_MPROTECT        equ 122     ; mprotect(addr,len,prot) -> EAX=0/-1
SYS_SELECT          equ 123     ; select(nfds,rfds,wfds,efds,tv) -> EAX=count
SYS_CLOCK_GETTIME   equ 124     ; clock_gettime(clk,timespec*) -> EAX=0/-1
SYS_NANOSLEEP       equ 125     ; nanosleep(rqtp,rmtp) -> EAX=0/-1
SYS_GETTIMEOFDAY    equ 126     ; gettimeofday(timeval*,tz*) -> EAX=0
SYS_GETUID          equ 127     ; -> EAX=uid
SYS_SETUID          equ 128     ; setuid(uid) -> EAX=0/-1
SYS_GETGID          equ 129     ; -> EAX=gid
SYS_SETGID          equ 130     ; setgid(gid) -> EAX=0/-1
SYS_GETEUID         equ 131     ; -> EAX=euid
SYS_GETEGID         equ 132     ; -> EAX=egid
SYS_ACCESS          equ 133     ; access(path,mode) -> EAX=0/-1
SYS_PIPE2           equ 134     ; pipe2(pipefd[2],flags) -> EAX=0/-1
SYS_SURFACE_CREATE  equ 135     ; Create surface: EBX=w ECX=h EDX=x ESI=y -> EAX=id/-1
SYS_SURFACE_COMMIT  equ 136     ; Commit dirty rect: EBX=id ECX=dx EDX=dy ESI=dw EDI=dh
SYS_SURFACE_DESTROY equ 137     ; Destroy surface: EBX=id -> EAX=0/-1
SYS_SURFACE_MOVE    equ 138     ; Move surface: EBX=id ECX=x EDX=y -> EAX=0/-1
SYS_SURFACE_RESIZE  equ 139     ; Resize surface: EBX=id ECX=w EDX=h -> EAX=0/-1
SYS_ALARM           equ 140     ; alarm(seconds; 0=cancel) -> EAX=prev_secs
SYS_GETXATTR        equ 141     ; getxattr(file,key,val,max) -> EAX=len/-1
SYS_SETXATTR        equ 142     ; setxattr(file,key,val) -> EAX=0/-1

; ---------------------------------------------------------------------
; v11.0 user-space signal delivery (143-144)
; ---------------------------------------------------------------------
SYS_SIGACTION       equ 143     ; sigaction(signum,handler,old) -> EAX=0/-1
SYS_SIGRETURN       equ 144     ; sigreturn() — return from a signal handler

; ---------------------------------------------------------------------
; v12.0 POSIX compliance (145-181)
; ---------------------------------------------------------------------
SYS_FSTAT           equ 145     ; fstat(fd,stat_buf) -> EAX=0/-1
SYS_FTRUNCATE       equ 146     ; ftruncate(fd,size) -> EAX=0/-1
SYS_FCHMOD          equ 147     ; fchmod(fd,mode) -> EAX=0/-1
SYS_FCHOWN          equ 148     ; fchown(fd,uid,gid) -> EAX=0/-1
SYS_FSYNC           equ 149     ; fsync(fd) -> EAX=0/-1
SYS_LINK            equ 150     ; link(old,new) -> EAX=0/-1
SYS_ISATTY          equ 151     ; isatty(fd) -> EAX=1/0
SYS_SETSID          equ 152     ; setsid() -> EAX=sid/-1
SYS_GETSID          equ 153     ; getsid(pid) -> EAX=sid/-1
SYS_WAIT            equ 154     ; wait(status*) -> EAX=pid/-1
SYS_PAUSE           equ 155     ; pause() -> EAX=-1
SYS_UMASK           equ 156     ; umask(mask) -> EAX=old_mask
SYS_SIGPENDING      equ 157     ; sigpending(set*) -> EAX=0
SYS_SIGSUSPEND      equ 158     ; sigsuspend(mask*) -> EAX=-1
SYS_SETITIMER       equ 159     ; setitimer(which,new*,old*) -> EAX=0/-1
SYS_GETITIMER       equ 160     ; getitimer(which,cur*) -> EAX=0/-1
SYS_SETENV          equ 161     ; setenv(name,val,over) -> EAX=0/-1
SYS_UNSETENV        equ 162     ; unsetenv(name) -> EAX=0
SYS_UNAME           equ 163     ; uname(utsname*) -> EAX=0/-1
SYS_UTIME           equ 164     ; utime(path,utimbuf*) -> EAX=0/-1
SYS_SYSCONF         equ 165     ; sysconf(name) -> EAX=value/-1
SYS_SETEUID         equ 166     ; seteuid(euid) -> EAX=0/-1
SYS_SETEGID         equ 167     ; setegid(egid) -> EAX=0/-1
SYS_SETREUID        equ 168     ; setreuid(ruid,euid) -> EAX=0/-1
SYS_SETREGID        equ 169     ; setregid(rgid,egid) -> EAX=0/-1
SYS_SENDTO          equ 170     ; sendto(fd,buf,len,fl,addr) -> EAX=bytes/-1
SYS_RECVFROM        equ 171     ; recvfrom(fd,buf,len,fl,from) -> EAX=bytes/-1
SYS_SETSOCKOPT      equ 172     ; setsockopt(fd,lvl,opt,val,len) -> EAX=0/-1
SYS_GETSOCKOPT      equ 173     ; getsockopt(fd,lvl,opt,val*,len*) -> EAX=0/-1
SYS_GETSOCKNAME     equ 174     ; getsockname(fd,addr,len*) -> EAX=0/-1
SYS_GETPEERNAME     equ 175     ; getpeername(fd,addr,len*) -> EAX=0/-1
SYS_SHUTDOWN        equ 176     ; shutdown(fd,how) -> EAX=0/-1
SYS_TCGETATTR       equ 177     ; tcgetattr(fd,termios*) -> EAX=0/-1
SYS_TCSETATTR       equ 178     ; tcsetattr(fd,action,termios*) -> EAX=0/-1
SYS_TCDRAIN         equ 179     ; tcdrain(fd) -> EAX=0/-1
SYS_TCFLUSH         equ 180     ; tcflush(fd,queue) -> EAX=0/-1
; SYS_GETERRNO — retrieve per-task errno
SYS_GETERRNO        equ 181     ; Get errno: -> EAX=errno
SYS_EXECVE          equ 182     ; execve(path, argv, envp) -> no return / -1
SYS_TCSETPGRP       equ 183     ; Set terminal foreground pgid: EBX=pgid -> 0/-1
SYS_TCGETPGRP       equ 184     ; Get terminal foreground pgid: -> EAX=pgid
SYS_MMAP_FILE       equ 185     ; Map a file: EBX=path ECX=len EDX=prot ESI=off -> addr/-1

; M5: threads (EXEC.md section 6). A task is a thread; SYS_CLONE makes a second
; one in the calling process and SYS_THREAD_EXIT ends it without ending the
; process.
SYS_CLONE           equ 204     ; clone(entry,stack,flags) -> EAX=tid in the caller, 0 in the thread
SYS_THREAD_EXIT     equ 205     ; thread_exit(status) -> does not return

; Signal trampoline — read-only page mapped at top of demand zone
SIGRETURN_TRAMPOLINE_VADDR equ 0x1FFFF000   ; Last page of demand zone (128–512MB)

; errno constants (POSIX E-values, Linux/ia32 numbering so programs can compare
; against the real values). Recorded per task via errno_set() and read back with
; SYS_GETERRNO.
;
; NOTE: storage is per-TCB, so it only covers code running as a scheduler task
; (background jobs). A foreground program entered via cmd_exec_program has no
; TCB yet, so its errno reads back as 0 until the Phase 2 process model gives
; every user program a real task. Do not export a global errno as a shortcut:
; background tasks would race on it.
EPERM               equ 1       ; Operation not permitted
ENOENT              equ 2       ; No such file or directory
ESRCH               equ 3       ; No such process
EINTR               equ 4       ; Interrupted system call
EIO                 equ 5       ; I/O error
ENXIO               equ 6       ; No such device or address
ENOEXEC             equ 8       ; Exec format error
EBADF               equ 9       ; Bad file descriptor
ECHILD              equ 10      ; No child processes
EAGAIN              equ 11      ; Try again / would block
EWOULDBLOCK         equ EAGAIN  ; POSIX alias for EAGAIN
ENOMEM              equ 12      ; Out of memory
EACCES              equ 13      ; Permission denied
EFAULT              equ 14      ; Bad address
EBUSY               equ 16      ; Device or resource busy
EEXIST              equ 17      ; File exists
EXDEV               equ 18      ; Cross-device link
ENODEV              equ 19      ; No such device
ENOTDIR             equ 20      ; Not a directory
EISDIR              equ 21      ; Is a directory
EINVAL              equ 22      ; Invalid argument
ENFILE              equ 23      ; File table overflow
EMFILE              equ 24      ; Too many open files
ENOTTY              equ 25      ; Inappropriate ioctl for device
EFBIG               equ 27      ; File too large
ENOSPC              equ 28      ; No space left on device
ESPIPE              equ 29      ; Illegal seek
EROFS               equ 30      ; Read-only file system
EMLINK              equ 31      ; Too many links
EPIPE               equ 32      ; Broken pipe
ERANGE              equ 34      ; Numerical result out of range
ENAMETOOLONG        equ 36      ; File name too long
ENOSYS              equ 38      ; Function not implemented
ENOTEMPTY           equ 39      ; Directory not empty
ELOOP               equ 40      ; Too many levels of symbolic links

; File descriptor constants
FD_MAX              equ 8
FD_ENTRY_SIZE       equ 32
FD_FLAG_CLOSED      equ 0
FD_FLAG_READ        equ 1
FD_FLAG_WRITE       equ 2
; Set only by fd_write, when a write extends the file. fd_close persists the
; descriptor's size into the directory entry only for a handle that grew the
; file itself: a handle that never wrote through fd_write still holds the size
; it saw at open, and writing that back would undo whatever wrote the file in
; the meantime (SYS_FWRITE replaces the whole entry, for one). It used to write
; the stale number unconditionally, so a file written through stdio and then
; closed came back with the length it had when it was opened - zero.
FD_FLAG_DIRTY       equ 0x80000000

; A task's private fd page (4 KB) holds BOTH fd views:
;   offset 0    legacy HBFS fd_table  (FD_MAX * FD_ENTRY_SIZE = 256 bytes)
;   offset 256  VFS virtual-fd table  (VFS_MAX_FDS * VFD_SIZE = 2048 bytes)
; Both are copied in/out of the live globals on every context switch, so one
; task closing a descriptor cannot affect another task's view of it.
FD_PAGE_VFD_OFS     equ (FD_MAX * FD_ENTRY_SIZE)
FD_PAGE_VFD_BYTES   equ 2048

; ELF constants (development images only - docs/spec/EXEC.md section 1)
ELF_MAGIC           equ 0x464C457F
ELF_PT_LOAD         equ 1
ELF_EHDR_SIZE       equ 52
ELF_PHDR_SIZE       equ 32

; HBX image constants - the native format, docs/spec/EXEC.md section 2.
; The header is fixed-size and the section table follows it; image bytes begin
; at header_size and every RVA is measured from the start of those bytes.
HBX_MAGIC           equ 0x5842564D      ; 'MVBX'
HBX_VERSION         equ 1
HBX_HDR_SIZE        equ 96              ; fixed header, section table follows
HBX_SECTION_SIZE    equ 20              ; name[8], rva, size, characteristics
HBX_MAX_SECTIONS    equ 64

HBX_FLAG_EXEC       equ 0x01
HBX_FLAG_DLL        equ 0x02
HBX_FLAG_DRIVER     equ 0x04
HBX_FLAG_32ONLY     equ 0x08
HBX_FLAG_64BIT      equ 0x10            ; refused: this system is 32-bit

HBX_SCN_READ        equ 0x01
HBX_SCN_WRITE       equ 0x02
HBX_SCN_EXEC        equ 0x04
HBX_SCN_DISCARD     equ 0x08
HBX_SCN_SHARED      equ 0x10

HBX_OFF_MAGIC       equ 0
HBX_OFF_VERSION     equ 4
HBX_OFF_HDRSIZE     equ 8
HBX_OFF_FLAGS       equ 12
HBX_OFF_ENTRY       equ 16              ; u64, RVA of the entry point
HBX_OFF_IMAGE_BASE  equ 24              ; u64, preferred load address
HBX_OFF_IMAGE_SIZE  equ 32              ; u64, including the zero-filled tail
HBX_OFF_SECTIONS    equ 40
HBX_OFF_IMPORTS     equ 44
HBX_OFF_EXPORTS     equ 48
HBX_OFF_IMPORT_RVA  equ 52
HBX_OFF_EXPORT_RVA  equ 56
HBX_OFF_TLS         equ 60
HBX_OFF_RELOC       equ 64
HBX_OFF_RESOURCE    equ 68
HBX_OFF_CHECKSUM    equ 72              ; u64, CRC-32C over the file
HBX_OFF_SUBSYSTEM   equ 80
HBX_OFF_STACK_RES   equ 84
HBX_OFF_STACK_COM   equ 88
HBX_OFF_HEAP_RES    equ 92

HBX_SCN_OFF_RVA     equ 8
HBX_SCN_OFF_SIZE    equ 12
HBX_SCN_OFF_CHARS   equ 16

HBX_SCN_NAME_LEN    equ 8

; Image status codes - docs/spec/ABI.md section 5, the same numbers a parity
; target's loader returns, so a caller's existing tests keep their meaning.
MV_BAD_IMAGE           equ 0xC000007B
MV_DLL_NOT_FOUND       equ 0xC0000135
MV_ENTRYPOINT_NOT_FOUND equ 0xC0000139

; Environment
ENV_MAX             equ 32
ENV_ENTRY_SIZE      equ 128

; dmesg ring buffer
DMESG_ENTRIES       equ 64
DMESG_LINE_SIZE     equ 128
DMSG_TOTAL_SIZE     equ (DMESG_ENTRIES * DMESG_LINE_SIZE)

; Ctrl+C / Ctrl+Z / Tab
CTRL_C_CODE         equ 3
CTRL_Z_CODE         equ 0x1A
TAB_KEY             equ 0x09

; Ring 3 selectors
USER_CS             equ 0x1B    ; 0x18 | RPL 3
USER_DS             equ 0x23    ; 0x20 | RPL 3
TSS_SEL             equ 0x28

; Flat 32-bit ABI: DS/ES/FS/GS must be valid both in ring 0 and ring 3.
; On a real CPU IRET to ring 3 clears selectors that still reference DPL0.
; Using the flat DPL3 descriptor is safe in ring 0: page permissions use CPL.
; Normalize on every interrupt entry too, because user code may load null
; data selectors or set DF. Preserve the original interrupt frame and GPRs.
%macro FLAT_DATA_SEGS 0
        push eax
        mov ax, USER_DS
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        pop eax
        cld
%endmacro

; APs boot with a private three-entry GDT and a kernel-only GS base.
; Interrupts on those CPUs must not load the BSP's ring-3 selector (0x23):
; that selector is outside the AP GDT, raising #GP during interrupt entry.
; A ring-3 task cannot load the DPL0 flat data selector, so DS=0x10 is
; sufficient to distinguish an already-normalized kernel context here.
%macro IRQ_FLAT_DATA_SEGS 0
        push eax
        mov ax, ds
        cmp ax, 0x10
        je %%kernel_context
        mov ax, USER_DS
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
%%kernel_context:
        pop eax
        cld
%endmacro

; Program exit trampoline
PROGRAM_EXIT_ADDR   equ PROGRAM_BASE + PROGRAM_MAX_SIZE - 16

;=======================================================================
; KERNEL ENTRY POINT
;=======================================================================
kernel_entry:
%ifdef ATV1_HANDOFF_PROBE
        %include "Experiment/AppleTV1/boot/handoff/kernel_guard.inc"
%endif
        ; Set up 32-bit segments and stack
        mov ax, 0x10            ; Flat data selector
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        mov esp, KERNEL_STACK

        ; Initialize BSS (zero out kernel data)
        mov edi, bss_start
        mov ecx, (bss_end - bss_start)
        shr ecx, 2             ; Dword count
        xor eax, eax
        rep stosd

        ; Initialize x87 FPU: clear CR0.EM (emulation), set CR0.MP (coprocessor
        ; present).  Without this, any user program that executes a float
        ; instruction will raise a #NM (Device Not Available) fault.
        mov eax, cr0
        and eax, ~(1 << 2)     ; Clear EM bit (bit 2)
        or  eax,  (1 << 1)     ; Set  MP bit (bit 1)
        mov cr0, eax
        fninit                  ; Initialize FPU to known state

        ; Ask the processor what it can do, then let it keep XMM state for
        ; tasks where it can. The scheduler reads these flags on every switch,
        ; so they must be settled before the first task is created.
        call cpu_detect
        call cpu_enable_sse

        ; Initialize current directory to root
        mov dword [current_dir_lba], HBFS_ROOT_DIR_START
        mov dword [current_dir_sects], HBFS_ROOT_DIR_SECTS
        mov byte [current_dir_name], '/'
        mov byte [current_dir_name + 1], 0

        ; Ratel init system — initialize hardware & kernel subsystems
        call vga_init
        LOGBOOT LOG_INFO, log_core
        call idt_init

        ; The drivers this image carries, registered through a module header
        ; before anything binds: the table has to exist before the manager can
        ; walk it.
        mov eax, drv_builtin_module
        call driver_module_register

        ; The bootstrap processor's own block, before anything reads [gs:...].
        xor eax, eax
        call cpu_local_init
        ; The interrupt an application processor is woken with.
        call smp_install_ipi

        ; Phase one: the hardware the architecture guarantees - the interrupt
        ; controller, the clock, the keyboard controller, serial. It runs before
        ; the frame allocator exists, because everything after it reports
        ; through the serial port it brings up.
        mov eax, 99
        call driver_init_phase
        LOGBOOT LOG_INFO, log_core_devices
        mov byte [bootlog_serial_min], LOG_INFO   ; from here, say it as it happens

        ; Capture the header at entry to the allocator and immediately after.
        cmp dword [BOOTINFO_LIVE], 1
        jne .dx_pmm
        mov eax, [BOOTINFO_ARC_BASE]
        mov eax, [eax]
        mov [live_dx_before], eax
.dx_pmm:
        call pmm_init
        cmp dword [BOOTINFO_LIVE], 1
        jne .dx_pmm_done
        mov eax, [BOOTINFO_ARC_BASE]
        mov eax, [eax]
        mov [live_dx_after], eax
.dx_pmm_done:
        call fi_init
        call kmem_init
        LOGBOOT LOG_INFO, log_pmm
        LOGBOOT LOG_INFO, log_kmem

        ; The first thing said on COM1 is what the machine is, and whether it
        ; is allowed to run this kernel at all. Both belong here: serial is up,
        ; and nothing that saves task state (tss_init onward) has run yet, so a
        ; part below the Pentium 4 floor stops before it can corrupt anything.
        call cpu_require_pentium4
        call cpu_report_boot

        ; Live optical boot: the loader left a flag and the addresses of the
        ; RAM root volume and the file archive at the fixed boot-info block.
        ; Copy them before anything allocates, and say so on COM1.
        cmp dword [BOOTINFO_LIVE], 1
        jne .not_live_boot
        mov dword [live_mode], 1
        mov eax, [BOOTINFO_ARC_BASE]
        mov [live_arc_base], eax
        mov eax, [BOOTINFO_ARC_SIZE]
        mov [live_arc_size], eax
        mov eax, [BOOTINFO_ROOT_BASE]
        mov [live_root_base], eax
        mov eax, [BOOTINFO_ROOT_SECS]
        mov [live_root_sects], eax
        mov eax, [BOOTINFO_KERNEL_SIZE]
        mov [live_kernel_size], eax
        movzx eax, byte [BOOTINFO_BOOTMODE]
        mov [live_boot_mode], eax
        mov esi, msg_live_boot
        call serial_print
.not_live_boot:

        LOGBOOT LOG_INFO, log_cpu
        call tss_init
        call sched_init
        LOGBOOT LOG_INFO, log_sched
        call ipc_init
        call paging_init
        call vm_init
        call rng_init
        LOGBOOT LOG_INFO, log_vm

        ; The bus has to be enumerated before the second phase can know what is
        ; plugged in, and paging has to be up before a memory window can be
        ; mapped for a driver that binds a card.
        call pci_init
        LOGBOOT LOG_INFO, log_pci

        ; Phase two: what had to wait for the bus - the disk first, then the
        ; network, sound, video, and the modern storage paths.
        mov eax, 999
        call driver_init_phase
        LOGBOOT LOG_INFO, log_devices
        call gdbstub_init

        ; Drain any stale bytes from the 8042 output buffer so that
        ; enabling interrupts does not deliver a spurious keyboard event.
        ; A machine without an i8042 may return FFh forever. Bound the
        ; drain even for a stuck controller: boot must not spin indefinitely.
        mov ecx, 256
.drain_8042:
        in al, 0x64
        cmp al, 0xFF
        je .drain_done
        test al, 1              ; Output buffer full?
        jz .drain_done
        in al, 0x60             ; Read and discard
        loop .drain_8042
.drain_done:

        ; Enable interrupts
        sti

        ; Print system info
        call print_sysinfo

        ; Initialize filesystem (and the block cache in front of it)
        call blk_cache_init
        call pc_init
        ; A live boot has no disk to inventory: the RAM root is formatted and
        ; populated here, and hbfs_init below mounts it through the RAM backend.
        cmp dword [live_mode], 0
        je .not_live_fs
        call live_boot_init
        jnc .live_root_ok
        ; Never expose an installer or shell backed by an incomplete root.
        mov esi, msg_live_fail
        call vga_print
        mov esi, msg_live_stop
        call vga_print
        mov esi, msg_live_stop
        call serial_print
        cli
.live_root_halt:
        hlt
        jmp .live_root_halt
.live_root_ok:
        LOGBOOT LOG_INFO, log_live
        jmp .fs_ready
.not_live_fs:
        ; What is on the disk, before the filesystem is asked: the partition
        ; table is the authority on which volume the superblock should be in.
        call vol_probe
        LOGBOOT LOG_INFO, log_volumes
.fs_ready:
        call hbfs_init
        LOGBOOT LOG_INFO, log_fs
        call vfs_init
        LOGBOOT LOG_INFO, log_vfs
        call share_init

        ; The interrupt controller is chosen last, once every subsystem that
        ; allocates memory has been initialised: programming the APIC allocates
        ; a page table for its MMIO window, and doing that earlier left the
        ; page allocator's bookkeeping in a state the high-memory tests trip
        ; over.
        call acpi_init
        call apic_init
        LOGBOOT LOG_INFO, log_apic

        ; Take ACPI over and arm the power button, now that there is an
        ; interrupt controller to deliver the SCI through. A machine with no
        ; SCI reports so and carries on: the button is a convenience.
        call acpi_install_sci
        LOGBOOT LOG_INFO, log_acpi

        ; The lock gate is exercised before anything depends on it: a
        ; deadlock found at boot names its two locks, one found in the field
        ; names nothing.
        call lock_selftest
        LOGBOOT LOG_INFO, log_locks

        ; The allocator promises that every entry point preserves every
        ; register but the result, and callers hold addresses in those
        ; registers. Checked at boot because a violation faults somewhere else
        ; later, with nothing pointing back at the allocator.
        call pmm_selftest
        LOGBOOT LOG_INFO, log_pmmtest

        ; The per-task image has to carry x87 and SSE state, not just claim to:
        ; this saves two distinct states, disturbs the live registers and
        ; requires each back exactly. Skipped on a CPU with no FXSR.
        call fpu_selftest_boot
        LOGBOOT LOG_INFO, log_fputest

        ; The volume cipher, against the FIPS-197 vector and its own inverse. A
        ; wrong S-box or a tweak that does not advance still "encrypts", so the
        ; known answer is what says the cipher is AES and not something else.
        call aes_selftest
        LOGBOOT LOG_INFO, log_aestest

        ; The compression codec, round-tripped over a corpus that includes data
        ; it must refuse. An encoder and decoder written together agree with
        ; each other even when both are wrong, so the cases are chosen to fail
        ; differently: repeats must shrink, noise must not, and a match at
        ; exactly the maximum distance must still be found.
        call lz_selftest

        ; The display engine, proved on a scratch page in every pixel format it
        ; claims. The adapter's mode is not touched: a format that packs wrongly
        ; would otherwise only be found by someone choosing that mode.
        call gfx_selftest

        ; The font: every code point the tree's own text uses has a glyph. A
        ; missing one draws '?' and the bytes on the wire still look right, so
        ; nothing else in the suite can see it.
        call font_selftest

        ; The password function, against a tag the reference implementation
        ; produced. A KDF that is self-consistent and wrong would otherwise be
        ; discovered by a user whose password no longer works.
        call argon2_selftest

        ; Bring the C-built module up once. A module that is linked in and
        ; refuses the host table can only get worse, so the refusal is
        ; reported here; a successful load is silent and `cmod` proves it.
        call cmod_boot

        ; The deferred-work queue, before anything queues to it. A queue that
        ; silently drops work is worse than no queue, so it is proved at boot.
        call dpc_init
        call dpc_selftest
        test eax, eax
        jnz .dpc_ready
        mov esi, msg_dpc_failed
        call serial_print
.dpc_ready:

        ; The object manager's namespace exists before the first task does,
        ; because a task's process object is named inside it. A boot that
        ; cannot build the skeleton is a boot with nothing to name.
        call obj_init
        test eax, eax
        jnz .obj_ready
        mov esi, msg_obj_init_failed
        call serial_print
.obj_ready:

        ; M4: the machine hive is read before anything reads a setting from it,
        ; session 0 exists before anything logs on, and the service manager
        ; starts the boot and system services before the shell is a prompt.
        call sett_boot_load
        ; Fold the persisted RNG seed in (and store a fresh one) before any
        ; service or listener can draw on the generator.
        call rng_load_seed
        ; The machine's SSH host identity: load the persisted Ed25519 seed or
        ; generate and persist one, before any listener could sign with it.
        call ssh_hostkey_ensure
        ; The SSH authorized keys, from the same hive: empty until the console
        ; provisions one with `ssh key add`, so logins are default-deny.
        call ssh_authkeys_load
        ; The interfaces this machine serves, and their bindings under
        ; \RpcControl. Registered after the Sett is loaded, because a binding
        ; is a Sett value and has to be written into the machine hive.
        call rpc_init
        ; The inbound rules, out of the same hive: the firewall is on before
        ; the share server can be reached, not after the first packet.
        call fw_init
        call sess_boot
        LOGBOOT LOG_INFO, log_sessions
        call svc_boot
        LOGBOOT LOG_INFO, log_services
        call taskq_boot

        ; Enter the command shell
        jmp shell_main

;-----------------------------------------------------------------------
; boot_splash - Animated boot splash with ASCII art
;-----------------------------------------------------------------------

; Subsystem includes – each file corresponds to a logical kernel module.
; The build still produces one flat binary; this split is for readability.
;-----------------------------------------------------------------------
%include "kernel/cpu.inc"
%include "kernel/sched.inc"
%include "kernel/vga.inc"
%include "kernel/pic.inc"
%include "kernel/idt.inc"
%include "kernel/pit.inc"
%include "kernel/pmm.inc"
%include "kernel/object.inc"
%include "kernel/dpc.inc"
%include "kernel/faultinject.inc"
%include "kernel/kmem.inc"
%include "kernel/ata.inc"
%include "kernel/blkcache.inc"
%include "kernel/pagecache.inc"
%include "kernel/aes.inc"
%include "kernel/lz.inc"
%include "kernel/argon2.inc"
%include "kernel/hbfs.inc"
%include "kernel/snapshot.inc"
%include "kernel/keystore.inc"
%include "kernel/crypt.inc"
%include "kernel/volume.inc"
%include "kernel/quota.inc"
%include "kernel/acl.inc"
%include "kernel/repair.inc"
%include "kernel/vfs.inc"
%include "kernel/stream.inc"
%include "kernel/comp.inc"
%include "kernel/filesearch.inc"
%include "kernel/isr.inc"
%include "kernel/recovery.inc"
%include "kernel/ipc.inc"
%include "kernel/net.inc"
%include "kernel/paging.inc"
%include "kernel/acpi.inc"
%include "kernel/apic.inc"
%include "kernel/cpu_local.inc"
%include "kernel/smp.inc"
%include "kernel/smp_work.inc"
%include "kernel/lock.inc"
%include "kernel/bootlog.inc"
%include "kernel/vm.inc"
%include "kernel/mouse.inc"
%include "kernel/sb16.inc"
%include "kernel/gfx.inc"
%include "kernel/vbe.inc"
%include "kernel/pci.inc"
%include "kernel/driver.inc"
%include "kernel/driver_table.inc"
%include "kernel/ac97.inc"
%include "kernel/atadma.inc"
%include "kernel/ahci.inc"
%include "kernel/e1000.inc"
%include "kernel/virtio.inc"
%include "kernel/usb.inc"
%include "kernel/gdbstub.inc"
%include "kernel/shell.inc"
%include "kernel/util.inc"
%include "kernel/utf8.inc"
%include "kernel/hbx.inc"
%include "kernel/lib.inc"
%include "kernel/ehci.inc"
%include "kernel/live.inc"
%include "kernel/install.inc"
%include "kernel/tls.inc"
%include "kernel/pe.inc"
%include "kernel/sett.inc"
%include "kernel/settx.inc"
%include "kernel/rng.inc"
%include "kernel/sshhost.inc"
%include "kernel/service.inc"
%include "kernel/session.inc"
%include "kernel/tasks.inc"
%include "kernel/syscall.inc"
%include "kernel/cmdtable.inc"
%include "kernel/cmod.inc"
%include "kernel/cmodcheck.inc"
%include "kernel/rpc.inc"
%include "kernel/firewall.inc"
%include "kernel/remote.inc"
%include "kernel/share.inc"
%include "kernel/sshd.inc"
%ifdef ATV1_CONTROLLED_INIT
%include "Experiment/AppleTV1/boot/controlled/init.inc"
%include "Experiment/AppleTV1/boot/controlled/ir.inc"
%include "Experiment/AppleTV1/boot/controlled/uhci.inc"
%endif
%include "kernel/data.inc"
