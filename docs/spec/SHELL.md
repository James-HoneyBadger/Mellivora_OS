# Shell and user experience (normative)

**Scope:** HB Lair is the primary interface of Mellivora 16. The desktop
experiment was retired on December 15, 2026. This shell has 134 built-ins.
The desktop-specific original spec is preserved under Experiment/Burrows.

## 1. The user's model

Files, devices, shares, associations and settings are accessible via commands.
Programs may use the console or standalone framebuffer graphics. Task isolation,
session security and recovery must not depend on a desktop.

## 2. The shell namespace

```text
\                       the namespace root; not the same as a file system root
├── Desktop             the user's desktop directory
├── Documents, Downloads, Pictures, Music, Videos
├── Computer
│   ├── C:              a volume, a mount point
│   └── D:              another one, or a share
├── Network
│   ├── <machine>
│   │   └── <share>     a remote volume mounted as a location
├── Devices             audio endpoints, printers, USB devices (read-only)
├── Control Panel       settings pages, each backed by Sett keys (CONFIG.md)
└── Recycle Bin         deleted objects, restorable, per volume
```

| Rule | Contract |
|---|---|
| One parser | The shell and the file-system API resolve a path through the same code ([S8](README.md#decisions-this-set-records)) |
| Path forms | A namespace path (`\Computer\C:\Users\…`) and a legacy path (`C:\Users\…`, `/Users/…`); the legacy forms are aliases resolved by the same parser, so the shell and a POSIX-style program agree |
| Path arguments | A command that names an object takes a path, not just a bare name: the directory part is resolved by the same parser `cd` uses, the last component is the name acted on, and the command returns to where its user was. A virtual directory has no blocks behind it, so a command that would write into one says so instead |
| Long names | 32 767 code units, 255 per component ([ABI.md](ABI.md#8-text-and-names)) |
| Virtual folders | `Computer`, `Network`, `Devices`, `Control Panel` enumerate objects that are not files; an application asks the same "what is in here" question and gets the right answer for each |
| Recycle Bin | A delete to the bin is a move, not a copy; restore returns the object to its original path with its attributes; a delete that bypasses the bin says so |
| Properties | Inspect and edit the object metadata using shell commands |

## 3. Associations

A **type** is identified by an extension, a MIME-like content type or both; a
**handler** is a program with a command line template and a verb.

| Piece | Rule |
|---|---|
| Registration | Machine-wide under `\Registry\Machine\Software\Classes`, per-user override under the user's hive; the user's wins |
| Verbs | `open` (default), `edit`, `print`, `play`, `explore`, plus a type's own; the default verb is explicit, not "the first one" |
| Command line | A template with `%1` (the file) and `%*` (all arguments); the association substitutes, and the result is parsed by the shell's own splitter, so quoting is one implementation |
| Unknown type | "Open with" offers the programs that declared the type, plus a browse; the choice is stored per user |
| Change | Changing a default is a Sett transaction and takes effect for the next launch, not for the current session's already-running windows |
| Security | A low-integrity program cannot register itself as the handler for a high-integrity type ([SECURITY.md](SECURITY.md#4-integrity-and-mandatory-policy)) |

## 4. Clipboard and graphics

Retain the clipboard ABI and standalone framebuffer modes. HB Prism adds an
opt-in local windowing session launched only by `startprism`; see
[PRISM.md](PRISM.md). No desktop shell, drag-and-drop service, notification
queue or graphical file picker is required.

## 5. Windows and the desktop

The Burrows desktop is retired and preserved in Experiment/Burrows. HB Prism
is a separate, lightweight, explicitly launched local windowing session, not a
desktop shell; it is never auto-started and exits back to HB Lair.

## 6. Notifications

Program output is delivered to the console; the old desktop notification ABI
slot is reserved and returns unsupported.

## 7. Conformance

Qualify shell path parsing, user/session isolation, associations, program
execution, clipboard, graphics mode entry/exit and fault containment. The
desktop-only ABI slots must not start a desktop or allocate compositing surfaces.
HB Prism is qualified through its own ABI and lifecycle cases; entering Prism
requires `startprism`.

## 8. As built (the gap)

| Contract | Tree today |
|---|---|
| Shell namespace | File-system paths and a few virtual names; no `Computer`, `Network` or `Devices` view |
| Path arguments | `touch`, `mkdir`, `ls`/`dir` and `del` resolve `dir/name` (flags included) and restore the working directory; the interactive editors (`write`, `append`) still name a file only |
| Associations | `assoc` alone lists every registered type (user entries, then machine defaults); `assoc .EXT PROGRAM` stores a per-user handler; query checks the user hive then machine hive, `assoc .EXT delete` removes the user override, and `open FILE` launches the handler. Extension-only, single-token workflow; no Open With UI or command templates yet |
| Drag and drop | None |
| Clipboard | Text and bitmap, no format listener, no cross-session rule |
| Workspaces | Retired |
| HB Prism | Opt-in local windowing session via `startprism`; one 32-bpp session, four kernel-backed windows, fill/text/pointer, safe exit to HB Lair; no client input routing, move/resize or z-order yet (v1 foundation) |
| Notifications | Desktop queue retired |
| Themes | Named colour sets, working |
| Accessibility, DPI | None |

The compositor, surfaces, damage rectangles, workspaces, clipboard basics, file
dialogs, notification queue and basic extension associations are real and tested;
the namespace and data-object protocols are new in M6.
