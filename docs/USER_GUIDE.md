# Mellivora OS — User Guide

Start here to explore Mellivora/OS safely, then use this guide to look up
HB Lair shell commands, file management and application workflows.

## A first session for a new user

Mellivora/OS is a small independent 32-bit x86 computer environment. You
can explore an unfamiliar operating system, keep simple text files, try
command-line utilities, write programs and explore standalone graphics.
Mellivora 16 is shell-first: Burrows is archived, not shipped. Existing desktop
applications do not run automatically, and physical installation is not
yet qualified. A disposable virtual machine is the best place to start.

### Start without changing your computer

1. Visit the [release downloads](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/releases)
   and check which artifacts and checksums are currently available.
   If there is a Live ISO, match its checksum and attach it as a virtual
   CD in a fresh BIOS-compatible x86 VM. Select **Try**, not Install.
   Do not attach host drives or pass through real storage. If a built
   image is unavailable, follow the [installation/build guide](INSTALL.md).
2. For a source build on a supported host, install the documented NASM,
   C compiler, Python, Make and QEMU prerequisites. From the source root,
   run `make full` and `make run`. This creates and boots a virtual
   disk image; keep it separate from any existing image containing work.
3. On Apple Silicon use x86 **emulation**, not ARM virtualization; on an
   Intel/AMD computer use the documented x86 VM setup. Do not use an
   experimental physical install as a first session.
4. At `Lair:/>`, type `ver` and `help`, one at a time with Enter.
   If using a Live disc, the root filesystem is in RAM; work vanishes when
   powered off unless separately saved. The ordinary ISO is an installer,
   not a Live disc. See [live media details](INSTALL.md#the-live-disc).

### Make yourself at home

| I want to… | Use |
| --- | --- |
| See what is installed | `dir`, `help`, `which hello` |
| Write a note | `edit todo.txt` |
| Find files and organize projects | `cd`, `dir -l`, `copy`, `ren` |
| Learn assembly, BASIC or C | Look in /samples; follow the programming guide |
| Explore graphics | `colors` or other standalone graphics applications |
| Take a break | `snake`; see the `/games` directory |
| Understand the machine | `ver`, `mem`, `df`, `disk` |

The prompt includes your current directory. Arrow Up recalls a command,
Tab completes a filename, and Ctrl+C cancels or interrupts. Follow an
application's own exit keys rather than interrupting a write.

### Create a little notebook

At the prompt, type `edit todo.txt`. Choose a new filename if that one
already exists. Type your shopping list or experiment notes, press
**Ctrl+S** to save, then **Ctrl+Q** or Esc to exit. At the prompt:

    cat todo.txt
    copy todo.txt todo-copy.txt
    dir -l

Read your copy with `cat todo-copy.txt`. Use a new destination so you
do not lose existing work. A second file on the same disk is not an
independent backup. Use the shell's shutdown command before copying its entire
virtual disk image to a safe location. A Live session's RAM is volatile.

### Explore and learn

Enter `cd /samples` then `dir` to find examples. `cd /` returns to
the root. Run `hello` to try a bundled program and `snake` for a game
(where present in your image). Esc exits most interactive programs.
The [tutorial](TUTORIAL.md) walks through a first assembly program, C
compilation and scripts. The [programming guide](PROGRAMMING_GUIDE.md)
explains the native development environment.

Use standalone graphics and games directly from the shell. The Burrows
desktop is an archived experiment, not included in version 16. HB Prism is
an opt-in local windowing session: run `startprism` to enter it and press
ESC or q to return to HB Lair; it is never started automatically. See
the [release notes](release-16/RELEASE-NOTES.md) for storage changes:
new unencrypted installs use HBFS v4; your existing v3 disk is not
automatically converted. Keep a backup and use a separate VM drive.

### If something goes wrong

- No boot: confirm BIOS boot and an x86 VM, not UEFI-only or an ARM guest.
  Follow [installation troubleshooting](INSTALL.md).
- No keyboard input: check VM focus, its emulated keyboard configuration
  and the known issues. Do not change physical boot settings.
- File not found: use `pwd` and `dir`; Live media is temporary.
- Page fault or unexpected reset: preserve the virtual disk and record
  the version, VM configuration and exact steps. See [known issues](KNOWN_ISSUES.md).
- Never choose an installer target unless it is an expendable virtual disk
  you have explicitly identified. Keep originals and snapshots.

For an overview of internals use the [technical guide](TECHNICAL_REFERENCE.md).
The rest of this document is the detailed shell and application reference.

---

## Table of Contents

1. [Getting Started](#getting-started)
2. [Keyboard Controls](#keyboard-controls)
3. [Directory Structure](#directory-structure)
4. [Navigation & PATH](#navigation--path)
5. [Shell Commands Reference](#shell-commands-reference)
6. [File Operations](#file-operations)
7. [Text Processing](#text-processing-hbu--honey-badger-utilities)
8. [Environment Variables & Aliases](#environment-variables--aliases)
9. [Batch Scripting](#batch-scripting)
10. [Programs](#programs)
11. [The C Compiler (TCC)](#the-c-compiler-tcc)
12. [Tips & Tricks](#tips--tricks)
13. [Limitations](#limitations)

---

## Getting Started

When Mellivora boots, you see a blue banner and the HB Lair shell prompt:

```text
Lair:/>
```

The part after the colon shows your current directory (`/` is root). Type commands and
press **Enter** to execute them. Type `help` to see all available commands.

---

## Keyboard Controls

### Shell Input

| Key | Action |
| --- | --- |
| **Enter** | Execute the current command |
| **Backspace** | Delete character before cursor |
| **Tab** | Auto-complete filename (cycles through matches) |
| **Up Arrow** | Previous command from history |
| **Down Arrow** | Next command in history |
| **Ctrl+C** | Cancel current input / abort running program |
| **Home** | Move cursor to beginning of line |
| **End** | Move cursor to end of line |

### In Programs

| Key | Action |
| --- | --- |
| **Ctrl+C** | Hard-abort — immediately terminates and returns to shell |
| **ESC** | Most programs use ESC to quit (games, editor, calculator) |

### Command History

The shell remembers the last **128 commands** (256 bytes each). Use **Up** and **Down** arrows to browse.
Press **Enter** to re-execute a recalled command. Type `!N` to recall command N, or `!!` for the last one.

---

## Directory Structure

Mellivora organizes files into subdirectories:

```text
/
├── bin/          Generated utility programs (edit, grep, sort, tcc, sed, awk, top, tar, ...)
├── games/         Games (2048, snake, tetris, galaga, pacman, rogue, robotown, ...)
├── apps/          Package registration links
├── samples/       44 source files (19 C, 11 Perl, 6 BASIC, 8 batch)
├── docs/           text files (readme.txt, license.txt, notes.txt, ...)
└── script.bat      Example batch script
```

Directories support up to 16 levels of nesting. The root directory holds up to **455**
entries; subdirectories have the same nominal v3 capacity; v4 metadata and stream entries reduce usable capacity.

---

## Navigation & PATH

### Navigating Directories

```text
Lair:/> cd bin               # Enter a subdirectory
Lair:/bin> cd ..             # Go up one level
Lair:/> cd games             # Enter another directory
Lair:/games> cd /            # Return to root
Lair:/> cd docs/subdir       # Multi-component paths work
Lair:/docs/subdir> pwd       # Print current directory
/docs/subdir
```

### The PATH Variable

Programs in `/bin` and `/games` run from anywhere — you don't need to `cd` into their
directories first. This is because the default **PATH** is set to `/bin:/games`.

```text
Lair:/> snake                # Found via PATH in /games
Lair:/> hello                # Found via PATH in /bin
```

When you type a program name, the shell searches:

1. Built-in commands (help, dir, cat, etc.)
2. Current directory
3. Each directory in PATH (left to right)

### Customizing PATH

```text
Lair:/> set PATH /bin:/games:/samples    # Add /samples to PATH
Lair:/> set                              # View all variables (including PATH)
```

### Using Full Paths

All file commands accept absolute and relative paths:

```text
Lair:/> cat /docs/readme           # Absolute path
Lair:/> cat ../docs/readme         # Relative path
Lair:/> diff /docs/readme /docs/notes
Lair:/> run /bin/hello
Lair:/games> cat /samples/hello.c  # Access files across directories
```

### Pipes & Redirection

The shell supports basic Unix-style redirection, single-line pipelines, and command chaining:

```text
Lair:/> echo hello > greet.txt     # Write command output to a file
Lair:/> echo world >> greet.txt    # Append output to a file
Lair:/> cat < greet.txt            # Read from redirected stdin
Lair:/> cat greet.txt | wc         # Pipe output into another command
Lair:/> cat /docs/readme | head -n 5
Lair:/> cat /docs/readme | rev
Lair:/> cat /docs/readme && echo ok
Lair:/> cat missing.txt || echo fallback
```

Commands such as `cat`, `head`, `tail`, `wc`, `uniq`, `rev`, and `tac` accept piped or redirected input when no filename is supplied.

Use `cmd1 && cmd2` to run `cmd2` only when `cmd1` succeeds, and `cmd1 || cmd2` to run `cmd2` only when `cmd1` fails.

---

## Shell Commands Reference

### Help & System Information

| Command | Description |
| --- | --- |
| `help` | List built-ins grouped by category |
| `help COMMAND` | Usage and description for one built-in |
| `help -a` | Every built-in name, one per line |
| `ver` | Show OS version, hardware info, feature list |
| `time` | Display uptime in seconds since boot |
| `date` | Show current date and time (YYYY-MM-DD HH:MM:SS) |
| `mem` | Display memory info (free pages, MB, timer ticks) |
| `disk` | Show disk info (total sectors, size in MB); rescans the USB ports, and reports an attached stick's size and first block |
| `df` | Filesystem usage (total/used/free blocks, file count) |
| `sysinfo` | Run the sysinfo program for detailed system information |

### Screen & Display

| Command | Description |
| --- | --- |
| `clear` / `cls` | Clear the screen |
| `color FG BG` | Set text color (hex 0–F, e.g., `color A 0` for green on black) |
| `beep` | Play a beep through the PC speaker |
| `startprism` | Enter the opt-in HB Prism local windowing session; ESC or q returns to HB Lair |

### Directory Navigation

| Command | Description |
| --- | --- |
| `dir` / `ls` | List files in current directory |
| `dir -l` | Long format with types and sizes |
| `cd DIR` | Change directory (`cd /`, `cd ..`, `cd bin`, `cd /docs/sub`) |
| `DIR` | Typing a directory's name enters it, the way typing a program's name runs it |
| `pwd` | Print current working directory path |
| `mkdir NAME` | Create a new subdirectory |

### File Viewing

| Command | Description |
| --- | --- |
| `cat FILE` | Display entire file contents |
| `cat -n FILE` | Display with line numbers |
| `head FILE` | Show first 10 lines |
| `head -n 20 FILE` | Show first 20 lines |
| `tail FILE` | Show last 10 lines |
| `tail -n 5 FILE` | Show last 5 lines |
| `more FILE` | Page through file (Space = next page, Q = quit) |
| `hex FILE` | Hexadecimal dump of file |
| `size FILE` | Show file size in bytes/blocks and type |
| `strings FILE` | Extract printable strings (default ≥4 chars) |

### File Creation & Editing

| Command | Description |
| --- | --- |
| `write FILE` | Create/overwrite file (type text, blank line to end) |
| `append FILE TEXT` | Append text to existing file |
| `touch FILE` | Create an empty file |
| `edit FILE` | Launch the full-screen text editor |

### File Management

| Command | Description |
| --- | --- |
| `copy SRC DEST` | Copy a file (wildcards supported: `copy *.txt backup/`) |
| `ren OLD NEW` | Rename a file; its streams move with it |
| `del FILE` / `rm FILE` | Delete a file (wildcards: `del *.tmp`); its streams go with it |
| `stream list FILE` | List a file's alternate data streams and their sizes |
| `stream read FILE STREAM` | Print a stream, also reachable as `cat FILE:STREAM` |
| `stream write FILE STREAM TEXT` | Create or replace a stream's content |
| `stream delete FILE STREAM` | Delete one stream |
| `compact FILE` | Store the file as 16 KiB compressed chunks (size unchanged, fewer blocks) |
| `expand FILE` | Rewrite a compressed file as plain blocks; needed before in-place writes or a truncate |
| `label [NAME]` | Print the volume's label, or name it (root only, up to 31 printable characters) |
| `eject` | Flush the journal and block cache and release the removable volume, refusing while pages are mapped |
| `snapshot [create\|info\|drop]` | Take a copy-on-write snapshot of the volume, report how much of its map is used, or drop it and give every block back (root only) |
| `snapshot cat FILE` | Print a file as it was when the snapshot was taken, including a file deleted since |

If `repair fix` reports an active snapshot on a damaged volume, save any needed snapshot files first. Only if you intend to discard that restore point, run `snapshot drop`, then `repair fix`. A guarded drop detaches the snapshot without changing the untrusted allocation bitmap; repair reclaims only blocks with no remaining owner. The repair command never drops a snapshot automatically.

### Text Processing (HBU — Honey Badger Utilities)

| Command | Description |
| --- | --- |
| `diff FILE1 FILE2` | Line-by-line file comparison (shows `<` for differences) |
| `paste FILE1 FILE2` | Merge lines from two files side-by-side with tab separator |
| `uniq FILE` | Remove adjacent duplicate lines |
| `uniq -c FILE` | Show count prefix for each line |
| `uniq -d FILE` | Show only duplicate lines |
| `rev FILE` | Reverse each line character-by-character |
| `find [-i] [-c] PATTERN FILE` | Search file **contents** for a pattern (`-i` ignore case, `-c` count matches). To match *file names*, use `dir`/`del`/`copy` wildcards or `tree`. |
| `wc FILE` | Count lines, words, and bytes |
| `cut -f LIST FILE` | Extract specific fields (columns) from text |
| `tee FILE` | Read input and duplicate to stdout and file |
| `head [-n NUM] FILE` | Print first N lines (default: 10) |
| `tail [-n NUM] FILE` | Print last N lines (default: 10) |
| `od [FILE]` | Print octal/hex dump of file contents |

### Program Execution

| Command | Description |
| --- | --- |
| `PROGRAM` | Just type the name — found via current dir then PATH |
| `PROGRAM args` | Pass arguments (e.g., `edit myfile.txt`) |
| `run FILE` | Explicitly execute a program file |
| `which NAME` | Show if built-in or locate external program in PATH |
| `enter` | Enter raw hex bytes to create a program |
| `batch FILE` | Execute a batch script |

### Environment Variables

| Command | Description |
| --- | --- |
| `set` | Display all environment variables |
| `set NAME VALUE` | Set a variable (e.g., `set PATH /bin:/games`) |
| `unset NAME` | Remove a variable |
| `echo TEXT` | Print text with `$VAR` expansion |
| `echo -n TEXT` | Print without trailing newline |

### Aliases

| Command | Description |
| --- | --- |
| `alias` | List all defined aliases |
| `alias NAME COMMAND` | Define an alias (e.g., `alias ll dir -l`) |
| `alias NAME` | Show what an alias expands to |

### History

| Command | Description |
| --- | --- |
| `history` | Display numbered command history |

### System Operations

| Command | Description |
| --- | --- |
| `shutdown` | Power off (ACPI S5 shutdown, works in QEMU) |
| `format` | Format HBFS filesystem (**erases all files!** — requires `y` confirm) |
| `sleep N` | Pause for N seconds (Ctrl+C to abort) |

---

## File Operations

### Creating Files

```text
Lair:/> write myfile.txt
Hello, this is my file.
Second line here.
                              ← (blank line ends input)
Lair:/>
```

### Viewing Files

```text
Lair:/> cat myfile.txt       # Full contents
Lair:/> cat -n myfile.txt    # With line numbers
Lair:/> head -n 5 myfile.txt # First 5 lines
Lair:/> more /docs/readme    # Page-by-page (paths work!)
```

### Copying, Renaming, Deleting

```text
Lair:/> copy myfile.txt backup.txt
Lair:/> ren backup.txt archive.txt
Lair:/> del archive.txt
```

### Wildcards

The `del` and `copy` commands support `*` and `?` wildcards:

```text
Lair:/> del *.tmp            # Delete all .tmp files
Lair:/> copy *.c backup/     # Copy all .c files (future feature)
```

### Working Across Directories

All file commands accept paths:

```text
Lair:/> cat /docs/readme
Lair:/> head /samples/hello.c
Lair:/> diff /docs/readme /docs/notes
Lair:/> wc /samples/fib.c
Lair:/games> cat /docs/license
```

---

## Text Processing Examples

### Searching in Files

`find` (built-in) and `grep` (program in `/bin`) both search the *contents* of a file:

```text
Lair:/> find syscall /docs/notes    # Search for "syscall" in notes (prints "line: text")
Lair:/> find -i SNAKE /docs/notes   # Case-insensitive
Lair:/> find -c syscall /docs/notes # Print only the number of matching lines
Lair:/> grep syscall /docs/notes    # Same search as an external program (pipes well)
```

Neither searches file *names*. For that, use a wildcard with `dir`, or `tree` to walk
the tree:

### Comparing Files

```text
Lair:/> diff file1.txt file2.txt
< Line only in file1           (shown in red)
> Line only in file2           (shown in green)
  Common line                  (shown in default color)
```

### Removing Duplicates

```text
Lair:/> uniq data.txt         # Remove adjacent duplicates
Lair:/> uniq -c data.txt      # Show counts
Lair:/> uniq -d data.txt      # Show only duplicated lines
```

### Reversing

```text
Lair:/> rev myfile.txt        # Reverse characters in each line
Lair:/> tac myfile.txt        # Print lines in reverse order (last first)
```

---

## Environment Variables & Aliases

### Setting Environment Variables

```text
Lair:/> set name James        # Set a variable
Lair:/> echo Hello, $name!    # Use in echo ($VAR expansion)
Hello, James!
Lair:/> set                   # List all variables
  PATH=/bin:/games
  name=James
Lair:/> unset name            # Remove a variable
```

**Limits:** 32 variables, 128 bytes each (name + value combined).

The `PATH` variable is special — it controls where the shell searches for programs.

### Defining Aliases

```text
Lair:/> alias ll dir -l       # Create an alias
Lair:/> ll                    # Runs "dir -l"
Lair:/> alias                 # List all aliases
  ll = dir -l
Lair:/> alias ll              # Show specific alias
  ll = dir -l
```

**Limits:** 16 aliases, 32-byte name, 224-byte command.

---

## Batch Scripting

### Creating a Script

```text
Lair:/> write startup.bat
echo === System Starting ===
date
echo Files in root:
dir
echo === Ready ===

Lair:/>
```

### Running a Script

```text
Lair:/> batch startup.bat
> echo === System Starting ===
=== System Starting ===
> date
2026-04-06 14:30:00
> echo Files in root:
Files in root:
> dir
bin             games           samples         docs            script.bat
> echo === Ready ===
=== Ready ===
```

Each line is shown with a `>` prefix before execution.

### Script Capabilities

Batch scripts can use:

- All shell commands (`cat`, `dir`, `del`, `run`, etc.)
- `echo` with `$VAR` expansion
- `set` and `unset` for variables
- Program execution by name
- Nested `batch` calls
- Full path support (`cat /docs/readme`)

---

## Programs

Mellivora ships with 264 assembly sources and generated user-space programs organized
in `/bin` and `/games`. The exact generated file list can change as apps
are added; use `dir` in each directory for the current image contents.

### Games (in /games)

| Program | Controls | Description |
| --- | --- | --- |
| `2048` | Arrows/WASD/HJKL move, U undo, R new game, Q quit | Slide and merge tiles to reach 2048, with score, best and one-step undo; `2048 --selftest` checks the rules |
| `snake` | Arrow keys, ESC | Classic snake — eat food, grow, don't crash (VBE) |
| `tetris` | ←→ move, ↑ rotate, ↓ soft drop, Space hard drop, ESC quit | Tetris with 7 pieces, scoring, and levels (VBE) |
| `mine` | Arrow keys, Space reveal, F flag, ESC quit | Minesweeper |
| `galaga` | ←→ move, Space shoot, ESC quit | Space shooter with pixel-art sprites and enemy waves (VBE) |
| `blackjack` | Number keys for menu choices | Blackjack (21) card game |
| `rogue` | hjkl / arrow keys, ESC quit | ASCII dungeon crawler |
| `freecell` | Arrow keys + Enter, ESC quit | FreeCell solitaire |
| `iago` | Arrow keys + Enter, ESC quit | Reversi / Othello board game |
| `adventure` | Text commands (GO, LOOK, TAKE, ...) | Interactive fiction text adventure |
| `connect4` | Number keys 1–7 for column, ESC | Connect Four |
| `mastermind` | Type color codes, Enter | Code-breaking game |
| `hangman` | Type letters, Enter | Hangman word game |
| `tictactoe` | Number keys 1–9 for position | Tic-tac-toe |
| `simon` | Number keys 1–4 | Simon says memory game |
| `pacman` | Arrows, R restart, ESC quit | Pac-Man-style maze chase — eat dots/pellets, hunt or flee 4 ghosts |
| `guess` | Type numbers, Enter | Number guessing with hints |
| `kingdom` | Number keys for menus | Medieval kingdom management simulation |
| `life` | ESC quit | Conway's Game of Life — auto-running simulation (VBE) |
| `maze` | ESC quit | Random maze generation + BFS solve |
| `neurovault` | Text commands (LOOK, GO, TAKE, etc.) | Sci-fi interactive fiction adventure |
| `outbreak` | Number keys for menus | Zombie survival strategy game |
| `doomfire` | ESC quit | Animated Doom fire effect (VBE) |
| `matrix` | ESC quit | Matrix rain animation |
| `rain` | ESC quit | Rainfall animation |
| `starfield` | ESC quit | Starfield fly-through |
| `lunar` | Thrust/rotate keys, ESC quit | Lunar lander game |
| `solitaire` | Arrow keys + Enter, ESC quit | Klondike solitaire card game |
| `worm` | Arrow keys | Multi-worm arena game |
| `robotown` | Arrow keys, ESC quit | Robot city-building strategy game |

**Persistent high scores (v6.5+)** — most games now save your best
score (or total wins) to `/scores/<game>` and play short win/lose audio
cues at the end of each round. Wired games include: `tetris`,
`snake`, `simon`, `galaga`, `mastermind`, `hangman`,
`tictactoe`, `connect4`, `mine`, `guess`, `blackjack`,
`iago`, `solitaire`, `lunar`, `kingdom`, `rogue`,
`outbreak`, and `pacman`.

### Utilities (in /bin)

`elfinfo`, `elfcat` and `elfwc` are built as ELF32 executables rather than flat
binaries — same source, same runtime, different container; the loader places
them from their own program headers (PROGRAMMING_GUIDE.md §19). Everything else
in the table is a flat binary.

| Program | Usage | Description |
| --- | --- | --- |
| `hello` | `hello` | Hello World — template program |
| `edit` | `edit [FILE]` | Full-screen text editor (Ctrl+S save, Ctrl+Q/ESC quit) |
| `burrow` | `burrow` | Dual-pane file manager (Tab switch, F5 copy, F8 delete) |
| `tcc` | `tcc FILE.c [output]` | Tiny C Compiler — one argument compiles to `FILE.bin` and runs it; two arguments write `output` without running |
| `grep` | `grep PATTERN FILE` | Search for pattern in file |
| `sort` | `sort FILE` | Sort file lines alphabetically |
| `hexdump` | `hexdump FILE` | Hex + ASCII file dump |
| `sed` | `sed [-n] [-e SCRIPT] [SCRIPT] [FILE]` | Full-featured stream editor (`s///g`, `d`, `p`, `=`, `q`, `y///`, ranges) |
| `cut` | `cut -f LIST [-d C] FILE` | Field extractor (supports lists/ranges like `1,3,5-7`) |
| `tr` | `tr SET1 SET2 FILE` | Character translator |
| `tee` | `tee INPUTFILE OUTPUTFILE` | Print file and copy it to another file |
| `head` | `head [-n NUM] [FILE]` | Print first N lines (default 10) |
| `tail` | `tail [-n NUM] [FILE]` | Print last N lines (default 10) |
| `more` | `more [FILE]` | Page through file (Space = next page, Enter = line, Q = quit) |
| `awk` | `awk [-F SEP] 'PROG' [FILE]` | Pattern/action text processor (`$n`, `NR`, `NF`, `gsub`, `BEGIN`/`END`) |
| `tar` | `tar c\|x\|t ARCHIVE [FILES]` | HBTAR1.0 archive: create, extract, list (up to 64 files × 64 KB each) |
| `top` | `top` | Real-time process monitor with memory bar (refreshes every second) |
| `nm` | `nm FILE [FILE ...]` | ELF32 symbol table reader (address, type, name) |
| `elfinfo` | `elfinfo [FILE]` | Describe an ELF32 image: class, machine, entry, `PT_LOAD` segments (default `/bin/elfinfo`) |
| `elfcat` | `elfcat [-n] FILE...` | Print files, optionally numbered |
| `elfwc` | `elfwc [-l] [-w] [-c] FILE...` | Count lines, words and bytes |
| `pciinfo` | `pciinfo` | List all detected PCI devices with bus:device.function addresses |
| `rev` | `rev [FILE]` | Reverse each line (chars in reverse order) |
| `yes` | `yes [STRING]` | Output STRING repeatedly (default "y") until interrupted |
| `true` | `true` | Exit with success code (for scripts) |
| `false` | `false` | Exit with failure code (for scripts) |
| `whoami` | `whoami` | Print current user (always "root") |
| `seq` | `seq N` | Print numbers 1 to N (one per line) |
| `basename` | `basename PATH` | Extract filename from path |
| `dirname` | `dirname PATH` | Extract directory from path (or "." if none) |
| `id` | `id` | Print user and group IDs (root=0) |
| `sleep` | `sleep SECONDS` | Pause for N seconds |
| `od` | `od [FILE]` | Octal/hex dump of file |
| `csv` | `csv FILE` | Formatted CSV viewer with colored headers |
| `wc` | `wc FILE` | Line, word, byte count |
| `pager` | `pager FILE` | Page-by-page file viewer |
| `cal` | `cal` | Calendar for current month |
| `calc` | `calc` | Interactive calculator (+, -, *, /, %) |
| `mandel` | `mandel` | Classic Mandelbrot renderer (text-mode) |
| `mandelbrot` | `mandelbrot` | Mandelbrot set at 640×480×32 bpp; rainbow escape-time palette (VBE) |
| `julia` | `julia` | Interactive Julia set renderer — arrow keys move `c`, +/- zoom (VBE) |
| `cube` | `cube` | Perspective-projected rotating wireframe cube (VBE) |
| `breakout` | `breakout` | Breakout/Arkanoid clone: 5×10 bricks, 3 lives, ←→ paddle (VBE) |
| `blitdemo` | `blitdemo` | Bouncing color-keyed sprite demo (VBE) |
| `gfxdemo` | `gfxdemo` | Scrolling rainbow gradient + bouncing sprite (VBE) |
| `gfxplasma` | `gfxplasma` | Classic sum-of-sines plasma effect 640×480 (VBE) |
| `audiodemo` | `audiodemo` | Probes SB16/AC'97, plays PC-speaker melody, then 16-bit PCM playback |
| `soundviz` | `soundviz` | SB16 chord sequence with animated waveform visualizer (VBE) |
| `basic` | `basic` | GW-BASIC-style interpreter with strings, `WHILE/WEND`, `DATA/READ`, and file mode |
| `banner` | `banner` | Colorful ASCII art banner |
| `colors` | `colors` | VGA color palette demo |
| `fibonacci` | `fibonacci` | Fibonacci sequence |
| `primes` | `primes` | Prime number calculator |
| `sysinfo` | `sysinfo` | Detailed system information |
| `uptime` | `uptime` | System uptime display |

### The Text Editor (edit)

| Key | Action |
| --- | --- |
| Arrow keys | Move cursor |
| Page Up/Down | Scroll by screen height |
| Home/End | Beginning/end of line |
| Backspace | Delete before cursor |
| Delete | Delete at cursor |
| Enter | Insert new line |
| Ctrl+S | Save file |
| Ctrl+Q / ESC | Quit editor |

Usage:

```text
Lair:/> edit myfile.txt      # Open specific file
Lair:/> edit                  # Opens scratch.txt by default
```

---

## The C Compiler (TCC)

Mellivora includes a Tiny C Compiler that compiles a subset of C into a 32-bit
flat executable (`<source>.bin`) and runs it immediately — all inside the OS.

### Compiling and Running C Programs

```text
Lair:/> tcc /samples/hello.c
Compiling hello.c...
Running...
Hello, World!
Lair:/>
```

### Available Samples (in /samples)

| File | Description |
| --- | --- |
| `hello.c` | Hello World |
| `fib.c` | Fibonacci sequence |
| `primes.c` | Prime number sieve |
| `calc.c` | Integer calculator |
| `matrix.c` | Matrix rain animation |
| `hanoi.c` | Tower of Hanoi solver |
| `bf.c` | Brainfuck interpreter |
| `wumpus.c` | Hunt the Wumpus game |
| `boxes.c` | Box drawing demo |
| `stars.c` | Starfield animation |
| `echo.c` | Echo arguments |
| `factorial.pl` | Factorial (Perl) |
| `fizzbuzz.pl` | FizzBuzz (Perl) |
| `guess.pl` | Number guessing game (Perl) |
| `hello.pl` | Hello World (Perl) |
| `strings.pl` | String operations demo (Perl) |
| `arrays.pl` | Array operations demo (Perl) |

### Supported C Features

- Variables (`int` type, global and local)
- Functions with parameters and return values
- Control flow: `if`/`else`, `while`, `for`
- Operators: `+`, `-`, `*`, `/`, `%`, comparisons, logical
- `printf()` with `%d` and `%s` format specifiers
- `putchar()`, `getchar()`
- Arrays and pointers (basic support)

### Writing Your Own C Programs

```text
Lair:/> write myprogram.c
int main() {
    printf("Hello from my C program!\n");
    int x = 42;
    printf("x = %d\n", x);
    return 0;
}

Lair:/> tcc myprogram.c
```

---

## Standalone graphics

Mellivora's primary interface is the command line. Run individual VBE
graphics applications directly from the shell (for example, `plasma` or
`periodic`). Burrows is archived in `Experiment/Burrows/` and is not built.

## Tips & Tricks

### Tab Completion

Start typing a filename and press **Tab** to auto-complete:

```text
Lair:/> cat rea[Tab]
Lair:/> cat readme             ← completed automatically
```

If multiple files match, press Tab repeatedly to cycle through them.

### Quick File Inspection

```text
Lair:/> wc /docs/readme        # How big is it?
Lair:/> find memory /docs/notes # Search for "memory"
Lair:/> hex /bin/hello          # Look at binary structure
Lair:/> strings /bin/hello      # Find text in a binary
```

### Using which to Find Programs

```text
Lair:/> which snake
snake is /games/snake (external)
Lair:/> which cat
cat is a built-in command
Lair:/> which nonexistent
nonexistent: not found
```

### Startup Automation

```text
Lair:/> write init.bat
clear
echo Welcome to Mellivora OS!
date
echo
dir
echo Type 'help' for commands.

Lair:/> batch init.bat
```

### Color Customization

```text
Lair:/> color A 0              # Green text on black background
Lair:/> color F 1              # White text on blue background
Lair:/> color 7 0              # Reset to default (light gray on black)
```

Color values (hex): 0=Black, 1=Blue, 2=Green, 3=Cyan, 4=Red, 5=Magenta, 6=Brown,
7=LightGray, 8=DarkGray, 9=LightBlue, A=LightGreen, B=LightCyan, C=LightRed,
D=LightMagenta, E=Yellow, F=White

---

## Limitations

- **Paging without isolation:** the kernel maps all of RAM 1:1, so every task
  still shares one flat address space for kernel memory.
- **Permissions are enforced on the paths that are gated:** `open`, `SYS_FWRITE`
  over an existing file, `unlink`, `truncate`, `rename`, and creating a name in
  a directory all check the mode against your effective uid/gid, and a file
  with an ACL is decided by its ACEs instead. `dirperm_test` proves the
  directory case from the one angle the check cannot be confused with: a user
  who owns the directory outright and still may not write to it.
- **ACLs are inherited by flag, not by default:** an ACE written as `7i`
  (`acl set DIR u5 7i`) is passed to everything created in that directory, with
  the flag cleared for files and kept for subdirectories. An ACE without the
  flag stays where it was written.
- **`chmod` is the owner's to make, `chown` is root's.**
- **Case-sensitive filenames:** `README.txt` and `readme.txt` are different files.
- **512 MB RAM limit:** The physical memory manager stops handing out frames at
  `0x20000000` so a frame can never collide with a user address. All of RAM below
  that ceiling is identity-mapped at boot; user pages are demand-mapped above it.
- **Root and subdirectories:** nominal 455 v3 directory entries each; metadata and streams can reduce usable capacity.
- **16-level directory nesting:** Maximum subdirectory depth.
- **Tab completion:** completes every built-in name and files in the current
  directory, but not programs found through PATH.
- **Single pipe stage:** Pipelines support one `|` separator per command line.
