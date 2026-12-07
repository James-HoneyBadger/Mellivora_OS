<p align="center"><img src="hb-classic-banner.svg" alt="Mellivora OS — A bare-metal hobby operating system; Honey Badger Universe LLC" width="960"></p>

# Mellivora/OS

*Honey Badger Universe LLC*

![Release](https://img.shields.io/github/v/release/James-HoneyBadger/Mellivora_OS?display_name=tag) ![License](https://img.shields.io/github/license/James-HoneyBadger/Mellivora_OS) ![Platform](https://img.shields.io/badge/platform-x86%20%7C%20QEMU-blue) ![Language](https://img.shields.io/badge/language-NASM%20%2B%20C-informational)

**A bare-metal 32-bit x86 operating system built from NASM assembly and freestanding C.**

Mellivora OS is a from-scratch hobby OS targeting BIOS-compatible x86 hardware, with qualification primarily under QEMU. It includes a custom HBFS v3/v4 filesystem with permissions and xattr, ring 3 user-mode execution, a DOS-inspired interactive shell with POSIX features, 210 syscalls, priority-based preemptive scheduling with per-task fd isolation, POSIX signals with a W^X trampoline, a VFS abstraction layer, AHCI SATA and Intel e1000 NIC drivers, a GDB remote stub,
compositor surface IPC, an in-OS Tiny C Compiler, a package manager, hundreds of userland programs, and bundled NASM, C, Perl, and BASIC samples.

> **Current focus:** reliability, installation, desktop usability and maintainability. See the [consolidation and polish plan](docs/POLISH_PLAN.md) for the next engineering gates.

> New to the project? Start with the [Installation Guide](docs/INSTALL.md), then try the [Tutorial](docs/TUTORIAL.md) or browse the [Technical Reference](docs/TECHNICAL_REFERENCE.md).

## 🦡 At a Glance

- **Boot path:** BIOS 3-stage boot into 32-bit protected mode
- **Userland:** shell built-ins, hundreds of assembly and C programs, and bundled NASM, C, Perl, and BASIC samples
- **Core pieces:** HBFS v4 filesystem (checksummed, journalled) + VFS layer, ELF32 loader, buddy PMM allocator, serial/VGA/ATA drivers
- **Developer-ready:** API docs, programming guide, regression tests, release packaging, and `hbpkg` package manager

---

## ✨ Features

### Kernel & Architecture

- **32-bit protected mode** with ring 0 / ring 3 separation and per-process page directories; threads share their process address space, while `fork` uses copy-on-write
- **Ring 0 / Ring 3** privilege separation — programs run in user mode
- **A C library** — `c/rt/` is a real one: string and memory families, `qsort` (stable merge), `bsearch`, `strtol`/`strtoul`, streams (`fopen`/`fread`/`fwrite`/`fgets`/`fseek`/`getline`/`perror`), a formatter with precision and flags, `getopt`, `atexit`; ten standard headers in `c/include/`
- **ELF32 programs, built and run** — `ELF_PROGS` in the Makefile links the same
  sources and the same runtime as a flat program but leaves the image as an
  ELF32 executable; the loader copies each `PT_LOAD` segment to its own address
  and starts at `e_entry`, so the image carries its own entry point and `.bss`.
  `elfinfo`, `elfcat` and `elfwc` ship that way. The container is ELF32; the ABI
  underneath is Mellivora's own, which `docs/POSIX.md` states plainly
- **Interfaces over the Warren** — `mv/iface.h`: objects are vtables whose first three slots are QueryInterface/AddRef/Release, resolved by name (`mv_iface_get("sett")`), so a program calls interfaces instead of syscall numbers; the chronicle and the Sett are the first two objects
- **Chronicle and the Sett are programmable** — `SYS_LOG_WRITE` writes into the same ring the drivers write to (`chronicle` shows both), `SYS_SETT` reads and writes a persisted string setting by path
- **A POSIX C surface** — `c/include/` carries `unistd.h`, `fcntl.h`, `sys/stat.h`, `sys/wait.h`, `signal.h`, `errno.h`, `ctype.h`, `locale.h` and `limits.h`, each a thin shim over a syscall the kernel already had; `docs/POSIX.md` states what conforms, what does not and why (no conformance suite has been run)
- **Unicode text** — UTF-8 decoded at the console and the desktop, mapped to the glyph the CP437 font has (Latin-1, Greek, box drawing, arrows); UTF-16 conversion at the C runtime boundary
- **210 syscalls** via `INT 0x80` — v10 adds dup/pipe2/mmap/mprotect/clock_gettime/surfaces; v11 adds sigaction/sigreturn/alarm/xattr; v12.0 adds full POSIX session/uid/signal/timer/termios set; v12.1 adds per-task errno (`SYS_GETERRNO`); v14 adds `SYS_EXECVE` and terminal job control (`SYS_TCSETPGRP`/`SYS_TCGETPGRP`); M5 adds threads (`SYS_CLONE`/`SYS_THREAD_EXIT`, then detach, priority and cancel)
- **Virtual filesystem (VFS)** — unified open/read/write/stat/readdir front-end; backends: HBFS (`/`), procfs (`/proc`), devfs (`/dev`), tmpfs (`/tmp`)
- **Priority-based preemptive scheduler** — 4 priority levels (HIGH/NORMAL/LOW/IDLE), 128 concurrent ring-3 tasks; blocking `waitpid`
- **Per-task fd isolation** (v12.1) — each task has a private 4 KB fd table page; no cross-task aliasing
- **POSIX-style signals** — SIGINT, SIGKILL, SIGTERM, SIGTSTP, SIGCONT, SIGUSR1/2, SIGALRM, SIGCHLD; W^X sigreturn trampoline at 0x1FFFF000
- **Per-task errno** (v12.1) — `TCB_ERRNO` in the TCB; read via `SYS_GETERRNO`
- **Process groups** — PGID and SID support for job control
- **Image loader** — HBX (`MVBX`) images with checksum, sections, base relocations, imports and per-module thread-local storage; shared libraries (a `dll` image is bound into a program's IAT at load and mapped per process); PE32 images (i386, no imports yet) with a refusal for every rule they break; flat binaries; ELF32 development images
- **Physical memory manager** with buddy allocator (order 0–11; malloc/free/realloc for user programs)
- **VBE/BGA graphics driver** — framebuffer modes with double buffering, and a display engine over them: 8/16/24/32 bpp pixel formats, a clip rectangle, colour-key blitting, per-channel gamma, a save-under software cursor and the vertical retrace, all proved at boot and by the `gfx` command (`GFX_SELFTEST_OK`)
- **Compositor surface IPC** — kernel-managed pixel buffers with z-order and dirty-rect compositing (SYS_SURFACE_CREATE/COMMIT/DESTROY/MOVE/RESIZE)
- **Three-stage BIOS boot**: MBR → Stage 2 (A20, memory map, protected mode) → Kernel

### Ratel Init System

- **Sequential hardware initialization** — VGA, PIC, IDT, PIT, keyboard, PMM, ATA, serial, TSS, scheduler, IPC, networking, e1000 NIC, paging, mouse, SB16, VBE, PCI, AC'97, ATA DMA, VirtIO, AHCI SATA, GDB stub
- **Filesystem mount** — HBFS detection and validation; a volume that fails the checks is refused and never reformatted (`format` creates one explicitly)
- **Shell handoff** — drops into HB Lair interactive prompt after init completes

### Chronicle (M4)

- **A structured event log** — every kernel log line is a record with a source,
  a severity, the processor and the tick; 256 are kept and the oldest overwrite
- **`chronicle [-s SOURCE] [-l E|W|I|D] [-n COUNT]`** — read it the way a log is
  read: one source, or a severity floor

### The Sett (M4)

- **One configuration tree** — `\Registry\Machine` and `\Registry\User\<name>`
  keys with `U32`, `STRING`, `BINARY` and `SECRET` values, reachable from the
  shell with `sett set/get/del/delkey/tree`
- **Transactions** — `sett begin` snapshots the tree, `sett abort` puts it back,
  `sett commit` writes once
- **A generation, a checksum and a rollback** — the image carries both, a torn
  write is refused by the load, every commit keeps the previous file in
  `/sett.bak`, and `sett rollback` reads it back
- **Change notification** — `sett watch PATH` / `sett events`, one bounded ring
  in commit order with consecutive duplicates coalesced
- **A descriptor per key** — `sett acl PATH [OWNER MODE]`
- **`SECRET` values** — the plaintext lives in the credential store, `sett get`
  refuses and audits the attempt
- **Hives, export and import** — `sett hive save|load`, `sett export|import`
- **The environment as a view** — `sett env import` seeds the tree from the
  shell's variables and `sett env apply` writes them back

### Services and sessions (M4)

- **The Watch** — service records in the Sett,
  `sc create/delete/start/stop/query/list/dep/failure/reset/timeout/attempts`,
  start types (`boot`, `system`, `auto`, `manual`, `disabled`), dependencies
  with cycle refusal at install, and recovery: three actions taken in order
  (`restart` after 1 s, 5 s, 30 s, `run:IMAGE`, `reboot`, `none`), a reset
  period, a start timeout, and `FAILED` with the attempt count when the streak
  is spent
- **Before logon** — boot and system services start at boot, and the boot log
  names each start; auto services start when somebody logs on
- **Accounts and logon** — `account add/del/list`, `logonui`, `logon`, `logoff`,
  `lock`, `unlock`, `switch`, `sessions`; the graphical logon screen can create
  an account with F2 and a confirmed password, then signs in using the same
  salted Argon2id credential store as the shell; both create paths enforce one
  name rule (letters, digits, dot, underscore or hyphen, and not only dots);
  profiles and per-user hives load at logon and save at logoff
- **Profiles** — `profile list`, `profile delete NAME`: the first logon makes
  `/Users/<name>` with `Documents`, `Desktop`, `Downloads` and
  `AppData\Local|Roaming`; a delete is refused while the account is logged on
  or while the shell is standing in the profile, renames it aside first, and
  then removes the tree and the hive file entry by entry, so a delete that
  cannot finish leaves no half-empty profile behind
- **Sessions are a boundary** — session 0 is services, a task carries the session
  it was launched in, and `\Sessions\<n>\` refuses another session without
  `SE_SESSION_CROSS`; two accounts hold sessions 1 and 2 at once
- **The task scheduler** — `tasks add NAME IMAGE boot|logon|every:SECONDS|daily:HH:MM [skip|run]`,
  `tasks list`, `tasks run`, `tasks del`; the last word is the missed-run policy,
  so a window that passed while the machine was off is skipped by default

### C runtime (M5)

- **Formatted output** — `printf`, `snprintf`, `vsnprintf`, `puts`, `putchar`
  from one formatter: `d i u x X s c p %%`, the `-` and `0` flags and a width,
  with C99 truncation and return value; a conversion the formatter does not
  know prints itself instead of misreading the argument
- **A heap** — `malloc`, `free`, `calloc`, `realloc` over `SYS_SBRK`: first fit,
  8-byte aligned payloads, freed blocks coalesced with both neighbours, and a
  `calloc` that refuses a product too large for a `u32`
- **A start-up** — `c/rt/start.c` calls `main` and hands its return value to
  `SYS_EXIT`, so a C program is one `main` and nothing else
- **Threads** — `mv_thread_create`, `mv_thread_join` and `mv_thread_exit` in
  `c/include/mv/thread.h` over `SYS_CLONE`: a second task in the calling process
  shares the heap, the descriptors and the pid and owns a stack, a kernel stack
  and thread-local blocks, so a thread is a function call and its return value
  is what the joiner collects
- **One runtime for both spaces** — `c/rt/string.c` is linked into the kernel
  module and into user programs; stdio, the heap, threads and the start-up reach
  the kernel through `int 0x80`, so they are user-only

### HB Lair Shell (v15.0)

- **136 built-in shell commands** with aliases: file management, text processing, system info, process control
- **Discoverable help** — `help` lists built-ins grouped by category, `help <command>` gives
  usage, `help -a` lists every name, and an unknown command suggests the nearest match
- **Tab completion**, **command history** (128 entries), **Ctrl+C** hard-abort with proper cleanup
- **Enhanced line editing** — Ctrl+A/E (home/end), Ctrl+U (kill line), Ctrl+W (delete word), Ctrl+L (clear+redraw)
- **Scrollback** — PgUp/PgDn at the prompt pages through the last 100 lines
- **Process management** — `ps`, `jobs`, `kill`, `bg`, `fg`, `nice` for task control
- **Pipes, redirection, and chaining** — `|`, `>`, `>>`, `<`, `&&`, and `||` for shell workflows
- **Alias system** — define custom command shortcuts
- **32 environment variables** with `$VAR` expansion and `$(cmd)` command substitution, `$((expr))` arithmetic expansion
- **Batch scripting** — execute `.bat` files with sequential command processing
- **`source` / `.`** — execute scripts in current shell context
- **PATH-based program search** — run programs from any directory
- **Full path support** — `cat /docs/readme`, `run /bin/hello`, `diff /docs/a /docs/b`
- **Multi-level subdirectories** — up to 16 levels deep with `cd`, `mkdir`, `pwd`

### HBFS Filesystem (v3)

- **Honey Badger File System v3** — custom filesystem with 4 KB blocks and write-ahead journal
- **455 nominal v3 entries** per directory, root or not (288-byte entries, 252-char max filename)
- **File types**: text, executable, directory, batch script
- **File permissions** — Unix-style 12-bit mode (`HBFS_DE_MODE`) with owner/group/other rwx; `SYS_ACCESS` enforces it via `hbfs_check_access` (`open` does not check yet)
- **Extended attributes** — per-file xattr block; `hbfs_xattr_get` / `hbfs_xattr_set` kernel API
- **Feature flags** — superblock `HBFS_SB_FEATURES`: journal, xattr, permissions
- **VFS integration** — accessed via the VFS layer; raw `fd_open` / `fd_read` / `fd_write` still available
- **File descriptors**: open/read/write/close/seek (8 legacy FDs; 64 VFS FDs)
- **Wildcards**: `*` and `?` pattern matching in `del` and `copy`
- **HBFS v4** — recognises the `HBF4` superblock and verifies the CRC-32C on the
  superblock, the bitmap and every directory run before trusting them. A volume
  that declares the journal feature is writable: every metadata run is restamped
  as it is written, including partial bitmap updates and new subdirectories.
  Without that feature it mounts read-only. Files stored as several runs
  (extents) read back correctly through `cat`, the descriptor layer and as
  programs. Build one with `python3 populate.py <image> programs --version 4`.

### Drivers

- **VGA** text mode (80×25, 16 colors)
- **PS/2 keyboard** with shift, ctrl, and special key support
- **PS/2 mouse** — 3-byte packet, IRQ12, cursor tracking
- **ATA PIO** disk with LBA48 addressing
- **ATA Bus Master DMA** — Intel PIIX3/4 IDE controller, PRD-based DMA reads
- **AHCI SATA** (v11) — polling-mode SATA driver; auto-detected via PCI; falls back to ATA PIO
- **PIT timer** at 100 Hz
- **PC speaker** for sound/music
- **Sound Blaster 16** ISA DMA PCM playback
- **AC'97 audio** — Intel ICH2/3/4 PCI DMA playback
- **Serial port** (COM1 at 115200 baud) for debug output and GDB remote stub
- **Intel e1000 NIC** (v11) — 82540EM, 16-entry TX ring / 32-entry RX ring; Ctrl+Alt+G for GDB breakpoint
- **RTC** real-time clock for date/time
- **PCI bus** — enumeration (buses 0–7), 64-entry device table
- **VirtIO** PCI legacy — virtio-blk (block) and virtio-net (network)
- **GDB remote stub** (v11) — RSP protocol over COM1; supports registers, memory, continue, step, breakpoints

### Programs

- **Games**: Snake, Tetris, Minesweeper, Galaga, Pac-Man, Game of Life, Maze, Kingdom, Outbreak, Neurovault, Blackjack, Rogue, Solitaire, Breakout, Raycaster, Robot Town, and more
- **HBU (Honey Badger Utilities)**: grep, sort, sed, awk, tr, wc, cut, head, tail, diff, find, uniq, rev, paste, xargs, tar, nm, and more
- **Tools**: Text editor, hex viewer, file pager (`more`/`pager`), CSV viewer, dual-pane file manager (burrow), `top` process monitor
- **Demos**: Mandelbrot/Julia renderers, plasma effect, VBE sprite blit, rotating cube, banner, colors, Doom fire effect
- **Languages**: TCC (Tiny C Compiler), BASIC interpreter (`basic` + `basicc` compiler), Brainfuck interpreter, Perl interpreter, Forth interpreter
- **Network tools**: ping, wget, nc, ftp, telnet, irc, gopher, dig, traceroute, whois, daytime
- **Daily-driver suite (new)**: `tutorial`, `pkginfo`, `meminfo`, `journal`, `bcal`, `theme`, `tag`, `histgrep`, `bnotify`, `mkprog`, `dnslook`, `play`, `nim`, `plasma`, `tldr`, `todo`, `pomodoro`, `morse`, `wiki`, `color`, `stopwatch`, `countdown`, `passgen`, `dice`, `coin`, `tip`, `roll`, `pick`, `reverse`, `upper`, `lower`, `countc`
- **API Libraries**: 18 reusable `.inc` libraries in `programs/lib/` (string, I/O, math, VGA, memory, data, net, GUI, VBE, font, audio, highscore, and more)
- **Samples**: 2 NASM programs + 19 C programs + 11 Perl scripts + 6 BASIC scripts + 8 batch scripts in `/samples`; see [the sample catalog](docs/SAMPLES.md)

### Burrows Desktop (3.0)

- **Windows 2000-class shell** — teal desktop, grey 3-D chrome, horizontal blue
  gradient title bars, a Start menu with **Programs**, **Documents** and
  **Settings** fly-outs plus **Run...**, **Help** and **Shut Down...**, and a
  notification tray with a 12-hour clock. The default theme is `Win2000`.
- **Window manager** — title-bar drag, all-edge and corner resize, double-click
  the title bar to maximize/restore, minimize/maximize/close buttons, and window
  stacking that puts windows above the desktop icons
- **Multi-app desktop** — any number of GUI applications run at once, each as its own
  scheduler task, without blocking the desktop
- **Per-window backing buffers** — every window draws into its own buffer in
  window-relative coordinates, so apps cannot paint over each other or the desktop
- **Focus-routed input** — keyboard events go only to the focused window's owner;
  title-bar, taskbar and start-menu clicks are handled by the window manager
- **Virtual workspaces** — four workspaces with a taskbar indicator (`Ctrl+Alt+1..4`)
- **Keyboard window management** — `Alt+Left`/`Alt+Right` tile, `Alt+Up` maximizes,
  `Alt+Down` restores, and `Alt+F4` closes the focused window
- **Notification centre** — `F3` shows a history of recent notifications; a 16 KB
  clipboard carries text and data between applications
- **Launcher and shortcuts** — `F1` launcher with search and Exit Desktop, `F2`
  terminal, `Alt+Tab` window cycling with a switcher overlay, `Ctrl+C` abort to desktop;
  desktop shortcuts work even with no window focused
- **Crash containment** — a user-mode fault kills only that application: the kernel
  reaps its windows, reports the fault as a desktop notification, and hands focus to the
  next window. The **Crash Resilience Demo** app (launcher → Crash Resilience Demo) shows
  it live, and `make check` asserts it
- **Persistent theme and wallpaper** — theme and wallpaper style are written to
  `burrows.cfg` and reloaded at boot; the wallpaper follows the theme instead of
  hard-coded colours, and Settings switches it between a gradient and a flat fill
- **Clean teardown** — `SYS_GUI/GUI_EXIT_DESKTOP` returns to the text shell and reclaims
  every task, so a GUI app can never outlive the desktop

---

## 🚀 Quick Start

### Prerequisites

```bash
# Debian/Ubuntu
sudo apt install nasm qemu-system-x86 make python3 clang lld

# Fedora
sudo dnf install nasm qemu-system-x86 make python3 clang lld

# Arch Linux
sudo pacman -S nasm qemu-full make python clang lld

# macOS
brew install nasm qemu make python3 llvm
```

A 32-bit-capable C compiler is required: the kernel carries a freestanding C
module and the C user programs are built by the host toolchain. Any of
`i686-elf-gcc`, `gcc -m32` (from `gcc-multilib`) or `clang --target=i386-elf`
works — `make check-toolchain` runs a probe and reports which one is used.

### Build & Run

```bash
git clone https://github.com/James-HoneyBadger/Mellivora_OS.git
cd Mellivora_OS
make full      # Build everything
make run       # Launch in QEMU
```

That's it. You'll see the HB Lair boot banner and a shell prompt:

```text
Lair:/>
```

Type `help` to see all available commands, or just start exploring:

```text
Lair:/> dir                    # List files and directories
Lair:/> cd games               # Enter the games directory
Lair:/> snake                  # Play Snake!
Lair:/> cd /                   # Back to root
Lair:/> cat /docs/readme       # Read documentation
Lair:/> tetris                 # Play Tetris (found via PATH)
Lair:/> tcc /samples/hello.c   # Compile and run a C program
Lair:/> perl /samples/hello.pl # Run a Perl script
```

---

## 📁 Directory Structure

### On-Disk (Virtual Drive)

```text
/
├── bin/          Generated utility programs (edit, grep, sort, tcc, wget, nc, ...)
├── games/         29 games (snake, tetris, galaga, pacman, rogue, robotown, ...)
├── Burrows/       Generated GUI applications (bedit, bforager, bterm, bsheet, ...)
├── samples/       46 source files (hello_burrows.asm, word_stats.c, prime_report.pl, temperature.bas, ...)
├── docs/           text files (readme.txt, license.txt, notes.txt, ...)
└── script.bat      Example batch script
```

Programs in `/bin` and `/games` are in the default PATH, so they run from any directory.

### Source Tree

```text
Mellivora_OS/
├── boot.asm               Stage 1 MBR boot sector (512 bytes, 16-bit)
├── stage2.asm              Stage 2 loader (A20, E820, protected mode)
├── kernel.asm              Kernel entry + 30 modular includes in `kernel/`
├── Makefile                Build system (make full / make run / make debug)
├── populate.py             HBFS image populator with subdirectory support
├── CHANGELOG.md            Version history (v1.0 → v15.1.1)
├── README.md               This file
├── programs/               User-space assembly programs
│   ├── syscalls.inc        Shared syscall constants and helpers
│   ├── lib/                Reusable API libraries (string, io, math, vga, mem, data)
│   ├── hello.asm           Hello World
│   ├── edit.asm            Full-screen text editor
│   ├── snake.asm           Snake game
│   ├── tetris.asm          Tetris with rotation, scoring, levels
│   ├── galaga.asm          Space shooter
│   ├── tcc.asm             Tiny C Compiler (subset)
│   ├── grep.asm            Pattern search
│   ├── sort.asm            Line sorting
│   └── ...                 (assembly and C user programs)
├── samples/                NASM, C, Perl, and BASIC source files
│   ├── hello.c, fib.c, primes.c, calc.c, matrix.c, hanoi.c
│   ├── bf.c, wumpus.c, boxes.c, stars.c, echo.c
│   ├── hello.pl, factorial.pl, fizzbuzz.pl, guess.pl, strings.pl, arrays.pl
│   ├── hello.bas, fib.bas, blackjack.bas, mandelbrot.bas, snake.bas
│   └── ...                 (46 samples total — 2 NASM + 19 C + 11 Perl + 6 BASIC + 8 batch)
├── tests/                  Regression test suite
│   ├── test_build.sh       Build-time checks
│   └── test_hbfs.py        HBFS filesystem integrity checks
└── docs/                   Documentation
    ├── API_REFERENCE.md     Library API reference
    ├── INSTALL.md           Build & installation guide
    ├── USER_GUIDE.md        Shell commands & usage manual
    ├── PROGRAMMING_GUIDE.md Writing programs for Mellivora
    ├── TECHNICAL_REFERENCE.md  OS internals & architecture
    └── TUTORIAL.md          Step-by-step beginner tutorial
```

---

## 📖 Documentation

| Document | Description |
| ---------- | ------------- |
| [Installation Guide](docs/INSTALL.md) | Prerequisites, building, QEMU, real hardware |
| [User Guide](docs/USER_GUIDE.md) | Complete shell command reference and usage |
| [Programming Guide](docs/PROGRAMMING_GUIDE.md) | Writing assembly programs with syscalls |
| [Technical Reference](docs/TECHNICAL_REFERENCE.md) | Architecture, memory map, HBFS, drivers (as built) |
| [Specifications](docs/spec/README.md) | The normative contract: ABI, objects, security, memory, storage, drivers, services, network, media, reliability, ecosystem |
| [Tutorial](docs/TUTORIAL.md) | Step-by-step beginner walkthrough |
| [API Reference](docs/API_REFERENCE.md) | Library functions and calling conventions |
| [Roadmap](docs/ROADMAP.md) | Phased plan to a general-purpose OS |
| [Address-space spec](docs/spec/VMM.md) | Isolation rules and `mmap` semantics |
| [Security model](docs/spec/SECURITY.md) | Threat model, capabilities, test obligations |
| [Sample Catalog](docs/SAMPLES.md) | Guided examples across NASM, C, Perl, and BASIC |
| [Changelog](CHANGELOG.md) | Version history and release notes |

---

## 🎮 Included Programs

### Games

| Program | Description |
| --------- | ------------- |
| `snake` | Classic snake — eat food, grow, avoid walls and tail |
| `tetris` | Tetris with 7 tetrominoes, rotation, scoring, levels |
| `mine` | Minesweeper with flag and reveal mechanics |
| `galaga` | Space shooter with enemy waves |
| `blackjack` | Blackjack (21) card game |
| `rogue` | ASCII dungeon crawler |
| `adventure` | Text adventure (interactive fiction) |
| `connect4` | Connect Four |
| `mastermind` | Mastermind code-breaking game |
| `hangman` | Hangman word game |
| `tictactoe` | Tic-tac-toe |
| `simon` | Simon says memory game |
| `guess` | Number guessing game with hints |
| `kingdom` | Medieval kingdom management simulation |
| `life` | Conway's Game of Life (78×23 grid) |
| `maze` | Random maze generator with BFS solver |
| `neurovault` | Sci-fi dungeon crawler RPG |
| `outbreak` | Zombie survival strategy game |
| `doomfire` | Doom fire effect demo |
| `matrix` | Matrix rain effect |
| `rain` | Rainfall animation |
| `starfield` | Starfield fly-through |
| `lunar` | Lunar lander game |
| `solitaire` | Klondike solitaire card game |
| `pacman` | Pac-Man-style 21×21 maze chase — eat dots and power pellets, hunt or flee 4 ghosts |
| `iago` | Othello / Reversi — VBE board with greedy-AI opponent and persistent wins |
| `raycaster` | Wolfenstein 3D-style raycaster — fixed-point 16.16 math, WASD movement |
| `robotown` | Robot Town — logic-puzzle adventure inspired by Robot Odyssey |
| `breakout` | Breakout/Arkanoid clone — 5×10 bricks, three lives, LEFT/RIGHT paddle |

> **29 games total** in `/games` — run any from anywhere thanks to PATH.

### Utilities

| Program | Description |
| --------- | ------------- |
| `edit` | Full-screen text editor with save/load |
| `burrow` | Dual-pane file manager TUI (Midnight Commander-style) |
| `tcc` | Tiny C Compiler — compile C to ELF inside the OS |
| `grep` | Pattern search in files |
| `sort` | Sort lines alphabetically |
| `hexdump` | Hex/ASCII file viewer |
| `sed` | Stream editor (search and replace) |
| `tr` | Character translator |
| `csv` | CSV file viewer with formatted columns |
| `wc` | Line, word, and byte counter |
| `pager` | File pager (like `more`) |
| `cal` | Calendar with current day highlighted |
| `calc` | Interactive calculator (+, -, ×, ÷, %) |
| `mandel` | Mandelbrot set renderer (fixed-point) |
| `mandelbrot` | Full-color Mandelbrot at 640×480×32 bpp, rainbow escape-time palette |
| `julia` | Interactive Julia set renderer — arrow keys move *c*, +/- zoom |
| `more` | Paging text viewer — SPACE=next page, ENTER=line, Q=quit |
| `top` | Real-time process monitor with memory bar, refreshes every second |
| `tar` | HBTAR1.0 flat archive — create, extract, list (up to 64 files) |
| `nm` | ELF32 symbol table reader — address, type, and name |
| `awk` | Pattern/action processor — `$n`, `NR`, `NF`, `print`, `gsub`, `/regex/`, `BEGIN`/`END` |
| `basic` | GW-BASIC-style interpreter with strings, loops, DATA/READ, and file mode |
| `bf` | Brainfuck interpreter |

### API Libraries (`programs/lib/` and `programs/`)

| Library | Functions | Description |
| --------- | --------- | ------------- |
| `string.inc` | 30+ | String manipulation, comparison, search, memory ops |
| `io.inc` | 20+ | Console I/O, file operations, argument parsing |
| `math.inc` | 10+ | Number parsing/formatting, arithmetic |
| `vga.inc` | 15+ | VGA text mode, cursor, color, UI drawing |
| `mem.inc` | 10+ | Heap allocation, pool/arena allocators |
| `data.inc` | 10+ | Stacks, queues, bitmaps, dynamic arrays |
| `net.inc` | 10+ | TCP/UDP sockets, DNS, ICMP ping |
| `gui.inc` | 10+ | Burrows desktop GUI wrappers |
| `sprite.inc` | 4 | VBE sprite drawing: alpha, opaque, color-key, scaled |

---

## 🔧 Build Targets

| Command | Description |
| --------- | ------------- |
| `make full` | Complete build: boot + kernel + programs + filesystem |
| `make run` | Launch the 32-bit image in QEMU (default tree) |
| `make run-32` | Alias for `make run` |
| `make debug` | Launch with QEMU monitor on stdio |
| `make iso` | Build the installer disc (`ISO_IMAGE_MB`, default 256) |
| `make check` | Run the regression suite and HBFS integrity checks |
| `make clean` | Remove all build artifacts |
| `make sizes` | Show component sizes |
| `make programs` | Assemble all user programs |
| `make populate` | Populate the existing image filesystem |
| `make image-rebuild` | Discard the image and populate cache, then rebuild every file |
| `make kernel-only` | Rebuild and patch the kernel and stage 2 |
| `make lint` | Run repository consistency and NASM checks |
| `make check-samples` | Validate NASM, C, Perl, and BASIC sample sources |
| `make check-qemu` | Verify that QEMU is available |
| `make run-serial` | Boot with a diagnostic serial TCP endpoint on port 4555 |
| `make run-iso` | Boot the installer disc in QEMU with a blank target disk |
| `make iso-lite` | Build the installer disc with a 64 MB payload |
| `make iso-verify` | Validate the disc's El Torito record and payload |
| `make iso-check` | Check the disc's structure without booting it |
| `make test-iso` | Install the disc onto a blank disk in QEMU and boot it |
| `make check-strict` | Run regressions without emulator skips |
| `make check-clean` | Clean rebuild and regressions; no extra bounds instrumentation |
| `make sanitize` | Legacy alias for clean regression, not a sanitizer |
| `make bench` | Measure build and validation stages (host time) |
| `make bench-check` | Compare build-time measurements with the baseline |
| `make check-perf` | Measure the guest: syscall, yield, fork+exec+wait in TSC cycles, plus the boot footprint |
| `make check-perf-update` | Record the guest baseline for the current machine profile |
| `make hbpkg` | Build the host package-manager utility |
| `make check-hbpkg` | Test package install, association rollback, and exact removal |
| `make glyphs` | Regenerate the shell's 16x16 icon table in `kernel/glyphs.inc` |
| `make check-glyphs` | Fail when `kernel/glyphs.inc` is out of date with `tools/gen_glyphs.py` |

---

## 🖥️ System Requirements

### Emulation (Recommended)

- QEMU 6.0+ with the x86 system-emulation target (`qemu-system-x86_64` or `qemu-system-i386`)
- Linux hosts may be x86_64 or ARM64/aarch64. On ARM, QEMU uses software emulation to run the x86 guest and will be slower than on x86 hardware.
- macOS or Windows with WSL can also run QEMU; see [Installation & Build Guide](docs/INSTALL.md) for host-specific setup.

### Real Hardware

- Pentium 4 or later x86 CPU (FXSR + SSE + SSE2) with BIOS legacy boot support
- 512 MiB RAM recommended (default qualified QEMU profile); lower-memory and physical configurations require separate qualification
- IDE/SATA disk or USB drive (BIOS legacy boot)
- VGA-compatible display
- PS/2 keyboard

ARM hardware cannot boot Mellivora natively; use QEMU's x86 system emulator on ARM Linux. The ARM-host setup, including a source-build fallback when distro packages are unavailable, is covered in the [Installation & Build Guide](docs/INSTALL.md#linux-host-architectures).

---

## 📊 Stats

| Metric | Value |
| -------- | ------- |
| Kernel source | NASM modules plus the freestanding C kernel module |
| Syscalls | 210 (via `INT 0x80`) |
| Shell commands | 136 built-ins, aliases, history (128 entries), tab completion |
| User programs | Assembly and C programs built by the Makefile |
| Bundled samples | 46 (2 NASM + 19 C + 11 Perl + 6 BASIC + 8 batch) in `/samples` |
| API libraries | 18 reusable `.inc` modules in `programs/lib/` |
| Disk image | 2 GB raw HBFS image |
| HBFS directory capacity | 455 nominal v3 entries, root or subdirectory |
| Concurrent tasks | 128 (preemptive scheduler, 4 priority levels) |

---

## 📜 License

This project is licensed under the [GNU GPL version 3 only](LICENSE) (GPL-3.0-only). Previously granted MIT permissions remain valid; see [LICENSE-MIT-LEGACY](LICENSE-MIT-LEGACY).

Copyright (c) 2026 Honey Badger Universe LLC

---

## 🦡 Why "Mellivora"?

*Mellivora capensis* — the honey badger. Small, tough, and fearless. Just like this OS.

### Component Naming

| Component | Name | Full Name |
| --- | --- | --- |
| Kernel | **Mellivora** | Mellivora OS kernel |
| Init System | **Ratel** | Hardware & subsystem initialization |
| Shell | **HB Lair** | Honey Badger Lair |
| Filesystem | **HBFS** | Honey Badger File System |
| Utilities | **HBU** | Honey Badger Utilities (GNU-like tools) |

## Licensing transition

Future first-party development is licensed under GNU GPL version 3 only (GPL-3.0-only), subject to applicable copyright and third-party rights. See [LICENSE](LICENSE). Previously granted MIT permissions remain valid; see [LICENSE-MIT-LEGACY](LICENSE-MIT-LEGACY). Existing third-party notices and licenses remain in effect. Historical releases retain their original licensing. The dependency and contribution audit for the next GPL release is pending.

Part of the [Honey Badger Universe workshop](https://github.com/James-HoneyBadger/James-HoneyBadger#philosophy--open-source-commitment). Built for curiosity; shared for anyone interested.
