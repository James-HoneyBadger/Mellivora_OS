;=======================================================================
; PATH SEARCH: Save and restore current directory state
; Used when searching PATH directories so we can temporarily cd
; into each path component without losing the user's cwd.
;=======================================================================

path_save_cwd:
        pushad
        ; Save scalar state
        mov eax, [current_dir_lba]
        mov [path_save_lba], eax
        mov eax, [current_dir_sects]
        mov [path_save_sects], eax
        mov eax, [dir_depth]
        mov [path_save_depth], eax
        ; Copy current_dir_name
        mov esi, current_dir_name
        mov edi, path_save_name
        call str_copy
        ; Copy dir_stack
        mov esi, dir_stack
        mov edi, path_save_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb
        popad
        ret

path_restore_cwd:
        pushad
        ; Restore scalar state
        mov eax, [path_save_lba]
        mov [current_dir_lba], eax
        mov eax, [path_save_sects]
        mov [current_dir_sects], eax
        mov eax, [path_save_depth]
        mov [dir_depth], eax
        ; Copy name back
        mov esi, path_save_name
        mov edi, current_dir_name
        call str_copy
        ; Copy dir_stack back
        mov esi, path_save_stack
        mov edi, dir_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb
        popad
        ret

; File-level CWD save/restore (separate from path_save_cwd)
; Used by hbfs_read_file for path resolution without conflicting
; with the PATH search in cmd_exec_program
file_save_cwd:
        pushad
        mov eax, [current_dir_lba]
        mov [file_save_lba], eax
        mov eax, [current_dir_sects]
        mov [file_save_sects], eax
        mov eax, [dir_depth]
        mov [file_save_depth], eax
        mov esi, current_dir_name
        mov edi, file_save_name
        call str_copy
        mov esi, dir_stack
        mov edi, file_save_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb
        popad
        ret

file_restore_cwd:
        pushad
        mov eax, [file_save_lba]
        mov [current_dir_lba], eax
        mov eax, [file_save_sects]
        mov [current_dir_sects], eax
        mov eax, [file_save_depth]
        mov [dir_depth], eax
        mov esi, file_save_name
        mov edi, current_dir_name
        call str_copy
        mov esi, file_save_stack
        mov edi, dir_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb
        popad
        ret

;=======================================================================
; UTILITY: String copy ESI -> EDI
;=======================================================================

str_copy:
        lodsb
        stosb
        cmp al, 0
        jne str_copy
        ret

;=======================================================================
; STRING DATA
;=======================================================================

banner_str:
        db COLOR_HEADER                                     ; color prefix byte
        db 0xC9                                             ; ╔
        times 78 db 0xCD                                   ; ══...══
        db 0xBB                                             ; ╗
        db 0xBA, "      Mellivora OS  v15.2.0          Honey Badger Operating System           ", " ", 0xBA
        db 0xCC                                             ; ╠
        times 78 db 0xCD                                   ; ══...══
        db 0xB9                                             ; ╣
        db 0xBA, " HBFS v3/4 ", 0xF9, "  210 syscalls  ", 0xF9, "  VFS Layer  ", 0xF9, "  Burrows GUI   ", 0xF9, "  Ring 3         ", " ", 0xBA
        db 0xC8                                             ; ╚
        times 78 db 0xCD                                   ; ══...══
        db 0xBC, 0                                        ; ╝\0

motd_str:
        db "  help <command>  |  burrows for the desktop  |  theme <name> for colours", 0x0A
        db "  Programs live in /bin, /games and /Burrows; 'dir /bin' lists them", 0x0A, 0

msg_boot_time:  db "  Boot complete in ", 0
msg_boot_suf:   db "s", 0x0A, 0

; Emitted on COM1 once the shell reaches its first prompt, so a headless QEMU
; run can be verified without a display. Consumed by tests/test_boot.sh — the
; string must match BOOT_MARKER in that script.
msg_boot_ok:    db "MELLIVORA_BOOT_OK", 0x0A, 0

version_text:
        db "Mellivora OS v15.2.0 - HBFS v3/v4, 210 Syscalls, VFS, Paging, Fork, IPv6", 0x0A
        db "  Kernel:        Mellivora (32-bit protected mode, ring 0/3)", 0x0A
        db "  Init System:   Ratel (hardware & subsystem initialization)", 0x0A
        db "  Shell:         HB Lair v15.0 (Honey Badger Lair)", 0x0A
        db "  Utilities:     HBU (Honey Badger Utilities)", 0x0A
        db "  Address Space: 4 GB flat memory model", 0x0A
        db "  Disk:          ATA PIO + Bus Master DMA + AHCI SATA, LBA48 (up to 128 PB)", 0x0A
        db "  Filesystem:    HBFS v3/v4 (Honey Badger File System)", 0x0A
        db "    Block size:  4096 bytes", 0x0A
        db "    Max files:   455 root / 224 per subdirectory", 0x0A
        db "    Max name:    252 characters", 0x0A
        db "    Multi-block: Files can span multiple blocks", 0x0A
        db "    Subdirs:     mkdir / cd / pwd", 0x0A
        db "    Permissions: Unix chmod/chown + UID/GID per file", 0x0A
        db "    Ext attrs:   xattr get/set (SYS_GETXATTR=141, SYS_SETXATTR=142)", 0x0A
        db "  VFS Layer:     procfs / devfs / tmpfs virtual filesystem mounts", 0x0A
        db "  Timer:         PIT at 100 Hz", 0x0A
        db "  Keyboard:      PS/2 with shift/ctrl support", 0x0A
        db "  Display:       VGA 80x25 text, 16 colors + VBE 640x480 framebuffer", 0x0A
        db "  Serial:        COM1 at 115200 baud (+ GDB remote stub)", 0x0A
        db "  Speaker:       PC speaker (beep)", 0x0A
        db "  Audio:         Sound Blaster 16 (ISA DMA) + AC'97 (PCI DMA)", 0x0A
        db "  PCI:           Bus enumeration (buses 0-7, 64-entry table)", 0x0A
        db "  VirtIO:        virtio-blk (block) + virtio-net (network)", 0x0A
        db "  Syscalls:      INT 0x80 (210 syscalls)", 0x0A
        db "  Desktop:       Burrows (VBE 1024x768, 32 bpp)", 0x0A
        db "  Compositor:    Surface IPC, multi-window desktop compositor", 0x0A
        db "  Scheduler:     Priority-based preemptive (128 tasks, 4 levels)", 0x0A
        db "  Signals:       POSIX-style (INT/KILL/TERM/TSTP/CONT/USR1/USR2)", 0x0A
        db "  Line Editor:   Tab completion, history, Ctrl+A/E/U/W/K/L/C", 0x0A
        db "  Programs:      Flat binary + ELF32 (ring 3)", 0x0A
        db "  Arguments:     Command-line args via SYS_GETARGS", 0x0A
        db "  Env vars:      set/unset with $VAR expansion (32 vars)", 0x0A
        db "  File I/O:      open/read/write/close/seek (fd)", 0x0A
        db "  IPC:           Pipes (8) + shared memory (4)", 0x0A
        db "  Networking:    TCP/IP (RTL8139, e1000, ARP, DHCP, DNS, IPv6)", 0x0A
        db "  Scripts:       Batch file execution", 0x0A
        db "  Security:      Raw disk access denied to ring 3", 0x0A, 0

shell_prompt_pre:  db "Lair:", 0
shell_announced:   db 0
msg_shell_ready:   db "SHELL_READY", 10, 0
shell_prompt_post: db "> ", 0
default_path:      db "PATH=/bin:/games:/Burrows", 0
path_env_name:     db "PATH", 0

; Command strings
cmd_help_str:   db "help", 0
cmd_ver_str:    db "ver", 0
cmd_acpi_str:   db "acpi", 0
cmd_bootlog_str: db "bootlog", 0
cmd_chronicle_str: db "chronicle", 0
cmd_drivers_str: db "drivers", 0
cmd_smpstress_str: db "smpstress", 0
cmd_volumes_str: db "volumes", 0
cmd_quota_str: db "quota", 0

msg_smpstress_head:   db 0x0A, "Mixed load across every processor", 0x0A, 0
msg_smpstress_aps:    db "  application processors online: ", 0
msg_smpstress_jobs:   db "   jobs queued: ", 0
msg_smpstress_result: db "  queued ", 0
msg_smpstress_done:   db " jobs, finished: ", 0
msg_smpstress_cpu:    db "  cpu", 0
msg_smpstress_ran:    db " ran ", 0
msg_smpstress_errors: db "  allocation errors: ", 0
msg_smpstress_frames: db "   frames churned: ", 0
msg_smp_stress_ok:    db "  SMP_STRESS_OK", 0x0A, 0
msg_smp_serial:        db "SMP_STRESS queued=", 0
msg_smp_serial_errors: db " errors=", 0
msg_smp_serial_jobs:   db " jobs=", 0
msg_smp_serial_ok:     db " SMP_STRESS_OK", 10, 0
msg_smp_serial_bad:    db " SMP_STRESS_FAIL", 10, 0
msg_smp_stress_bad:   db "  SMP_STRESS_FAIL", 0x0A, 0
cmd_locks_str:  db "locks", 0
cmd_objects_str: db "objects", 0
cmd_handles_str: db "handles", 0
cmd_cmod_str:   db "cmod", 0
cmd_fpu_str:    db "fpu", 0
cmd_clear_str:  db "clear", 0
cmd_dir_str:    db "dir", 0
cmd_ls_str:     db "ls", 0
cmd_del_str:    db "del", 0
cmd_rm_str:     db "rm", 0
cmd_format_str: db "format", 0
cmd_cat_str:    db "cat", 0
cmd_write_str:  db "write", 0
cmd_hex_str:    db "hex", 0
cmd_mem_str:    db "mem", 0
cmd_time_str:   db "time", 0
cmd_net_str:    db "net", 0
cmd_disk_str:   db "disk", 0
cmd_run_str:    db "run", 0
cmd_enter_str:  db "enter", 0
cmd_copy_str:   db "copy", 0
cmd_ren_str:    db "ren", 0
cmd_stream_str: db "stream", 0
cmd_compact_str: db "compact", 0
cmd_label_str: db "label", 0
cmd_snapshot_str: db "snapshot", 0
cmd_eject_str: db "eject", 0
cmd_expand_str: db "expand", 0
cmd_mv_str:     db "mv", 0
cmd_move_str:   db "move", 0
cmd_df_str:     db "df", 0
cmd_more_str:   db "more", 0
cmd_echo_str:   db "echo", 0
cmd_wc_str:     db "wc", 0
cmd_find_str:   db "find", 0
cmd_append_str: db "append", 0
cmd_date_str:   db "date", 0
cmd_beep_str:   db "beep", 0
cmd_batch_str:  db "batch", 0
cmd_mkdir_str:  db "mkdir", 0
cmd_cd_str:     db "cd", 0
cmd_pwd_str:    db "pwd", 0
cmd_pushd_str:  db "pushd", 0
cmd_popd_str:   db "popd", 0
cmd_dirs_str:   db "dirs", 0
cmd_touch_str:  db "touch", 0
cmd_set_str:    db "set", 0
cmd_sett_str:   db "sett", 0
cmd_unset_str:  db "unset", 0
cmd_shutdown_str: db "shutdown", 0
cmd_reboot_str: db "reboot", 0
cmd_install_str: db "install", 0
auto_install_cmd: db "install", 0
auto_diag_cmd:    db "sysinfo", 0
cmd_cls_str:    db "cls", 0
cmd_head_str:   db "head", 0
cmd_tail_str:   db "tail", 0
cmd_type_str:   db "type", 0
cmd_diff_str:   db "diff", 0
cmd_uniq_str:   db "uniq", 0
cmd_rev_str:    db "rev", 0
cmd_tac_str:    db "tac", 0
cmd_alias_str:  db "alias", 0
cmd_history_str: db "history", 0
cmd_which_str:  db "which", 0
cmd_sleep_str:  db "sleep", 0
cmd_watch_str:  db "watch", 0
cmd_color_str:  db "color", 0
cmd_size_str:   db "size", 0
cmd_strings_str: db "strings", 0
cmd_mouse_str:  db "mouse", 0
cmd_gui_str:    db "burrows", 0
cmd_logonui_str: db "logonui", 0
cmd_props_str:  db "props", 0
cmd_gfx_str:    db "gfx", 0
cmd_ping_str:   db "ping", 0
cmd_ifconfig_str: db "ifconfig", 0
cmd_ssh_str:    db "ssh", 0
cmd_dhcp_str:   db "dhcp", 0
cmd_arp_str:    db "arp", 0
cmd_scrsaver_str: db "scrsaver", 0
cmd_whoami_str: db "whoami", 0
cmd_sc_str:     db "sc", 0
cmd_account_str: db "account", 0
cmd_profile_str: db "profile", 0
cmd_logon_str:  db "logon", 0
cmd_logoff_str: db "logoff", 0
cmd_sessions_str: db "sessions", 0
cmd_lock_str:   db "lock", 0
cmd_unlock_str: db "unlock", 0
cmd_switch_str: db "switch", 0
cmd_assoc_str:   db "assoc", 0
cmd_open_str:    db "open", 0
msg_logonui_active: db "logonui: log off before starting a new session", 0x0A, 0
msg_props_usage: db "Usage: props <filename>", 0x0A, 0
msg_props_no_vbe: db "props: VBE not available", 0x0A, 0
assoc_user_prefix: db "\Registry\User\", 0
assoc_machine_prefix: db "\Registry\Machine\Software\Classes\", 0
assoc_classes_suffix: db "\Software\Classes\", 0
assoc_open_value: db "Open", 0
assoc_delete_word: db "delete", 0
assoc_opened_serial: db "[assoc] opened handler", 13, 10, 0
assoc_set_serial: db "[assoc] per-user association saved", 13, 10, 0
assoc_delete_serial: db "[assoc] per-user association removed", 13, 10, 0
assoc_query_serial: db "[assoc] association queried", 13, 10, 0
assoc_ext_buf: times 18 db 0
assoc_file_buf: times 128 db 0
assoc_handler_buf: times 64 db 0
assoc_user_key_buf: times 160 db 0
assoc_machine_key_buf: times 96 db 0
assoc_command_buf: times 256 db 0
assoc_arg_buf: times 24 db 0
assoc_build_ptr: dd 0
assoc_open_pending: db 0
assoc_valid_ext_msg: db "assoc: extension must start with a dot and contain only letters, digits, dot, _ or -", 0x0A, 0
assoc_need_session_msg: db "assoc: sign in before setting a per-user association", 0x0A, 0
assoc_usage_msg: db "Usage: assoc [.EXT [PROGRAM|delete]] | open FILE", 0x0A, 0
assoc_missing_msg: db "assoc: no handler is registered for that file type", 0x0A, 0
assoc_bad_handler_msg: db "assoc: handler names may contain only letters, digits, dot, _ or -", 0x0A, 0
assoc_store_fail_msg: db "assoc: could not persist the association", 0x0A, 0
assoc_not_found_msg: db "open: associated program could not be started", 0x0A, 0
assoc_open_no_ext_msg: db "open: the file name has no usable extension", 0x0A, 0
assoc_long_ext_msg: db "assoc: the extension is longer than 17 characters", 0x0A, 0
assoc_long_handler_msg: db "assoc: the handler name is longer than 63 characters", 0x0A, 0
assoc_long_path_msg: db "open: the path is longer than 127 characters", 0x0A, 0
assoc_list_header: db "  Extension   Handler         Scope", 0x0A, 0
assoc_indent:      db "  ", 0
assoc_scope_user:    db "(user)", 0
assoc_scope_machine: db "(machine)", 0
assoc_none_msg:    db "assoc: no file types are registered. Try: assoc .txt edit", 0x0A, 0
assoc_list_serial: db "[assoc] associations listed", 13, 10, 0
assoc_list_name:   times 24 db 0
assoc_list_key_buf: times 200 db 0
assoc_list_count:  dd 0
assoc_saved_msg: db "assoc: saved ", 0
assoc_removed_msg: db "assoc: removed ", 0
assoc_query_msg: db "assoc: ", 0
assoc_opens_msg: db " opens with ", 0
cmd_tasks_str:  db "tasks", 0
cmd_stat_str:   db "stat", 0
cmd_fsck_str:   db "fsck", 0
cmd_ln_str:     db "ln", 0
cmd_chmod_str:  db "chmod", 0
cmd_acl_str:    db "acl", 0
cmd_repair_str: db "repair", 0
cmd_chown_str:  db "chown", 0
; v4.0 commands
cmd_jobs_str:   db "jobs", 0
cmd_kill_str:   db "kill", 0
cmd_ps_str:     db "ps", 0
cmd_bg_str:     db "bg", 0
cmd_fg_str:     db "fg", 0
cmd_nice_str:   db "nice", 0
cmd_export_str: db "export", 0
cmd_source_str: db "source", 0
cmd_printf_str: db "printf", 0
cmd_print_str:       db "print", 0
cmd_printq_str:      db "printq", 0
cmd_printcancel_str: db "printcancel", 0
cmd_printflush_str:  db "printflush", 0
cmd_read_str:   db "read", 0
cmd_exit_str:   db "exit", 0
cmd_shift_str:  db "shift", 0
cmd_dotcmd_str: db ".", 0

; Phase 1 scripting command strings
cmd_if_str:           db "if", 0
cmd_while_str:        db "while", 0
cmd_for_str:          db "for", 0
cmd_test_str:         db "test", 0
cmd_lbracket_str:     db "[", 0
cmd_function_def_str: db "function", 0
cmd_break_str:        db "break", 0
cmd_continue_str:     db "continue", 0
cmd_return_str:       db "return", 0
cmd_case_str:         db "case", 0

; v4.0 process/signal messages
msg_no_jobs:    db "  No background jobs.", 0x0A, 0
msg_job_hdr:    db "  PID  STATE     PRIO   NAME", 0x0A, 0
msg_running:    db "RUNNING  ", 0
msg_ready:      db "READY    ", 0
msg_blocked:    db "BLOCKED  ", 0
msg_stopped:    db "STOPPED  ", 0
msg_free:       db "FREE     ", 0
msg_prio_high:  db "HIGH  ", 0
msg_prio_norm:  db "NORM  ", 0
msg_prio_low:   db "LOW   ", 0
msg_prio_idle:  db "IDLE  ", 0
msg_kill_ok:    db "  Killed.", 0x0A, 0
msg_kill_fail:  db "  kill: no such process", 0x0A, 0
msg_kill_usage: db "  Usage: kill <pid> [signal]", 0x0A, 0
msg_nice_usage: db "  Usage: nice <priority> <command>", 0x0A
                db "    0=HIGH 1=NORMAL 2=LOW 3=IDLE", 0x0A, 0
msg_export_usage: db "  Usage: export NAME=VALUE", 0x0A, 0

; Default task name
default_task_name: db "user", 0

; Screensaver strings
msg_scrsaver_set:  db "  Screensaver mode set to: ", 0
msg_scrsaver_cur:  db "  Current screensaver mode: ", 0
msg_scrsaver_help: db "  Usage: scrsaver [0-4]", 0x0A
                   db "    0 = Starfield   1 = Matrix", 0x0A
                   db "    2 = Pipes       3 = Bouncing logo", 0x0A
                   db "    4 = Plasma", 0x0A, 0

scr_mode_names:
        dd scr_mode_0
        dd scr_mode_1
        dd scr_mode_2
        dd scr_mode_3
        dd scr_mode_4
scr_mode_0: db "Starfield", 0
scr_mode_1: db "Matrix", 0
scr_mode_2: db "Pipes", 0
scr_mode_3: db "Bouncing logo", 0
scr_mode_4: db "Plasma", 0


; Messages
msg_exception:  db "*** CPU EXCEPTION ***", 0x0A, 0
msg_exc_eip:    db "  EIP: 0x", 0
msg_exc_err:    db "  Error code: 0x", 0
msg_exc_regs:   db "  Registers:", 0x0A, 0
msg_exc_eax:    db "  EAX=0x", 0
msg_exc_ebx:    db "  EBX=0x", 0
msg_exc_ecx:    db "  ECX=0x", 0
msg_exc_edx:    db "  EDX=0x", 0
msg_exc_esi:    db "  ESI=0x", 0
msg_exc_edi:    db "  EDI=0x", 0
msg_exc_ebp:    db "  EBP=0x", 0
msg_exc_esp:    db "  ESP=0x", 0
msg_pf:         db "*** PAGE FAULT ***", 0x0A, 0
msg_pf_addr:    db "  Address: 0x", 0
msg_pf_eip:     db "  EIP: 0x", 0
msg_pf_err:     db "  Error: 0x", 0
msg_pf_cause:   db "  Cause: ", 0
msg_pf_not_present: db "[not present] ", 0
msg_pf_protection:  db "[protection] ", 0
msg_pf_read:    db "[read] ", 0
msg_pf_write_acc: db "[write] ", 0
msg_pf_supervisor: db "[supervisor]", 0
msg_pf_usermode: db "[user]", 0
msg_mouse_hdr:  db "PS/2 Mouse status:", 0x0A, 0
msg_mouse_pos:  db "  Position: ", 0
msg_mouse_btn:  db "  Buttons:  ", 0
msg_mouse_left: db "LEFT ", 0
msg_mouse_right: db "RIGHT ", 0
msg_mouse_mid:  db "MIDDLE ", 0
msg_mouse_none: db "none", 0
msg_mouse_absent: db "PS/2 mouse not detected.", 0x0A, 0
msg_vbe_no:     db "VBE/BGA graphics adapter not found.", 0x0A, 0
msg_ata_ok:     db "  ATA disk:      ", 0
msg_ata_none:   db "  ATA disk:      not detected", 0x0A, 0
msg_ata_pri:    db "  IDE primary ", 0
msg_ata_sec:    db "  IDE secondary ", 0
msg_ata_master: db "master: ", 0
msg_ata_slave:  db "slave: ", 0
msg_ata_type_ata:    db "ATA disk", 0
msg_ata_type_atapi:  db "ATAPI (CD-ROM)", 0
msg_ata_type_unknown: db "unknown device", 0
msg_ata_dev_none:   db "not present", 0x0A, 0
msg_ata_comma:  db ", ", 0
msg_ata_big:    db "> 2 TiB", 0
msg_ata_ambiguous: db "  ATA: several disks hold a filesystem; none selected (ambiguous boot device)", 0x0A, 0
msg_ata_slots_ser: db "ATA_SLOTS ", 0
msg_ata_sel_ser:   db "ATA_SELECT dev=", 0
msg_ata_amb_ser:   db "ATA_AMBIGUOUS", 0x0A, 0
msg_ata_none_ser:  db "ATA_NONE", 0x0A, 0
msg_live_root_ser: db "LIVE_ROOT sectors=", 0
msg_live_small:    db "LIVE: RAM root too small to format", 0x0A, 0
msg_live_fail:     db "LIVE: root setup failed", 0x0A, 0
msg_live_stop:     db "LIVE: boot stopped. Restart and verify installation media.", 0x0A, 0
msg_live_crc:      db "LIVE: archive checksum failed", 0x0A, 0
msg_live_bad:      db "LIVE: archive is corrupt or truncated", 0x0A, 0
msg_live_ok:       db "LIVE: root populated from archive", 0x0A, 0
msg_live_boot:     db "LIVE_BOOT", 0x0A, 0
msg_inst_welcome:  db 0x0A, "  Mellivora OS native installer", 0x0A
                   db "  This installs the OS onto a real hard disk, file by file.", 0x0A, 0x0A, 0
msg_inst_welcome_ser: db "INSTALL_START", 0x0A, 0
msg_inst_no_disk:  db "INSTALL: no supported disks found", 0x0A, 0
msg_inst_targets_hdr: db "  Supported disks:", 0x0A, 0
msg_inst_targets_ser: db "INSTALL_TARGETS ", 0
msg_inst_dev_ser:  db "INSTALL_DEV ", 0
msg_inst_dash:     db " - ", 0
msg_inst_mib:      db " MiB", 0
msg_inst_prompt:   db "Step 1/2 - Enter disk number (or cancel): ", 0
msg_inst_selected: db "Selected disk:", 0x0A, 0
msg_inst_empty_confirm: db "No confirmation entered. Type the model or cancel.", 0x0A, 0
msg_inst_bad_number: db "No such target.", 0x0A, 0
msg_inst_cancel_word: db "cancel", 0
msg_inst_cancel:   db "INSTALL: cancelled; no disk changes made.", 0x0A, 0
msg_inst_confirm:  db "Step 2/2 - ERASE selected disk? Type its model (or cancel): ", 0
msg_inst_confirm_ser: db "INSTALL_CONFIRM", 0x0A, 0
msg_inst_mismatch: db "Model does not match - cancelled.", 0x0A, 0
msg_inst_start:    db "INSTALL_BEGIN", 0x0A, 0
msg_inst_kern_size: db "INSTALL_KERNEL_SIZE ", 0
msg_inst_ok:       db 0x0A, "  Installation complete.", 0x0A, 0
msg_inst_complete: db "  Installation complete. Remove the installation media and press Enter to restart.", 0x0A, 0
msg_inst_fail:     db 0x0A, "  Installation failed; do not boot the target until a successful install.", 0x0A, 0
msg_inst_small:    db "INSTALL_FAIL: disk too small", 0x0A, 0
msg_inst_oversize: db "INSTALL_NOTE: disk larger than 2048 MiB; surplus left unallocated", 0x0A, 0
msg_inst_denied:   db "INSTALL_FAIL: unsupported device", 0x0A, 0
msg_inst_format_fail: db "INSTALL_FAIL: filesystem format", 0x0A, 0
msg_inst_boot_fail:   db "INSTALL_FAIL: boot component write", 0x0A, 0
msg_inst_populate_fail: db "INSTALL_FAIL: file installation", 0x0A, 0
msg_inst_verify_fail:  db "INSTALL_FAIL: verification", 0x0A, 0
msg_inst_boot_file:    db "INSTALL_FAIL: boot component missing from archive", 0x0A, 0
msg_inst_kern_mismatch: db "INSTALL_FAIL: archive kernel differs from the running one", 0x0A, 0
msg_inst_verified:     db "INSTALL_VERIFIED", 0x0A, 0
msg_inst_vf_magic:     db "INSTALL_VF: boot sector magic", 0x0A, 0
msg_inst_vf_stage1:    db "INSTALL_VF: stage1 round-trip", 0x0A, 0
msg_inst_vf_kernel:    db "INSTALL_VF: kernel round-trip", 0x0A, 0
msg_inst_vf_fs:        db "INSTALL_VF: filesystem superblock", 0x0A, 0
msg_shutdown_bar: db "===========================================================", 0x0A, 0
msg_shutdown:   db "  Shutting down Mellivora OS...", 0x0A, 0
msg_halt:       db "  System halted. You may power off now.", 0x0A, 0
msg_shutdown_sync: db "  Syncing filesystem...", 0x0A, 0
msg_shutdown_sync_failed: db "  WARNING: the sync reported an error; data may be lost", 0x0A, 0
msg_shutdown_done: db "  Filesystem synced. Powering off...", 0x0A, 0
msg_reboot:     db "  Rebooting Mellivora OS...", 0x0A, 0
msg_mb:         db " MB", 0x0A, 0
msg_cpu:        db "  CPU:           ", 0
msg_cpu_unknown: db "(unknown)", 0
msg_cpu_details: db " (family ", 0
msg_cpu_model:  db " model ", 0
msg_cpu_close:  db "), SSE2", 0x0A, 0
msg_mem_detect: db "  RAM:           ", 0
msg_mem_total:  db "  Total memory:  ", 0
msg_mem_header: db "=== Memory Information ===", 0x0A, 0
msg_free_pages: db "  Free pages:    ", 0
msg_pages_suffix: db " (4KB each)", 0x0A, 0
msg_free_mem:   db "  Free memory:   ", 0
msg_tick_count: db "  Timer ticks:   ", 0
msg_df_header:  db "=== HBFS Filesystem Usage ===", 0x0A, 0
msg_df_total:   db "  Total blocks:  ", 0
msg_df_used:    db "  Used blocks:   ", 0
msg_df_free:    db "  Free blocks:   ", 0
msg_df_avail:   db "  Free space:    ", 0
msg_df_blocks:  db " (4KB each)", 0x0A, 0
msg_df_kb:      db " KB", 0x0A, 0
msg_df_files:   db "  Files:         ", 0
msg_df_in:      db " in ", 0
msg_df_dirs:    db " directories", 0x0A, 0
msg_more_prompt: db "-- MORE -- (Space/Enter=next, q/ESC=quit)", 0
msg_more_erase: db "                                          ", 0
msg_more_usage: db "Usage: more [FILE]  (or pipe: cmd | more)", 0x0A, 0
msg_disk_header: db "=== Disk Information ===", 0x0A, 0
msg_disk_sectors: db "  Total sectors: ", 0
msg_disk_size:  db "  Disk size:     ", 0
msg_usb_disk_line: db "  USB stick:     ", 0
msg_usb_disk_blocks: db " blocks of ", 0
msg_usb_disk_bytes: db " bytes", 0x0A, 0
msg_usb_disk_block0: db "  Block 0:       ", 0
msg_usb_disk_read_err: db "  Block 0:       read failed", 0x0A, 0
msg_hbfs_found:  db "  Filesystem:    HBFS detected", 0x0A, 0
msg_hbfs_formatted: db "  Filesystem formatted.", 0x0A, 0
msg_hbfs_nodisk: db "  Filesystem:    No disk available", 0x0A, 0
; A volume that cannot be verified is refused, never reformatted: a bad read
; can be a cable or a controller, and the data behind it is still the user's.
msg_hbfs_read_err:   db "  Filesystem:    Superblock unreadable; not mounted", 0x0A, 0
msg_hbfs_no_format:  db "  Filesystem:    No HBFS volume; not mounted (run 'format')", 0x0A, 0
msg_hbfs_bad_version: db "  Filesystem:    Unsupported HBFS version; not mounted", 0x0A, 0
msg_hbfs_bad_layout: db "  Filesystem:    Unsupported HBFS layout; not mounted", 0x0A, 0
msg_hbfs_snap_err:      db "  Filesystem:    Snapshot record unreadable; not mounted", 0x0A, 0
msg_hbfs_bad_features: db "  Filesystem:    Unsupported HBFS features; not mounted", 0x0A, 0
msg_hbfs_root_err:   db "  Filesystem:    Root directory unreadable; not mounted", 0x0A, 0
msg_hbfs_format_err: db "  Filesystem:    Format failed; not mounted", 0x0A, 0
msg_hbfs_v4_ro:      db "  Filesystem:    HBFS v4 detected (read-only)", 0x0A, 0
msg_hbfs_v4_rw:      db "  Filesystem:    HBFS v4 detected (journalled)", 0x0A, 0
msg_hbfs_quota:      db "HBFS: quota refused a write", 10, 0
msg_hbfs_bad_checksum: db "  Filesystem:    Metadata checksum failed; not mounted", 0x0A, 0
msg_hbfs_v4_journal: db "  Filesystem:    HBFS v4 journal needs recovery; not mounted", 0x0A, 0
msg_hbfs_dir_crc_err: db "HBFS: directory checksum failed", 0x0A, 0
msg_hbfs_dir_read_err:  db "HBFS: directory read failed", 0x0A, 0
msg_hbfs_dir_write_err: db "HBFS: directory write failed", 0x0A, 0
msg_hbfs_bitmap_err:    db "HBFS: bitmap read failed", 0x0A, 0

; Alternate streams: initialized data, so it must live below bss_start.
stream_verb_list:   db "list", 0
stream_verb_read:   db "read", 0
stream_verb_write:  db "write", 0
stream_verb_delete: db "delete", 0
stream_verb_del:    db "del", 0
msg_stream_usage1:  db "usage: stream list FILE", 0x0A, 0
msg_stream_usage2:  db "       stream read|delete FILE NAME", 0x0A
                    db "       stream write FILE NAME TEXT", 0x0A, 0
msg_stream_wrote:   db "stream: wrote ", 0
msg_stream_deleted: db "stream: deleted ", 0
msg_stream_none:    db "stream: no streams on ", 0
msg_stream_no_base: db "stream: no such file", 0x0A, 0
msg_stream_no_stream: db "stream: no such stream", 0x0A, 0
msg_stream_size:    db "  ", 0
msg_stream_bytes:   db " bytes", 0x0A, 0
msg_ata_read_err:       db "ATA: read failed after retries", 0x0A, 0
msg_ata_zero:           db "ata: a write of no sectors was a no-op", 0x0A, 0
msg_ata_write_err:      db "ATA: write failed after retries", 0x0A, 0
dir_header:     db "Type       Size  Modified         Name", 0x0A, 0
dir_separator:  db "----- --------- ---------------- ----------------", 0x0A, 0
type_text:      db "text ", 0
type_batch:     db "batch", 0
type_exec:      db "exec ", 0
type_dir:       db "dir  ", 0
type_link:      db "link ", 0
msg_dir_count:  db "  ", 0
msg_dir_files:  db " file(s)", 0x0A, 0
msg_not_found:  db "File not found", 0x0A, 0
msg_no_prev_dir: db "cd: no previous directory", 0x0A, 0
msg_pushd_full: db "pushd: directory stack full", 0x0A, 0
msg_popd_empty: db "popd: directory stack empty", 0x0A, 0
msg_deleted:    db "Deleted.", 0x0A, 0
msg_saved:      db "Saved.", 0x0A, 0
msg_copied:     db "Copied.", 0x0A, 0
msg_renamed:    db "Renamed.", 0x0A, 0
msg_copy_usage: db "Usage: copy SRC DEST", 0x0A, 0
msg_ren_usage:  db "Usage: ren|mv OLD NEW", 0x0A, 0
msg_ren_taken:  db "A file with that name already exists.", 0x0A, 0
msg_ren_failed: db "Rename failed.", 0x0A, 0
msg_ren_streams: db "A wildcard rename cannot move streams; rename that file by name.", 0x0A, 0
msg_wild_needs_star: db "For multiple wildcard matches, destination must include '*'.", 0x0A, 0
msg_write_prompt: db "Type content (empty line to end):", 0x0A, 0
msg_write_err:  db "Write error!", 0x0A, 0
msg_bg_launched: db "[bg] PID ", 0
msg_bg_stopped: db 0x0A, "[bg] Stopped PID ", 0
msg_bg_noproc:  db "Ctrl+Z: no background task to stop.", 0x0A, 0
msg_bg_nomem:    db "bg: out of memory for background task", 0x0A, 0
msg_prog_too_big: db "Program too large to load (1 MB max).", 0x0A, 0
; v5.0: Ctrl+R reverse history search messages
msg_ctrl_r_prompt: db 0x0D, "(reverse-i-search)`", 0
msg_ctrl_r_sep:    db "': ", 0
msg_ctrl_r_fail:   db 0x0D, "(failed reverse-i-search)`", 0
msg_redir_syntax: db "Redirection syntax error.", 0x0A, 0
msg_redir_in_err: db "Redirection input file error.", 0x0A, 0
msg_redir_too_big: db "Redirection file too large.", 0x0A, 0
msg_touch_usage: db "Usage: touch <filename>", 0x0A, 0
msg_head_usage: db "Usage: head [N] <filename>", 0x0A, 0
msg_tail_usage: db "Usage: tail [N] <filename>", 0x0A, 0
msg_format_confirm: db "Format will erase all data. Continue? (y/N) ", 0
msg_cancelled:  db "Cancelled.", 0x0A, 0
msg_uptime:     db "Uptime: ", 0
msg_seconds:    db " seconds", 0x0A, 0
msg_elapsed:    db 0x0A, "real ", 0
msg_dot:        db ".", 0
msg_s_nl:       db "s", 0x0A, 0
msg_serial_info: db "  Serial:        COM1 @ 115200 baud", 0x0A, 0

; (Networking strings moved to net.inc)
msg_exec:       db "Executing...", 0x0A, 0
msg_exec_done:  db "Program exited.", 0x0A, 0
msg_ctrl_c:     db "^C", 0x0A, 0
msg_batch_prefix: db "> ", 0
msg_batch_nested: db "Error: nested batch execution not supported", 0x0A, 0
msg_batch_label_nf: db "Batch: label not found: ", 0
msg_if_el_kw:       db "errorlevel ", 0
msg_dir_created: db "Directory created.", 0x0A, 0
msg_no_such_dir: db "No such dir", 0x0A, 0
msg_path_virtual: db "Virtual dirs are read-only", 0x0A, 0
acl_verb_show:  db "show", 0
acl_verb_set:   db "set", 0
msg_acl_equals: db "=", 0
msg_acl_none:   db "No ACL", 0x0A, 0
msg_acl_set:    db "ACE set.", 0x0A, 0
msg_acl_bad_perm: db "Perm must be 0-7", 0x0A, 0
msg_acl_bad_spec: db "ACE must be u<id>|g<id>|mask|other", 0x0A, 0
msg_acl_usage:  db "acl show <f> | acl set <f> u<id>|g<id>|mask|other <0-7>", 0x0A, 0
msg_already_exists: db "Already exists.", 0x0A, 0
msg_env_set:    db "", 0
msg_del_prefix: db "  deleted: ", 0
msg_copy_prefix: db "  ", 0
msg_copy_arrow: db " -> ", 0
msg_diff_header1: db "--- ", 0
msg_diff_header2: db "+++ ", 0
msg_diff_line:  db "@@ line ", 0
msg_diff_same:  db "Files are identical.", 0x0A, 0
msg_builtin:    db " is a shell built-in command", 0x0A, 0
msg_external:   db " (external)", 0x0A, 0
msg_not_found_w: db ": not found", 0x0A, 0
msg_is_str:     db " is ", 0
msg_alias_set:  db "Alias set.", 0x0A, 0
msg_size_bytes: db " bytes, ", 0
msg_size_blocks: db " blocks, type: ", 0
msg_type_text:  db "text", 0x0A, 0
msg_type_dir:   db "directory", 0x0A, 0
msg_type_exec:  db "executable", 0x0A, 0
msg_type_batch: db "batch script", 0x0A, 0
msg_type_unknown: db "unknown", 0x0A, 0
msg_sleeping:   db "Sleeping ", 0
msg_sleep_sec:  db " seconds...", 0x0A, 0
msg_color_set:  db "Color set.", 0x0A, 0
msg_color_usage: db "Usage: color FG [BG] (hex 0-F)", 0x0A, 0
msg_date_set:   db "Date/time updated: ", 0
msg_date_usage: db "Usage: date [YYYY-MM-DD] [HH:MM[:SS]]", 0x0A, 0
msg_alias_usage: db "Usage: alias NAME COMMAND", 0x0A, 0
msg_no_aliases: db "No aliases defined.", 0x0A, 0
msg_need_filename: db "Error: filename required", 0x0A, 0
msg_need_2files: db "Usage: diff FILE1 FILE2", 0x0A, 0
msg_file_not_found: db "File not found", 0x0A, 0
msg_no_history: db "No command history.", 0x0A, 0
msg_bad_hist: db "!: event not found", 0x0A, 0
msg_table_full: db "Alias table full.", 0x0A, 0
msg_file_colon: db ": ", 0
msg_sleep_usage: db "Usage: sleep SECONDS", 0x0A, 0
msg_watch_hdr:  db "--- watch: ", 0
msg_watch_sep:  db "----------------------------------------", 0x0A, 0
msg_watch_usage: db "Usage: watch N command", 0x0A, 0

;=======================================================================
; SCANCODE TRANSLATION TABLES
;=======================================================================

; US keyboard scancode -> ASCII (unshifted)
scancode_table:
        ;       0     1     2     3     4     5     6     7
        db   0,  27, '1', '2', '3', '4', '5', '6'     ; 0x00-0x07
        db '7', '8', '9', '0', '-', '=',0x08,0x09     ; 0x08-0x0F (BS, TAB)
        db 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i'    ; 0x10-0x17
        db 'o', 'p', '[', ']',0x0D,  0,  'a', 's'     ; 0x18-0x1F (Enter, LCtrl)
        db 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';'    ; 0x20-0x27
        db  39, '`',  0, '\', 'z', 'x', 'c', 'v'      ; 0x28-0x2F (', `, LShift, \)
        db 'b', 'n', 'm', ',', '.', '/',  0,  '*'     ; 0x30-0x37 (RShift, KP*)
        db   0, ' ',  0,0x84,0x85,0x86,0x87,0x88      ; 0x38-0x3F (LAlt, Space, Caps, F1-F5)
        db 0x89,0x8A,0x8B,0x8C,0x8D,  0,   0,  '7'    ; 0x40-0x47 (F6-F10, NumLock, ScrLock, KP7)
        db 0x80,'9', '-',0x82,'5',0x83,'+', '1'        ; 0x48-0x4F (Up,KP9,-,Left,KP5,Right,+,KP1)
        db 0x81,'3', '0', '.',  0,   0,   0,   0       ; 0x50-0x57 (Down,KP3,KP0,KP.)
        times 128 - ($ - scancode_table) db 0

; USB HID boot-keyboard usage (0x00-0x65) -> PS/2 set-1 scancode. Zero means
; "not mapped" (reserved codes, the keypad, and the extended navigation keys,
; which the USB poller handles explicitly). The values feed the same path the
; PS/2 keyboard uses, so shift, ctrl and alt fall out of scancode_table for
; free.
hid_scancode_table:
        ;      0     1     2     3     4     5     6     7
        db   0,   0,   0,   0,0x1E,0x30,0x2E,0x20      ; 0x00-0x07 (a b c d)
        db 0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26     ; 0x08-0x0F (e..l)
        db 0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14     ; 0x10-0x17 (m..t)
        db 0x16,0x2F,0x11,0x2D,0x15,0x2C,0x02,0x03     ; 0x18-0x1F (u..z,1,2)
        db 0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B     ; 0x20-0x27 (3..0)
        db 0x1C,0x01,0x0E,0x0F,0x39,0x0C,0x0D,0x1A     ; 0x28-0x2F (Enter..[)
        db 0x1B,0x2B,  0,0x27,0x28,0x29,0x33,0x34      ; 0x30-0x37 (] \;')
        db 0x35,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F,0x40     ; 0x38-0x3F (/ Caps F1..F6)
        db 0x41,0x42,0x43,0x44,0x57,0x58,  0,0x46      ; 0x40-0x47 (F7..F12, ScrLk)
        db   0,  0,  0,  0,  0,  0,  0,  0              ; 0x48-0x4F (Pause..Right)
        db   0,  0,  0,0x45,  0,  0,  0,  0             ; 0x50-0x57 (Left..KP+)
        db   0,  0,  0,  0,  0,  0,  0,  0              ; 0x58-0x5F (KP Enter..KP7)
        db   0,  0,  0,  0,  0,  0                     ; 0x60-0x65 (KP8..App)


; Shifted ASCII table (indexed by ASCII value of unshifted char, offset by 0x20)
shift_table:
        db ' ', '!', '"', '#', '$', '%', '&', '"'      ; 0x20-0x27
        db '(', ')', '*', '+', '<', '_', '>', '?'      ; 0x28-0x2F
        db ')', '!', '@', '#', '$', '%', '^', '&'      ; 0x30-0x37
        db '*', '(', ':', ':', '<', '+', '>', '?'      ; 0x38-0x3F
        db '@', 'A', 'B', 'C', 'D', 'E', 'F', 'G'    ; 0x40-0x47
        db 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O'    ; 0x48-0x4F
        db 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W'    ; 0x50-0x57
        db 'X', 'Y', 'Z', '{', '|', '}', '^', '_'     ; 0x58-0x5F
        db '~', 'A', 'B', 'C', 'D', 'E', 'F', 'G'    ; 0x60-0x67
        db 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O'    ; 0x68-0x6F
        db 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W'    ; 0x70-0x77
        db 'X', 'Y', 'Z', '{', '|', '}', '~',  0      ; 0x78-0x7F

;=======================================================================
; IDT DESCRIPTOR
;=======================================================================
idt_descriptor:
        dw 256 * 8 - 1         ; IDT size (256 entries * 8 bytes)
        dd idt_table            ; IDT base address

;=======================================================================
; The executive (M1) - initialised data
;
; This lives above bss_start on purpose: everything below bss_start is zeroed
; at boot, so a table or a string placed there is silently emptied and reads
; as a valid pointer to nothing. The zero-initialised half of the same
; subsystem is in the BSS block further down.
;=======================================================================
align 4
obj_str_sessions:   db "Sessions\", 0
obj_dir_kernel:     db "KernelObjects", 0
obj_dir_rpc:        db "RpcControl", 0
obj_dir_devices:    db "Devices", 0
obj_dir_sessions:   db "Sessions", 0
obj_init_s0:        db "0", 0
obj_init_s1:        db "1", 0
obj_init_bno:       db "BaseNamedObjects", 0
obj_init_lobby:     db "Lobby", 0

obj_msg_underflow:  db "OBJ_UNDERFLOW type=", 0
obj_msg_newline:    db 10, 0
dbg_dis: db "DISPATCH ",10,0
dbg_t1: db "T1",10,0
dbg_t2: db "T2",10,0
dbg_t3: db "T3",10,0
dbg_t4: db "T4",10,0
dbg_t5: db "T5",10,0
dbg_t6: db "T6",10,0
dbg_t7: db "T7",10,0
dbg_t8: db "T8",10,0
obj_msg_init_ok: db "OBJ_INIT_OK", 10, 0
msg_dpc_failed: db "DPC_SELFTEST_FAIL", 10, 0
msg_obj_init_failed: db "OBJ_INIT_FAILED: the object namespace could not be built", 10, 0

; Type table records: { name, rights-the-type-defines, flags, close }
align 4
obj_type_table:
        dd obj_tn_directory
        dd RIGHT_QUERY_STATE | RIGHT_SET_STATE | RIGHT_READ_DATA | RIGHT_WRITE_DATA | RIGHT_EXECUTE | RIGHT_DELETE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR
        dd TF_NAMED | TF_SECURED
        dd 0
        dd obj_tn_event
        dd RIGHT_QUERY_STATE | RIGHT_SET_STATE | RIGHT_DELETE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR | RIGHT_SYNCHRONIZE
        dd TF_WAITABLE | TF_NAMED | TF_SECURED
        dd 0
        dd obj_tn_mutant
        dd RIGHT_QUERY_STATE | RIGHT_SET_STATE | RIGHT_DELETE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR | RIGHT_SYNCHRONIZE
        dd TF_WAITABLE | TF_NAMED | TF_SECURED
        dd 0
        dd obj_tn_semaphore
        dd RIGHT_QUERY_STATE | RIGHT_SET_STATE | RIGHT_DELETE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR | RIGHT_SYNCHRONIZE
        dd TF_WAITABLE | TF_NAMED | TF_SECURED
        dd 0
        dd obj_tn_timer
        dd RIGHT_QUERY_STATE | RIGHT_SET_STATE | RIGHT_DELETE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR | RIGHT_SYNCHRONIZE
        dd TF_WAITABLE | TF_NAMED | TF_SECURED
        dd 0
        dd obj_tn_token
        dd RIGHT_QUERY_STATE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR | RIGHT_SYNCHRONIZE
        dd TF_SECURED
        dd 0
        dd obj_tn_process
        dd RIGHT_QUERY_STATE | RIGHT_SET_STATE | RIGHT_DELETE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR | RIGHT_SYNCHRONIZE | RIGHT_EXECUTE
        dd TF_WAITABLE | TF_SECURED
        dd 0
        dd obj_tn_symlink
        dd RIGHT_QUERY_STATE | RIGHT_READ_DATA | RIGHT_WRITE_DATA | RIGHT_DELETE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR
        dd TF_NAMED | TF_SECURED
        dd 0
        ; A file opened through the frozen SYS_OPEN path. Not waitable (a file
        ; has no signalled state) and named, so `objects` and the audit log can
        ; say which file a leaked object was.
        dd obj_tn_file
        dd RIGHT_QUERY_STATE | RIGHT_READ_DATA | RIGHT_WRITE_DATA | RIGHT_DELETE | RIGHT_READ_ATTR | RIGHT_WRITE_ATTR
        dd TF_NAMED | TF_SECURED
        dd 0

obj_tn_directory:   db "Directory", 0
obj_tn_event:       db "Event", 0
obj_tn_mutant:      db "Mutant", 0
obj_tn_semaphore:   db "Semaphore", 0
obj_tn_timer:       db "Timer", 0
obj_tn_token:       db "Token", 0
obj_tn_process:     db "Process", 0
obj_tn_symlink:     db "Symlink", 0
obj_tn_file:        db "File", 0

; { name pointer, address of the global that should remember it or 0 }
obj_init_dirs:
        dd obj_dir_kernel,   obj_kernelobjects
        dd obj_dir_rpc,      obj_rpccontrol
        dd obj_dir_devices,  obj_devices
        dd obj_dir_sessions, obj_sessions
        dd 0, 0

; Printing spooler (M6) - strings live above bss_start: everything below it is
; zeroed at boot, so a message placed there would read as an empty string.
msg_print_usage:   db "Usage: print FILE | printq | printcancel JOB | printflush", 0x0A, 0
msg_print_no_file: db "print: no such file", 0x0A, 0
msg_print_full:    db "print: queue full", 0x0A, 0
msg_print_bad_id:  db "print: no such job", 0x0A, 0
msg_print_queued:  db "print: job ", 0
msg_print_done:    db "print: job ", 0
msg_print_cancel:  db "print: job ", 0
msg_print_tail_queued: db " queued", 0x0A, 0
msg_print_tail_done:   db " done", 0x0A, 0
msg_print_tail_cancel: db " cancelled", 0x0A, 0
msg_printq_empty:  db "printq: queue empty", 0x0A, 0
msg_printq_status_queued:   db " queued", 0
msg_printq_status_done:     db " done", 0
msg_printq_status_cancelled: db " cancelled", 0


;=======================================================================
; BSS (Uninitialized Data) - zeroed at boot
;=======================================================================

bss_start:

vga_cursor_x:   resd 1
vga_cursor_y:   resd 1
vga_color:      resb 1
default_color:  resb 1
prog_saved_color:   resb 1      ; default_color when a foreground program started
prog_color_saved:   resb 1      ; 1 while prog_saved_color is waiting to be restored
prog_color_persist: resb 1      ; set by SYS_SETCOLOR with SETCOLOR_PERSIST

tick_count:     resd 1
total_free_pages: resd 1
pmm_mem_top:      resd 1     ; highest usable physical byte (page-aligned, exclusive)
user_demand_base: resd 1     ; first user virtual address (above all RAM)
paging_identity_tables: resd 1 ; 4 MB regions identity-mapped at boot (<= 128)
buddy_free_list:  resd 12          ; v9.0: per-order buddy allocator free-list heads

; What CPUID reported (kernel/cpu.inc). Every task image is a 512-byte fxsave
; now that the kernel requires FXSR; the flags stay because the reporter and
; `sysinfo` print them, and because the boot gate refuses a part without them.
cpu_has_fxsr:     resd 1
cpu_has_sse:      resd 1
cpu_has_sse2:     resd 1
cpu_has_mmx:      resd 1
cpu_has_cmov:     resd 1
cpu_has_tsc:      resd 1
cpu_has_pae:      resd 1
cpu_max_leaf:     resd 1        ; highest basic CPUID leaf
cpu_family:       resd 1        ; effective family (extended rules applied)
cpu_model:        resd 1        ; effective model
cpu_stepping:     resd 1
cpu_brand_len:    resd 1        ; 0 when the part has no brand string
cpu_brand:        resb 49       ; trimmed brand string, NUL-terminated
cpu_vendor:       resb 13       ; "GenuineIntel"/"AuthenticAMD" + NUL

kb_buffer:      resb KB_BUFFER_SIZE
kb_read_idx:    resd 1
kb_write_idx:   resd 1
kb_shift:       resb 1

ata_present:    resb 1
ata_total_sectors: resq 1      ; 64-bit LBA48 sector count of the selected device
ata_identify_buf: resb 512
ata_dev_count:  resd 1         ; number of ATA disks enumerated
ata_cur_dev:    resd 1         ; selected device index (0..3, or ATA_RAM_SLOT in
                               ; live mode), or -1 when none
ata_scratch_buf: resb 512      ; one-sector scratch for boot-device probing
ata_dev_table:  resb (ATA_DEV_SLOTS + 1) * ATA_DEV_RECSIZE   ; + the RAM slot

; Live optical boot: a RAM-backed root volume and the file archive it is
; populated from. Zero when the machine booted from its own disk.
live_mode:       resd 1
live_arc_base:   resd 1         ; physical address of the archive
live_arc_size:   resd 1         ; archive size in bytes
live_root_base:  resd 1         ; physical address of the RAM root volume
live_root_sects: resd 1         ; RAM root size in 512-byte sectors
live_kernel_size: resd 1        ; kernel image size in bytes (for native install)
live_boot_mode:  resd 1         ; boot-menu choice: 0 try, 1 install, 2 diagnostics
hbfs_format_blocks: resd 1      ; total data blocks the formatter writes
                                ; (HBFS_TOTAL_BLOCKS for a disk; smaller for RAM)

hbfs_super_buf:  resb 512       ; Superblock buffer
hbfs_dir_buf:    resb HBFS_ROOT_DIR_SIZE  ; Directory buffer (64KB)
; On-disk image of the directory currently in hbfs_dir_buf. hbfs_save_root_dir
; diffs against it and writes only the sectors that actually changed, so a
; one-entry metadata edit costs 512 bytes instead of the whole 128 KB.
hbfs_dir_shadow: resb HBFS_ROOT_DIR_SIZE
hbfs_block_buf:  resb HBFS_BLOCK_SIZE     ; General block buffer (4KB)
hbfs_extent_buf: resb HBFS_BLOCK_SIZE     ; One v4 extent block, cached
hbfs_extent_lba: resd 1                    ; Extent block cached in hbfs_extent_buf (0 = none)
hbfs_run_buf:    resb 512                   ; Runs being built for a new extent file
hbfs_run_count:  resd 1                     ; Records in hbfs_run_buf
hbfs_bitmap_buf: resb HBFS_BITMAP_SIZE     ; Bitmap buffer (64KB)
hbfs_bitmap_valid: resd 1                   ; 1 = hbfs_bitmap_buf matches the disk
hbfs_mounted:    resd 1                     ; 1 = a volume passed mount checks (or was formatted)
hbfs_read_only:  resd 1                     ; 1 = mounted volume must not be written (v4 without a journal)
hbfs_total_blocks: resd 1                   ; data blocks the mounted volume declares
dir_cache_lba:   resd 1                     ; LBA of cached directory (0 = invalid)
; Why the last create refused: 1 no write access, 2 the directory is full,
; 3 the allocation failed, 4 the user's quota. A caller that only sees CF has to
; invent a sentence for the operator; this is the true one.
hbfs_last_err:   resb 1
dir_cache_sects: resd 1                     ; Sector count of cached directory
; v9.0 HBFS v2 journal runtime state
hbfs_journal_ptr:   resd 1      ; Next journal sector offset (0 = at HBFS_JOURNAL_LBA)
hbfs_journal_dirty: resd 1      ; 0=clean 1=transaction active
hbfs_journal_depth: resd 1      ; >0 while a transaction is open (nesting counter)
hbfs_journal_failed: resd 1     ; 1 = this transaction overflowed/failed, must abort
hbfs_journal_epoch: resd 1      ; current transaction epoch (stamped into records)
; LBAs already logged by the open transaction. A single transaction may write
; the same sector twice (delete-then-recreate touches the bitmap and the
; directory sector twice); logging it once keeps undo consistent — the first
; pre-image is the pre-transaction state, a second one would be an intermediate
; state and rolling back to it would leave the entry and the bitmap disagreeing.
hbfs_journal_logged:   resd 16
hbfs_journal_n_logged: resd 1
; Target LBAs collected by the two-pass recovery scan, in journal order. The
; scan must classify the whole log before it undoes anything, and the payload
; for each slot is re-read from (2 * index + 1) sectors into the journal.
hbfs_journal_undo:     resd 16
; 1 KB of private journal scratch: 512-byte record header + 512-byte pre-image.
; It must NOT alias hbfs_block_buf: callers log the very buffer they are about
; to write, so logging through a shared scratch page would destroy the payload.
hbfs_jrnl_buf:      resb 1024
; What the last hbfs_delete_tree removed, and how deep a walk is.
hbfs_dt_files:      resd 1
hbfs_dt_blocks:     resd 1
hbfs_dt_depth:      resd 1
hbfs_dt_atomic:     resd 1      ; 1 = one transaction for the whole tree

line_buffer:    resb LINE_BUFFER_SIZE
temp_line_buf:  resb LINE_BUFFER_SIZE

; Printing spooler (M6): a fixed queue of jobs with a status each. The queue
; lives in kernel state so `print` and `printq` see the same jobs across
; invocations. Status: 0 free, 1 queued, 2 done, 3 cancelled.
SPOOL_MAX_JOBS   equ 16
SPOOL_NAME_LEN   equ 64
spool_names:     resb SPOOL_MAX_JOBS * SPOOL_NAME_LEN
spool_status:    resb SPOOL_MAX_JOBS

filename_buf:   resb 256
filename_buf2:  resb 256
list_arg_buf:   resb 256        ; `ls <path>` target directory
acl_key_buf:    resb 16         ; "acl:u1000" and friends
acl_val_buf:    resb 64         ; ACE value read/write buffer
; Inheritance: the directory's xattr block, captured before the child's entry
; is built (finding the directory's own entry reads its parent's block into
; hbfs_dir_buf, so the copy has to be taken first).
acl_parent_buf:   resb HBFS_BLOCK_SIZE
acl_parent_count: resd 1
acl_child_val:    resb 8
acl_spec_buf:   resb 16         ; `acl set` ACE spec
wildcard_src_buf: resb 256
wildcard_dst_buf: resb 256
redir_out_name: resb 256
redir_in_name:  resb 256
redir_out_buf:  resb BATCH_BUFFER_SIZE
redir_in_buf:   resb BATCH_BUFFER_SIZE

exc_eip:        resd 1          ; Saved EIP from exception
exc_errcode:    resd 1          ; Saved error code from exception
exc_cs:         resd 1          ; Saved CS: ring 3 faults can be recovered
syscall_ring:   db 0             ; Caller's CPL at the last INT 0x80 (3 = user)

hist_buf:       resb HIST_MAX * HIST_ENTRY_SIZE  ; Command history buffer (64 * 256 = 16KB)
hist_count:     resd 1          ; Number of entries in history
hist_browse:    resd 1          ; Current browse position
line_len:       resd 1          ; Total chars in line_buffer (tracks end independent of cursor)

; v5.0: Ctrl+R reverse history search
ctrl_r_search_buf: resb 256     ; Incremental search string
ctrl_r_search_len: resd 1       ; Length of current search string
ctrl_r_match_idx:  resd 1       ; History index of current match
ctrl_r_have_match: resb 1       ; 1 if we have a match, 0 otherwise

idt_table:      resb 256 * 8   ; 256 IDT entries * 8 bytes each = 2KB

; Serial port
serial_present: resb 1

; Keyboard ctrl state
kb_ctrl:        resb 1
kb_alt:         resb 1
console_suppress: resb 1          ; 1 = kernel work must not paint the console
shell_from_park:  resb 1          ; 1 = the shell was resumed from a parked task
boot_kb_flushed: resb 1
boot_motd_shown: resb 1          ; 0 = show MOTD on first prompt
shell_cursor_x:  resd 1          ; where the shell last left the cursor
shell_cursor_y:  resd 1          ; (see shell_repaint_if_stale)

; RTC time fields
rtc_sec:        resb 1
rtc_min:        resb 1
rtc_hour:       resb 1
rtc_day:        resb 1
rtc_month:      resb 1
rtc_year:       resb 1
rtc_century:    resb 1

; Ctrl+C flag
ctrl_c_flag:    resb 1

; Program execution
program_entry:  resd 1
program_brk_init: resd 1        ; first free byte after the loaded image (sbrk base)
program_size:   resd 1          ; bytes loaded for the current program
program_exit_code: resd 1
bg_exit_code:      resd 1          ; v12.2: BG task exit code saved before sched_exit_task
shell_last_status: resd 1
nice_priority:    resd 1           ; v4.0: Priority for next spawned task

; TSS structure (104 bytes)
tss_struct:     resb 104

; Global (shell) file descriptor table (8 fds * 32 bytes)
fd_table:       resb FD_MAX * FD_ENTRY_SIZE
; Shell private fd table snapshot (saved/restored on shell↔task context switches)
shell_fd_table: resb FD_MAX * FD_ENTRY_SIZE
; Shell snapshot of the VFS virtual-fd table (same lifetime as shell_fd_table)
shell_vfd_table: resb FD_PAGE_VFD_BYTES
; Physical address of the sigreturn trampoline page (set by sigreturn_trampoline_init)
sigreturn_trampoline_phys: resd 1

; Environment variables (16 * 128 = 2KB)
env_table:      resb ENV_MAX * ENV_ENTRY_SIZE

; TTY termios shadow (36 bytes, initialised by sys_tcsetattr)
tty_termios:    resb 36
env_name_buf:   resb 64
env_temp_buf:   resb LINE_BUFFER_SIZE
expand_buf:     resb LINE_BUFFER_SIZE
cmd_sub_buf:    resb LINE_BUFFER_SIZE   ; Captured output for $(...) substitution
cmd_sub_work:   resb LINE_BUFFER_SIZE   ; Inner command work buffer for $(...)
dec_str_buf:    resb 20                 ; Decimal string conversion buffer (20 chars)
glob_token_buf: resb 256

; Subdirectory tracking
current_dir_lba:  resd 1
current_dir_sects: resd 1
current_dir_name: resb 256

; Directory stack for multi-level subdirectory navigation
dir_depth:        resd 1                             ; Current nesting depth (0=root)
dir_stack:        resb DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE  ; Stack of parent dirs

; Last file type read (set by hbfs_read_file)
last_file_type: resb 1
wild_star_pat:  resd 1
wild_star_txt:  resd 1

; Batch execution buffers
batch_line_buf:   resb LINE_BUFFER_SIZE
batch_script_buf: resb BATCH_BUFFER_SIZE  ; 32KB batch script storage
batch_running:    resb 1                  ; Guard against nested batch calls
batch_resume_pos: resd 1                  ; Resume offset into batch_script_buf
; v5.0: if/else/endif and for loop state
batch_if_depth:   resb 1                  ; Nesting depth for if/else/endif
batch_skip_else:  resb 1                  ; 1 = skip else/endif block after true-if
batch_for_var:    resb 4                  ; For loop variable letter (null-padded)
batch_for_val:    resb 256                ; Current for loop value (for %%var substitution)
for_cmd_buf:      resb 512               ; For loop command template
batch_cmp_str1:   resb 256               ; if "str1"=="str2" left operand
batch_cmp_str2:   resb 256               ; if "str1"=="str2" right operand

; Program execution state
program_running: resb 1          ; 1 = user program is executing
program_refused: resb 1          ; 1 = found, but the loader refused the image
bg_launch_flag:  resb 1          ; 1 = next exec should launch as background task
last_bg_pid:     resd 1          ; PID of the most recently launched background task
prog_name_buf:   resb 256        ; Parsed program name from command line
props_name_buf:  resb 128        ; File the `props` property sheet edits
parent_prog_name: resb 256       ; Parent program name for SYS_EXEC return
parent_active:    resb 1         ; 1 = re-launch parent after child exits
program_stack_top: resd 1        ; randomised user stack top for this launch
; Fault injection (kernel/faultinject.inc): seconds counters are "faults still
; to inject", hits are "faults actually injected", both for the runtime tests.
fi_alloc_left:   resd 1
fi_io_left:      resd 1
fi_io_skip:      resd 1           ; IO_AT: writes that still pass before the fault
fi_net_left:     resd 1
fi_alloc_hits:   resd 1
fi_io_hits:      resd 1
fi_net_hits:     resd 1
program_args_buf: resb 512       ; Command-line arguments for the current launch
; Per-task copy of the argument string, indexed by PID and allocated from the
; slab cache on first use. A task that calls SYS_GETARGS long after it started
; must not see whichever program the shell launched most recently, so launches
; snapshot the buffer into the task's own object.
task_args_ptr:    resd MAX_TASKS
head_lines:      resd 1          ; Line count for head/tail commands
cmd_flags:       resd 1          ; Bitmask of parsed flags (bit 0='a', bit 13='n', etc.)
cmd_flag_num:    resd 1          ; Numeric argument from -n N
path_search_buf: resb 4096       ; Buffer for PATH-based program search / CWD path
temp_path_buf:   resb 256        ; Buffer for building PATH/progname paths
stdout_redir_active: resb 1
stdout_redir_append: resb 1
stdin_redir_active:  resb 1
stdout_redir_len:    resd 1
stdin_redir_len:     resd 1
stdin_redir_pos:     resd 1
pipe_input_len:      resd 1
pipe_has_input:      resb 1
pipe_work_buf:       resb LINE_BUFFER_SIZE
cond_work_buf:       resb LINE_BUFFER_SIZE
cond_next_op:        resb 1
cond_prev_op:        resb 1
cond_pending_buf:    resb LINE_BUFFER_SIZE  ; remaining &&/|| chain for external programs
cond_pending_op:     resb 1                 ; operator connecting prev result to pending
semi_work_buf:       resb LINE_BUFFER_SIZE  ; semicolon-split work buffer

; Alias table (16 entries: 32 byte name + 224 byte command = 256 per entry)
ALIAS_MAX        equ 16
ALIAS_NAME_LEN   equ 32
ALIAS_CMD_LEN    equ 224
ALIAS_ENTRY_SIZE equ ALIAS_NAME_LEN + ALIAS_CMD_LEN
alias_table:     resb ALIAS_MAX * ALIAS_ENTRY_SIZE  ; 4KB alias table
alias_count:     resd 1

; Diff command buffers
diff_buf1:       resd 1          ; Pointer (uses malloc)
diff_buf2:       resd 1          ; Pointer (uses malloc)

; Strings command
strings_min_len: resd 1

; Alias expansion buffer
alias_expand_buf: resb 256
alias_expanding:  resb 1          ; Guard: 1 = already expanded, prevents recursion

; PATH search: saved directory state for restore after search
path_save_lba:    resd 1          ; Saved current_dir_lba
path_save_sects:  resd 1          ; Saved current_dir_sects
path_save_depth:  resd 1          ; Saved dir_depth
path_save_name:   resb 256        ; Saved current_dir_name
path_save_stack:  resb DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE  ; Saved dir_stack

; Previous directory state for "cd -"
prev_dir_lba:     resd 1
prev_dir_sects:   resd 1
prev_dir_depth:   resd 1
prev_dir_name:    resb 256
prev_dir_stack:   resb DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
prev_dir_valid:   resb 1          ; 0 = no previous dir yet

; pushd/popd directory stack (8 entries, each is a full CWD snapshot)
PUSHD_MAX         equ 8
; Each pushd entry: lba(4) + sects(4) + depth(4) + name(256) + dir_stack(4224) = 4492
PUSHD_ENTRY_SIZE  equ 4 + 4 + 4 + 256 + (DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE)
pushd_stack:      resb PUSHD_MAX * PUSHD_ENTRY_SIZE
pushd_count:      resd 1          ; Number of entries on pushd stack

; Shell "time" command timing state
time_active:      resb 1          ; 1 = timing a command
time_start_ticks: resd 1          ; tick_count at start

; File-level CWD save (used by hbfs_read_file path resolution)
file_save_lba:    resd 1
file_save_sects:  resd 1
file_save_depth:  resd 1
file_save_name:   resb 256
file_save_stack:  resb DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE

; Path resolution buffers for hbfs_read_file
path_dir_buf:     resb 256        ; Directory part of path (e.g. "/bin")
path_base_buf:    resb 256        ; Basename part of path (e.g. "hello")

; GFF (global file find) CWD save slots
gff_cwd_lba:      resd 1
gff_cwd_sects:    resd 1
gff_cwd_depth:    resd 1
gff_cwd_name:     resb 256
gff_cwd_stack:    resb DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE

; Scheduler / preemptive multitasking state
sched_park_tcb:   resd 1          ; TCB of the task parked in a syscall
sched_rr_next:    resd 1          ; Slot the next shell dispatch starts scanning at
task_current:     resd 1                              ; Index of current running task
task_count:       resd 1                              ; Number of active tasks
sched_tick:       resd 1                              ; Tick counter for current time slice
pd_deferred_free: resd 1                              ; v13: page directory awaiting release
                                                      ; (queued by a teardown path, freed by
                                                      ;  sched_apply_cr3 once CR3 has moved)
tty_fg_pgid:      resd 1                              ; v14: terminal foreground process group
                                                      ; (-1 = none; PGIDs are task PIDs, so
                                                      ;  slot 0 is a real group and cannot
                                                      ;  serve as the "none" sentinel)
sched_kbd_tcb:    resd 1                              ; v14: TCB a keyboard signal hit
sched_sig_self:   resd 1                              ; 1 while sched_deliver_signals runs
                                                      ; for the task whose kernel stack we
                                                      ; are on: a default action keeps
                                                      ; TCB_KSTACK for the caller to free
; v14 copy-on-write fork: one reference count per 4 KB frame of identity-mapped
; RAM. 0 means "not shared" — the single owner frees it directly. fork() bumps
; the count and clears PG_WRITABLE in both address spaces; the first write
; copies the frame and drops the old reference.
cow_ref:          resb COW_MAX_PAGES
task_create_name: resb 16                             ; v4.0: Name for next task to create
; v9.0 fork scratch — kernel-only temporaries used by sys_fork
fork_parent_pid:  resd 1
fork_parent_args: resd 1          ; parent's argv snapshot, copied into the child
fork_parent_tcb:  resd 1
fork_child_tcb:   resd 1
fork_child_kstop: resd 1
fork_child_kesp:  resd 1
fork_child_ubase: resd 1
fork_child_pid_slot: resd 1  ; slot index that becomes child PID
align 16
task_table:       resb MAX_TASKS * TCB_SIZE           ; TCB array (128 * 272 bytes)
align 16
fpu_shell_area:   resb FPU_AREA_SIZE                  ; the shell's x87 image
align 16
fpu_init_image:   resb FPU_AREA_SIZE                  ; fninit image new tasks start from

; USB host controller state
usb_io_base:      resd 1          ; UHCI controller I/O base (0 = none)
usb_hc:           resd 1          ; host controller type: 0=UHCI, 1=EHCI
usb_mmio:         resd 1          ; EHCI MMIO base (0 = none)
ehci_opbase:      resd 1          ; EHCI operational register base
ehci_flbase:      resd 1          ; EHCI frame list base address
ehci_mem:         resd 1          ; EHCI queue heads and transfer descriptors
usb_ports:        resd 1          ; root hub ports the controller reports
usb_connected:    resd 1          ; ports with something plugged in
usb_flbase:       resd 1          ; UHCI frame list base address
usb_mem:          resd 1          ; UHCI queue head, descriptors and buffers
usb_running:      resd 1          ; 1 once the controller is walking the list
usb_dev_addr:     resd 1          ; address the enumerated device answers on
usb_dev_present:  resd 1          ; 1 while an enumerated device is on a port
usb_dev_port:     resd 1          ; root port that device is on (0 or 1)
usb_dev_vendor:   resd 1          ; idVendor from its device descriptor
usb_dev_product:  resd 1          ; idProduct
usb_dev_class:    resd 1          ; bDeviceClass
usb_dev_maxpkt:   resd 1          ; bMaxPacketSize0
usb_desc_len:     resd 1          ; bytes the last descriptor read returned
usb_cfg_len:      resd 1          ; wTotalLength from the configuration descriptor
usb_cfg_interfaces: resd 1        ; bNumInterfaces from the configuration descriptor
usb_hid_ep:       resd 1          ; HID interrupt IN endpoint (0 = none found)
usb_hid_maxpkt:   resd 1          ; HID interrupt IN endpoint max packet size
usb_hid_armed:    resd 1          ; 1 = an interrupt IN descriptor is hung
usb_hid_prev_mod: resb 1          ; last modifier byte the keyboard reported
usb_hid_prev_keys: resb 6         ; last six keycodes the keyboard reported
usb_msc_iface:    resd 1          ; the mass-storage interface number
usb_msc_ep_in:    resd 1          ; bulk IN endpoint (0 = none found)
usb_msc_ep_out:   resd 1          ; bulk OUT endpoint (0 = none found)
usb_msc_maxpkt_in: resd 1         ; bulk IN endpoint max packet size
usb_msc_maxpkt_out: resd 1        ; bulk OUT endpoint max packet size
usb_msc_tag:      resd 1          ; command tag, incremented per command
usb_msc_blocks:   resd 1          ; blocks the device reports, from last LBA
usb_msc_blocksize: resd 1         ; bytes per block
usb_msc_in_toggle: resd 1         ; next DATA0/DATA1 on the bulk IN pipe
usb_msc_out_toggle: resd 1        ; next DATA0/DATA1 on the bulk OUT pipe
usb_msc_busy:     resd 1          ; 1 while a bulk transfer owns the queue head
usb_msc_ready:    resd 1          ; 1 once a block has been read back
usb_td_status:    resd 3          ; the three status words of a failed transfer
usb_xfer_addr:    resd 1          ; control transfer: device address
usb_xfer_setup:   resd 1          ;                      setup packet
usb_xfer_buf:     resd 1          ;                      data buffer
usb_xfer_len:     resd 1          ;                      data length

; Networking state (RTL8139 NIC)
net_nic_type:     resb 1          ; 0=none 1=RTL8139 2=e1000
                  resb 3          ; alignment
net_state:        resd 1          ; NET_STATE_NONE / FOUND / UP
net_pci_bus:      resb 1
net_pci_dev:      resb 1
net_pci_func:     resb 1
                  resb 1          ; alignment padding
net_io_base:      resd 1          ; NIC I/O port base address
net_mac:          resb 6          ; MAC address (6 bytes)
                  resb 2          ; alignment padding
net_rx_buf:       resd 1          ; Pointer to RX buffer (from PMM)
net_tx_buf:       resd 1          ; Pointer to TX buffer (from PMM)
net_tx_desc:      resd 1          ; Current TX descriptor index (0-3)
net_tx_bufs:      resd 4          ; Pointers to 4 TX buffers
net_pkt_buf:      resd 1          ; Pointer to packet processing buffer
net_irq:          resb 1          ; NIC IRQ number
                  resb 3          ; alignment
net_rx_offset:    resd 1          ; Current RX ring buffer read offset

; IP configuration
net_ip:           resd 1          ; Our IP address (little-endian)
net_mask:         resd 1          ; Subnet mask
net_gateway:      resd 1          ; Default gateway IP
net_dns:          resd 1          ; DNS server IP
net_ip_id:        resw 1          ; IP identification counter
net_ephemeral_port: resw 1        ; Next ephemeral port

; Ethernet frame building
net_frame_buf:    resb 1536       ; Frame assembly buffer
net_frame_dst_mac: resb 6         ; Destination MAC for frame building
net_frame_ethertype: resw 1       ; EtherType for frame building

; ARP
net_arp_cache:    resb ARP_CACHE_SIZE * ARP_ENTRY_SIZE  ; 16 * 12 = 192 bytes
net_arp_buf:      resb 28         ; ARP packet build buffer
net_arp_target_ip: resd 1         ; ARP request target IP

; IP layer working vars
net_ip_buf:       resb 1536       ; IP packet build buffer
net_ip_dst:       resd 1
net_ip_proto:     resb 1
                  resb 3          ; alignment
net_ip_payload:   resd 1
net_ip_payload_len: resd 1
; Loopback (127.0.0.0/8): a datagram addressed there is queued here and handed
; to the receive path, which is what lets two processes use the stack without
; a NIC. The ring is drained by whichever delivery finds the drainer idle, so
; the replies a handler sends while it runs are queued behind it rather than
; overwriting the buffer it is reading.
NET_LO_SLOTS      equ 8
NET_LO_SLOT       equ 1604       ; 4-byte length + 1600-byte datagram
net_lo_ring:      resb NET_LO_SLOTS * NET_LO_SLOT
net_lo_head:      resd 1
net_lo_tail:      resd 1
net_lo_busy:      resd 1
net_lo_dropped:   resd 1          ; datagrams lost to a full ring, counted
net_udp_ck_src:   resd 1          ; source address for the UDP pseudo-header
net_recv_src_ip:  resd 1          ; Source IP of received packet
net_recv_dst_ip:  resd 1          ; Destination IP of received packet (may be
                                  ; broadcast, so it is not always [net_ip])

; ICMP / Ping
net_icmp_buf:     resb 64         ; ICMP build buffer
net_ping_id:      resw 1
net_ping_seq:     resw 1
net_ping_send_tick: resd 1
net_ping_recv_tick: resd 1
net_ping_received: resb 1
                  resb 3          ; alignment
net_ping_dst_ip:  resd 1
net_ping_target:  resd 1
net_ping_count:   resd 1
net_ping_success: resd 1

; UDP working vars
net_udp_buf:      resb 1536       ; UDP build buffer
net_udp_src_port: resw 1
net_udp_dst_port: resw 1
net_udp_local_port: resw 1
                  resw 1          ; alignment
net_udp_dst_ip:   resd 1
net_udp_payload:  resd 1
net_udp_payload_len: resd 1

; TCP working vars
net_tcp_buf:      resb 1536       ; TCP build buffer
net_tcp_ck_buf:   resb 1548       ; TCP checksum buffer (12 pseudo + 1536)
net_tcp_src_port: resw 1
net_tcp_dst_port: resw 1
net_tcp_their_seq: resd 1
net_tcp_their_ack: resd 1
net_tcp_hdr_len:  resd 1
net_tcp_flags:    resb 1
net_tcp_send_flags: resb 1
                  resb 2          ; alignment
net_tcp_ck_dst:   resd 1
net_tcp_ck_len:   resd 1
net_tcp_data_ptr: resd 1
net_tcp_data_len: resd 1

; Socket table
net_sock_table:   resb MAX_SOCKETS * SOCK_SIZE  ; 8 * 128 = 1024 bytes

; DHCP state
net_dhcp_state:   resb 1          ; 0=idle, 1=discover sent, 2=offer received, 3=request sent, 4=configured
net_dhcp_msg_type: resb 1
                  resb 2          ; alignment
net_dhcp_xid:     resd 1
net_dhcp_offered_ip: resd 1
net_dhcp_server_ip: resd 1
net_dhcp_mask:    resd 1
net_dhcp_gateway: resd 1
net_dhcp_dns:     resd 1
net_dhcp_buf:     resb 600        ; DHCP packet build buffer

; DNS
net_dns_id:       resw 1
net_dns_pending_id: resw 1        ; transaction ID of the outstanding query
net_dns_resolved: resb 1
net_rx_cksum_buf: resb 1600       ; pseudo-header + segment for RX checksums
                  resb 1          ; alignment
net_dns_result_ip: resd 1
net_dns_query_name: resd 1        ; pointer to query hostname
net_dns_query_len: resw 1         ; length of built query (for retry)
net_dns_buf:      resb 512        ; DNS packet build buffer
net_dns_cache:    resb 32 * 32    ; 32 entries * 32 bytes (28 name + 4 IP)

; Sound Blaster 16 state
sb16_present:     resb 1          ; 1 if SB16 detected
sb16_state:       resb 1          ; 0=idle, 1=playing, 2=done
sb16_version_major: resb 1
sb16_version_minor: resb 1
sb16_sample_rate: resd 1          ; Current sample rate
align 65536
sb16_stage:       resb SB16_STAGE_BYTES   ; staging copy for demand-zone buffers
sb16_buf_addr:    resd 1          ; DMA buffer physical address
sb16_buf_len:     resd 1          ; DMA buffer length
sb16_format:      resd 1          ; Format flags

; Block cache (see kernel/blkcache.inc): tag 0 = empty, data 4 KB per entry.
blk_cache_tags:   resd BLK_CACHE_ENTRIES
blk_cache_hand:   resd 1
blk_cache_data:   resb BLK_CACHE_ENTRIES * HBFS_BLOCK_SIZE

; Page cache (see kernel/pagecache.inc): one frame per file block, shared by
; every MF_SHARED mapping of it. tag 0 = empty; refs counts mapped PTEs.
pc_tags:          resd PC_ENTRIES
pc_frames:        resd PC_ENTRIES
pc_refs:          resb PC_ENTRIES
pc_hand:          resd 1

; Slab allocator state (see kernel/kmem.inc): object size, objects per slab and
; free-list head per cache, plus the ids of the caches the kernel uses.
kmem_obj_size:    resd KMEM_CACHES
kmem_per_slab:    resd KMEM_CACHES
kmem_free_list:   resd KMEM_CACHES
cache_vm_area:    resd 1
cache_task_args:  resd 1

; Virtual memory: per-task mmap areas (see kernel/vm.inc).
vm_area_ptr:      resd MAX_TASKS             ; per-task area table, from kmem
vm_next:          resd MAX_TASKS             ; per-task allocation bump pointer
vm_rng:           resd 1
vm_file_path:     resb 256                    ; SYS_MMAP_FILE path staging

; Burrows desktop settings: persisted theme (see burrows_config_load/save)
burrows_cfg_buf:  resb 4096       ; one HBFS block, the read path fills it whole

; Clipboard
clipboard_buf:    resb 16384      ; 16 KB clipboard buffer (cross-app paste)
clipboard_len:    resd 1          ; Current clipboard content length

; dmesg ring buffer (64 entries × 128 bytes = 8192 bytes)
dmesg_buf:        resb 8192
dmesg_head:       resd 1          ; next write index (wraps mod DMESG_ENTRIES)
dmesg_count:      resd 1          ; total entries ever written

; Screensaver
scr_idle_count:   resd 1          ; Idle tick counter
scr_mode:         resb 1          ; Active screensaver mode (0-4)
scr_rng_state:    resd 1          ; PRNG state
scr_star_x:       resw SCR_NUM_STARS
scr_star_y:       resw SCR_NUM_STARS
scr_star_z:       resw SCR_NUM_STARS
scr_matrix_pos:   resb SCR_MATRIX_COLS
scr_matrix_spd:   resb SCR_MATRIX_COLS
scr_matrix_chr:   resb SCR_MATRIX_COLS * SCR_MATRIX_ROWS
scr_matrix_tick:  resb 1
scr_pipe_x:       resd SCR_NUM_PIPES
scr_pipe_y:       resd SCR_NUM_PIPES
scr_pipe_dir:     resb SCR_NUM_PIPES
scr_pipe_color:   resd SCR_NUM_PIPES
scr_pipe_seg:     resb SCR_NUM_PIPES
scr_pipe_frame:   resd 1
scr_bounce_x:     resd 1
scr_bounce_y:     resd 1
scr_bounce_dx:    resd 1
scr_bounce_dy:    resd 1

watch_interval:   resd 1
watch_cmd_buf:    resb 256

; Scrollback buffer (ring buffer of lines)
SCROLL_LINES     equ 100
scroll_buf:      resb SCROLL_LINES * VGA_WIDTH * 2   ; 16000 bytes
scroll_count:    resd 1          ; how many lines stored (capped at SCROLL_LINES)
scroll_head:     resd 1          ; index of next slot to write
scroll_view:     resd 1          ; 0 = live; >0 = scrolled back N lines
live_screen:     resb VGA_SIZE   ; snapshot of current visible screen (4000 bytes)
e0_prefix:       resb 1          ; non-zero if last scancode was 0xE0
rsb_v:           resd 1          ; temp for vga_render_scrollback

; ---- Phase 1 Scripting Builtins ----

; Shell flow-control flag
sh_flow_flag:    resb 1          ; SH_FLOW_NONE/BREAK/CONTINUE/RETURN

; test builtin buffers
test_lhs_buf:    resb 256
test_op_buf:     resb 16
test_rhs_buf:    resb 256

; if builtin buffers
if_work_buf:     resb LINE_BUFFER_SIZE
if_cond_buf:     resb LINE_BUFFER_SIZE
if_body_buf:     resb LINE_BUFFER_SIZE
if_cmd_buf:      resb LINE_BUFFER_SIZE

; while builtin buffers
while_work_buf:  resb LINE_BUFFER_SIZE
while_cond_buf:  resb LINE_BUFFER_SIZE
while_body_buf:  resb LINE_BUFFER_SIZE

; for builtin buffers
for_work_buf:    resb LINE_BUFFER_SIZE
for_var_buf:     resb 64
for_list_buf:    resb LINE_BUFFER_SIZE
for_body_buf:    resb LINE_BUFFER_SIZE
for_iter_buf:    resb 256

; case builtin buffers
case_word_buf:   resb 256
case_pat_buf:    resb 256
case_body_buf:   resb LINE_BUFFER_SIZE

; cmd_which keeps the requested name here: PATH lookup uses other scratch buffers
which_name_buf:  resb 64

; Positional parameters for functions and scripts ($0..$9, $#, $*)
func_arg_buf:    resb 256
func_name_buf:   resb 64
func_argc:       resd 1
arg_save_buf:    resb 4 * (256 + 64 + 4)   ; four nesting levels
arg_save_depth:  resd 1
shell_exit_flag: resb 1                    ; set by `exit`, cleared by the prompt
shell_prev_status: resd 1                  ; $? as seen by the next command line

; `read` and `printf` scratch
printf_buf:      resb 256
printf_fmt:      resb 256
printf_args:     resb 256
printf_argp:     resd 1
read_buf:        resb 256
read_name_buf:   resb 64
read_prompt:     resb 96

; Shell help / suggestion scratch
help_arg_buf:    resb 64

; env_set_kv scratch
env_kv_buf:      resb 512

; Shell function table
SHELL_FUNC_MAX       equ 16
SHELL_FUNC_NAME_LEN  equ 64
SHELL_FUNC_BODY_LEN  equ 512
SHELL_FUNC_ENTRY_SIZE equ SHELL_FUNC_NAME_LEN + SHELL_FUNC_BODY_LEN
shell_func_table:    resb SHELL_FUNC_MAX * SHELL_FUNC_ENTRY_SIZE

; Shell function define/call scratch
func_def_name:   resb 64
func_def_body:   resb 512
func_call_name:  resb 64

; v10.0 — VFS abstraction layer tables
vfs_mount_table: resb VFS_MAX_MOUNTS * VFS_MT_SIZE
vfs_fd_table:    resb VFS_MAX_FDS * VFD_SIZE
tmpfs_table:     resb TMPFS_MAX_FILES * TMPF_ESIZE
proc_scratch_buf: resb 512

; v10.0 — HBFS v3 sector scratch buffer (used by hbfs_flush_dir_entry)
hbfs_sector_rw_buf: resb 512

; Alternate streams (kernel/stream.inc): the composed "<base>:<stream>" name,
; the "<base>:" prefix a sweep scans for, the rename destination, and the
; suffix a rename carries over.
stream_name_buf:    resb 256
stream_name2_buf:   resb 256
stream_new_buf:     resb 256
stream_suffix_buf:  resb 80
stream_verb_buf:    resb 16
stream_arg1_buf:    resb 200
stream_arg2_buf:    resb 72


; Set once the C-built kernel module accepts the host table (kernel/cmod.inc).
cmod_ready:      resd 1

; The floating-point self-test's two stand-in images and its scratch space
; (kernel/sched.inc, fpu_selftest).
align 16
fpu_selftest_image_a: resb FPU_AREA_SIZE
align 16
fpu_selftest_image_b: resb FPU_AREA_SIZE
align 16
fpu_selftest_vec:     resb 16
align 16
fpu_selftest_got_vec: resb 16
align 16
fpu_selftest_zero:    resb 16
fpu_selftest_int:     resd 1
fpu_selftest_got_int: resd 1
fpu_selftest_expect:  resd 1

;=======================================================================
; The executive (M1) - object manager storage
;
; Layouts and constants are in kernel/object.inc; this is the memory. Caches
; are registered by kmem_init from the same constants, so a size change moves
; both together.
;=======================================================================
; Deferred procedure calls (kernel/dpc.inc)
dpc_head:           dd 0
dpc_tail:           dd 0
dpc_overflow:       dd 0
dpc_trace:          dd 0
dpc_slots:          times DPC_MAX dd 0

obj_wait_one_handle: dd 0
cache_object:       dd 0
cache_security:     dd 0
cache_waiter:       dd 0
cache_waitset:      dd 0

obj_root:           dd 0
obj_kernelobjects:  dd 0
obj_rpccontrol:     dd 0
obj_devices:        dd 0
obj_sessions:       dd 0
obj_session0:       dd 0
obj_session1:       dd 0
obj_base0:          dd 0
obj_lobby:          dd 0

obj_total_live:     dd 0
obj_owner_live:     resd MAX_TASKS    ; live objects charged to each task slot
obj_type_live:      times OBJ_T_COUNT dd 0
obj_type_peak:      times OBJ_T_COUNT dd 0
obj_audit_last:     dd 0

obj_name_buf:       resb OBJ_NAME_MAX + 1
obj_parent_buf:     resb OBJ_NAME_MAX + 1
obj_leaf_buf:       resb OBJ_NAME_MAX + 1


bss_end:

;=======================================================================
; C module slot
;
; A C subsystem is linked before it is assembled into this image, so it needs
; an address to be linked at, and that address is not known until the assembler
; has laid out everything above it. The Makefile therefore assembles the kernel
; once without the blob to measure where this slot lands, links the C module at
; that address, and assembles again with -DCMOD_ADDR set to it. The guard below
; stops a stale address turning into a kernel that calls the wrong bytes.
;
; The slot sits after the BSS so neither the blob's size nor its contents can
; move anything the kernel refers to.
;
; -DCMOD_ABSENT builds the same kernel without the blob, which is what the
; measuring pass and the ELF symbol build use. The label still resolves there -
; to the end of the image, where the first word is zero rather than 'CMOD' - so
; the code above it is byte-for-byte identical in both builds and the
; measurement is exact.
;=======================================================================
%ifdef CMOD_ABSENT
cmod_blob equ bss_end
%else
%ifndef CMOD_ADDR
    %error "CMOD_ADDR is not set - build the kernel through the Makefile"
%endif
; NASM's TIMES and %if want a scalar expression, and a label with ORG is not
; one; $ - $$ is the offset from the start of the image, which is.
%assign CMOD_OFF (CMOD_ADDR - 0x00100000)
%if (($ - $$) > CMOD_OFF)
    %error "the kernel has grown past the C module slot - rebuild through the Makefile"
%endif
        times (CMOD_OFF - ($ - $$)) db 0
cmod_blob:
        incbin "c/build/kmod.bin"
%if (($ - $$) > (CMOD_OFF + 0x20000))
    %error "the C module is larger than its 128 KB slot"
%endif
%endif ; CMOD_ABSENT
