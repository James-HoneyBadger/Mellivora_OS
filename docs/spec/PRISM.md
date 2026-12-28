# HB Prism — opt-in local windowing (16.5 foundation)

**Normative from:** 16.5 for the ABI and lifecycle below. **Governs:** the
HB Prism session, its bundled host, the `startprism` command and the
`SYS_PRISM` (210) client ABI.

HB Prism is a small, local, explicitly launched windowing session. It is **not**
Burrows, an X server, a desktop shell or a network display, and it never starts
on its own. HB Lair remains the primary interface; Prism exists only while a
user runs `startprism`, and returns to HB Lair when the session ends.

## 1. Lifecycle

```text
HB Lair prompt
  └─ startprism (built-in, no arguments)
       └─ bundled /bin/prism host
            ├─ SYS_PRISM QUERY: require ABI v1, no session active
            ├─ SYS_PRISM SESSION_START {800, 600, 32, 0}
            ├─ SYS_PRISM WINDOW_CREATE / FILL / TEXT (welcome window)
            ├─ loop: SYS_PRISM PUMP + SYS_YIELD
            └─ ESC or q: SESSION_STOP, exit 0
  └─ HB Lair prompt again, text mode restored
```

| Rule | Contract |
|---|---|
| Explicit start | Only the `startprism` built-in enters Prism. Boot, logon, services and the shell prompt never start it. |
| Session ownership | `SESSION_START` records the calling process id (thread-group id) as the owner. One session at a time. |
| Safe exit | `SESSION_STOP` frees every window buffer, clears the session and restores VGA text mode. `ESC` or `q` in the host performs this cleanly. |
| Crash and kill | Task teardown calls `prism_task_exit`: a dead client's windows are freed; a dead owner's session is torn down and the display returns to text mode. The shell's exit path is a second safety net. |
| Bundled host | `prism` is an ordinary program built from `programs/prism.asm`, installed in `/bin` and included in the normal image, live archive and release build. |

Startup failure is fail-closed:

- no VBE adapter → `PRISM_ERR_NO_DISPLAY`, no session;
- no shadow buffer after mode set → text mode restored, `PRISM_ERR_NO_MEMORY`;
- mode arguments outside the whitelist or `bpp != 32` → `PRISM_ERR_BAD_PARAM`,
  display untouched;
- an unknown ABI version or an already-active session → the host exits 1 with
  a `[prism] error ...` marker and leaves the shell in text mode.

## 2. Display and input reuse

Prism composes onto the existing display engine rather than adding a second
drawing stack:

| Need | Reused component |
|---|---|
| Mode entry, shadow buffer, text restore | `kernel/vbe.inc` (`vbe_set_mode`, `vbe_restore_text`, `vbe_dirty_present`) |
| Rectangles, blits, clipping, target switch | `kernel/gfx.inc` (`gfx_set_target`, `gfx_fill`, `gfx_blit`) |
| Glyph source | the VGA font saved by `vbe_set_mode` (`vbe_font_save_buf`, 8×16) |
| Pointer position and presence | `kernel/mouse.inc` (`mouse_present`, `mouse_x`, `mouse_y`) |
| Keyboard key polling | `kb_pollchar` in `kernel/pit.inc` (PS/2 and serial console) |
| Task identity and death | scheduler thread-group id plus exit hooks in `kernel/sched.inc` |

**IPC audit (16.5).** The existing IPC facilities are pipes, message queues,
semaphores and four fixed 4 KiB shared-memory regions. None carries a window
backing store of useful size, and a message queue is not a pixel transport.
Prism v1 therefore exposes a validated syscall ABI with kernel-owned back
buffers instead of inventing a second IPC mechanism; no shared-memory or
network surface is exposed by Prism. A future move to section-backed surfaces
or ports belongs with [IPC.md](IPC.md) and [VMM.md](VMM.md), not this
foundation.

## 3. Client ABI

One syscall, `SYS_PRISM` = **210**.

```text
EAX = 210
EBX = opcode
ECX, EDX, ESI, EDI = arguments (unused ones must be zero)
Return: EAX = result (>= 0 success, -1 failure)
        EDX = 0 on success, else PRISM_ERR_*
        EBX, ECX, ESI, EDI = per-op outputs
```

Constants and offsets exist in two copies: `kernel/prism.inc` and
`programs/lib/prism.inc`. `make check-prism-abi` fails if any client constant
differs or if `SYS_PRISM` is not row 210 of the dispatch table.

### 3.1 Operations

| Op | Name | Arguments | Result |
|---:|---|---|---|
| 0 | `QUERY` | — | EAX=ABI version (1), EBX=flags (bit 0 session active), ECX=max windows, ESI=capability bits, EDI=0 |
| 1 | `SESSION_START` | ECX → `prism_mode` (16 bytes) | EAX=0/-1 |
| 2 | `SESSION_STOP` | — (owner only) | EAX=0/-1; restores text mode |
| 3 | `SESSION_STATS` | — | EAX=0, EBX=width, ECX=height, ESI=window count, EDI=window buffer pages |
| 4 | `WINDOW_CREATE` | ECX → `prism_window_req` (24 bytes) | EAX=window id `0..3` or -1 |
| 5 | `WINDOW_DESTROY` | ECX=window id (owner only) | EAX=0/-1 |
| 6 | `WINDOW_INFO` | ECX=window id, EDX → `prism_window_info` (64 bytes) | EAX=0/-1 |
| 7 | `WINDOW_FILL` | ECX → `prism_fill_req` (24 bytes) | EAX=0/-1 |
| 8 | `WINDOW_TEXT` | ECX → `prism_text_req` (24 bytes) | EAX=0/-1 |
| 9 | `PUMP` | — (session owner only) | EAX=0 idle, 1 key event (-1 error), EBX=key byte; composites and presents |

Unknown opcodes return `-1` with `PRISM_ERR_NOT_SUPPORTED`.

### 3.2 Errors

| Code | Name |
|---:|---|
| 0 | `PRISM_ERR_OK` |
| 1 | `PRISM_ERR_NOT_SUPPORTED` |
| 2 | `PRISM_ERR_NO_SESSION` |
| 3 | `PRISM_ERR_SESSION_ACTIVE` |
| 4 | `PRISM_ERR_NOT_OWNER` |
| 5 | `PRISM_ERR_BAD_PARAM` |
| 6 | `PRISM_ERR_NO_WINDOW` |
| 7 | `PRISM_ERR_NO_MEMORY` |
| 8 | `PRISM_ERR_NO_DISPLAY` |

### 3.3 Capabilities

`QUERY` reports the implemented set in ESI:

| Bit | Name |
|---:|---|
| 0 | `PRISM_CAP_SESSION` |
| 1 | `PRISM_CAP_WINDOWS` |
| 2 | `PRISM_CAP_WINDOW_FILL` |
| 3 | `PRISM_CAP_WINDOW_TEXT` |
| 4 | `PRISM_CAP_COMPOSITE` |
| 5 | `PRISM_CAP_POINTER` |

Capabilities are added only when a syscall implements them; a bit is never
set for a planned feature.

### 3.4 Structures

All fields are little-endian `u32`; unknown flags must be zero.

`prism_mode` (16 bytes):

| Offset | Field | Meaning |
|---:|---|---|
| 0 | width | 320..1024 |
| 4 | height | 200..768 |
| 8 | bpp | must be 32 |
| 12 | flags | must be 0 |

`prism_window_req` (24 bytes):

| Offset | Field | Meaning |
|---:|---|---|
| 0 | x | content origin; `1 <= x`, `x + w <= screen_width - 1` |
| 4 | y | content origin; `y >= PRISM_TITLE_H + 1`, `y + h <= screen_height - 1` |
| 8 | w | 64..640 |
| 12 | h | 48..480 |
| 16 | title_ptr | 0 or user NUL-terminated string, truncated to 31 characters |
| 20 | flags | must be 0 |

The compositor draws a 1-pixel border and an 18-pixel title bar around the
content rectangle; the content buffer is `w × h` 32-bpp pixels, initially
zeroed.

`prism_window_info` (64 bytes, output):

| Offset | Field |
|---:|---|
| 0 | x |
| 4 | y |
| 8 | w |
| 12 | h |
| 16 | owner process id |
| 20 | flags (1 = active) |
| 24 | title, 32 bytes NUL-padded |
| 56 | reserved, zero |

`prism_fill_req` (24 bytes): `wid, x, y, w, h, colour` — opaque 0x00RRGGBB
fill clipped to the window content; a rectangle outside the content is
refused, not clipped.

`prism_text_req` (24 bytes): `wid, x, y, len, str_ptr, colour` — `len` is
1..128; the string range is validated before use; glyphs are the 8×16 VGA
font; pixels outside the content are clipped.

### 3.5 Limits and ownership

| Limit | Value |
|---|---|
| Sessions | 1 active |
| Windows | 4 (`PRISM_MAX_WINDOWS`) |
| Window content | 64×48 .. 640×480 |
| Total window buffer pages | 1024 (4 MiB) |
| Title | 31 characters |
| Text per call | 128 bytes |

- Every window belongs to the process id that created it.
- Only the owner may destroy, fill or draw text into a window. Any caller may
  query metadata.
- Every user pointer and range is validated with `user_range_ok` /
  `user_ptr_ok` before the kernel reads or writes through it.
- Window buffers are allocated from the frame allocator and stay

  kernel-owned: clients never map them. Client pixels travel only through the
  validated fill/text calls.
- Session state is serialised by one ranked spinlock (`RANK_PRISM`, below the
  frame allocator's rank).

## 4. Supported and not claimed (v1)

Supported: one local session, explicit start/exit, four owned windows, opaque
fill, 8×16 text, metadata read-back, compositing with title bars and the mouse
pointer, non-blocking key delivery to the session owner, reaping on client or
owner death.

Not claimed in v1: a desktop shell, taskbar, menus, start button, login UI,
window move/resize, z-order changes, client input routing (mouse clicks or
keys delivered to non-owner windows), per-window input queues, damage
rectangles, alpha blending, multiple sessions, clipboard integration, file
dialogs, notifications, network display, or SMP stress qualification of Prism
state beyond the single lock. Burrows remains archived under
[Experiment/Burrows](../../Experiment/Burrows/README.md); the retired
desktop-only syscall slots (38, 57, 58, 59, 135–139) still return their
retired failure/cancelled results and are not part of Prism.

## 5. Conformance (as built)

| Case | Evidence |
|---|---|
| ABI handshake and no-session refusal | `prism_test`: `PRISM_ABI_OK`, invalid calls return `PRISM_ERR_NO_SESSION`/`PRISM_ERR_BAD_PARAM`/`PRISM_ERR_NOT_SUPPORTED`; `PRISM_SELFTEST_OK` |
| Explicit start and exit to HB Lair | runtime case runs `startprism`, waits for `[prism] up abi=1`, presses ESC, expects `[prism] exit` and the shell prompt/next command |
| Cross-process client ABI | background `prism_test --client` waits for the session, is refused destroying the host's window (`PRISM_ERR_NOT_OWNER`), creates/fills/texts its own window, reads metadata back, reports `PRISM_CLIENT_OK`, then observes `PRISM_CLIENT_DONE` after session stop |
| Composited output | a QEMU frame dump of the live session contains the desktop, border, title bar, host content, host text and client accent colours; the two windows are both present |
| Owner death | the Ctrl+C runtime case kills the host mid-session; the task-exit hook frees the windows, restores text mode, and the next HB Lair command runs |
| ABI drift | `make check-prism-abi` (with its own drift test in `tests/test_prism_abi.py`) |

Guest qualification is recorded for the x86 QEMU/KVM host in the development
evidence for 16.5; a host build alone is not guest evidence.
