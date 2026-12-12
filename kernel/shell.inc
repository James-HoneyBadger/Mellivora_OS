;=======================================================================
; COMMAND SHELL
;=======================================================================

;-----------------------------------------------------------------------
; shell_print_prompt - draw "Lair:<cwd>> "
;
; The accent after the path is red when the previous command failed, which is
; the only signal a script-free user gets that a command returned nonzero.
; The prompt text itself never changes, so tests and scripts are unaffected.
;-----------------------------------------------------------------------
shell_print_prompt:
        ; Say once, on COM1, that the machine is ready for a command. A harness
        ; that types before this point loses the line, and a lost line looks
        ; exactly like a machine that has stopped answering - which is the one
        ; conclusion a soak test must never draw by accident.
        cmp byte [shell_announced], 0
        jne .spp_after_announce
        mov byte [shell_announced], 1
        push esi
        mov esi, msg_shell_ready
        call serial_print
        pop esi
.spp_after_announce:
        mov byte [vga_color], COLOR_PROMPT
        mov esi, shell_prompt_pre
        call vga_print
        mov edi, path_search_buf
        call build_cwd_path
        mov esi, path_search_buf
        call vga_print
        cmp dword [shell_last_status], 0
        je .spp_ok
        call vga_set_error
        jmp .spp_post
.spp_ok:
        mov byte [vga_color], COLOR_PROMPT
.spp_post:
        mov esi, shell_prompt_post
        call vga_print
        call vga_reset_color
        ; Remember where the prompt ended. A task that runs while the shell is
        ; idle may print, and the prompt on screen is then stale; comparing the
        ; cursor against this is how that is noticed without guessing.
        mov eax, [vga_cursor_x]
        mov [shell_cursor_x], eax
        mov eax, [vga_cursor_y]
        mov [shell_cursor_y], eax
        ret

;-----------------------------------------------------------------------
; shell_repaint_if_stale - put a fresh prompt at the cursor if one is needed
;
; Reached at the top of the idle read loop, which is the only place the shell
; hands the machine to a task. A task that printed while it had the machine -
; a service's first line, a background program's output - leaves the prompt
; that is on screen behind the text, and typing would continue after it.
;
; Nothing is drawn when the cursor has not moved, so a service that only
; sleeps costs no output at all. Repainting once per *change* is also what
; keeps a long-running service from filling the screen with prompts, which is
; what jumping into the command-completion path used to do twice a second.
;-----------------------------------------------------------------------
shell_repaint_if_stale:
        pushad
        mov eax, [vga_cursor_x]
        cmp eax, [shell_cursor_x]
        jne .sris_stale
        mov eax, [vga_cursor_y]
        cmp eax, [shell_cursor_y]
        je .sris_done
.sris_stale:
        ; A task stopped mid-line: start the prompt on a line of its own, or it
        ; would appear glued to whatever the task printed.
        cmp dword [vga_cursor_x], 0
        je .sris_prompt
        mov al, 0x0A
        call vga_putchar
.sris_prompt:
        call shell_print_prompt
.sris_done:
        popad
        ret

;-----------------------------------------------------------------------
; shell_idle - where a parked task hands the machine back to the shell
;
; Reached from sched_park_self by a jump, not a call: the task's kernel stack
; is saved in its TCB, so this starts on the shell's own stack with an empty
; command line - the state the dispatch hook above requires.
;-----------------------------------------------------------------------
shell_idle:
        mov esp, KERNEL_STACK
        mov edi, line_buffer            ; cursor pointer, as at .prompt_ready
        xor ecx, ecx
        mov dword [line_len], 0
        mov byte [shell_from_park], 1
        jmp shell_main.read_loop

shell_main:
        mov esp, KERNEL_STACK

        ; If control returned from Burrows, force one final console reset
        ; here after the GUI has fully unwound.
        cmp byte [vbe_restore_pending], 1
        jne .shell_console_ready
        mov byte [vbe_restore_pending], 0
        call vbe_restore_text
        call vga_init
.shell_console_ready:

        call vga_reset_color
        mov eax, [program_exit_code]
        mov [shell_last_status], eax

        ; Print elapsed time if "time <cmd>" was active
        cmp byte [time_active], 1
        jne .no_time_report
        call shell_print_elapsed
.no_time_report:

        ; Re-launch parent program if child was exec'd from user-mode
        cmp byte [parent_active], 0
        je .no_parent_resume
        mov byte [parent_active], 0
        mov esi, parent_prog_name
        call cmd_exec_program
        ; If exec fails, fall through to normal shell prompt
.no_parent_resume:

        ; Resume batch script if interrupted by external program exit
        cmp byte [batch_running], 1
        jne .no_batch_resume
        mov esi, batch_script_buf
        add esi, [batch_resume_pos]
        call batch_run_loop
.no_batch_resume:

        ; Continue pending && / || chain left by an external program
        cmp byte [cond_pending_buf], 0
        je .no_cond_pending
        movzx eax, byte [cond_pending_op]
        mov esi, cond_pending_buf
        mov edi, line_buffer
        call str_copy
        mov byte [cond_pending_buf], 0
        mov byte [cond_pending_op], 0
        cmp al, '&'
        jne .cp_check_or
        cmp dword [shell_last_status], 0
        jne .no_cond_pending        ; && and previous failed: skip
        jmp .cp_exec
.cp_check_or:
        cmp al, '|'
        jne .cp_exec
        cmp dword [shell_last_status], 0
        je .no_cond_pending         ; || and previous succeeded: skip
.cp_exec:
        mov esi, line_buffer
        call shell_parse_cmd
.no_cond_pending:

        ; Set default PATH
        mov esi, default_path
        call env_set_str

        ; Show MOTD on first boot
        cmp byte [boot_motd_shown], 0
        jne .no_motd
        mov byte [boot_motd_shown], 1
        call vga_clear
        mov esi, banner_str
        call vga_print_color_bytes
        call vga_set_info
        mov esi, motd_str
        call vga_print

        ; What the firmware says this machine is. Printed here, before the
        ; first prompt, because a machine with more than one CPU interrupts
        ; nowhere this kernel can hear yet.
        call acpi_print_banner
        call acpi_print_serial

        ; Print boot time
        mov esi, msg_boot_time
        call vga_print
        mov eax, [tick_count]
        xor edx, edx
        mov ebx, PIT_HZ
        div ebx                 ; EAX = whole seconds, EDX = remainder
        push edx
        call vga_print_dec
        mov al, '.'
        call vga_putchar
        pop eax
        ; Convert remainder to centiseconds: rem * 100 / PIT_HZ
        imul eax, 100
        xor edx, edx
        mov ebx, PIT_HZ
        div ebx
        cmp eax, 10
        jge .bt_no_pad
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.bt_no_pad:
        call vga_print_dec
        mov esi, msg_boot_suf
        call vga_print

        call vga_reset_color

        ; Emit a machine-readable marker on COM1 now that the shell is up.
        ; tests/test_boot.sh greps for this to detect a successful boot.
        ; serial_print preserves all registers (pushad/popad).
        mov esi, msg_boot_ok
        call serial_print
.no_motd:

        ; The boot menu's Install / Diagnostics choices arrive as a one-shot
        ; request: run the matching command once, then fall into the prompt.
        call shell_auto_boot

.prompt:
        ; `exit` from the prompt has nothing to leave: say what to use instead.
        cmp byte [shell_exit_flag], 0
        je .prompt_ready
        mov byte [shell_exit_flag], 0
        call vga_set_dim
        mov esi, msg_exit_hint
        call vga_print
        call vga_reset_color
.prompt_ready:
        ; Both a builtin and a program arrive here when the command is done, so
        ; this is where a remote console command's output stops being captured.
        call console_capture_done
        mov byte [shell_from_park], 0   ; a command just finished: tasks first
        call shell_print_prompt

        ; Reset history browsing position
        mov eax, [hist_count]
        mov [hist_browse], eax
        mov byte [alias_expanding], 0   ; Reset alias expansion guard

        ; Read command line
        mov edi, line_buffer
        xor ecx, ecx           ; Character count
        mov dword [line_len], 0 ; Total chars in buffer (tracks end past cursor)

        ; On first boot, flush stale PS/2 data from the keyboard buffer.
        ; The 8042 controller may deliver delayed bytes after sti that
        ; the IRQ1 handler stores before the shell is ready to read.
        cmp byte [boot_kb_flushed], 0
        jne .read_loop
        mov byte [boot_kb_flushed], 1
        ; Drain any remaining 8042 output buffer bytes. Bounded: a machine
        ; with the i8042 controller disabled (the UTM topology) makes port 0x64
        ; read 0xFF forever, so an unbounded drain would never reach the shell.
.boot_drain:
        mov ecx, 16
.boot_drain_loop:
        in al, 0x64
        test al, 1
        jz .boot_drain_done
        in al, 0x60
        dec ecx
        jnz .boot_drain_loop
.boot_drain_done:
        xor ecx, ecx            ; the character count stays zero
        mov dword [kb_read_idx], 0
        mov dword [kb_write_idx], 0

.read_loop:
        ; At a clean prompt the shell has no context worth keeping, so this is
        ; where a task gets the machine. Two orders are needed:
        ;
        ;   - after a command, a task runs first: a server the user just
        ;     started is listening before the next command reaches it;
        ;   - after a parked task handed the machine back, input is polled
        ;     first, so typing stays responsive while a server runs in the
        ;     background.
        cmp ecx, 0
        jne .read_wait
        cmp dword [line_len], 0
        jne .read_wait
        call shell_repaint_if_stale
        call svc_tick
        call share_server_poll          ; answer a waiting share client
        call ssh_server_poll            ; answer a waiting SSH client
        ; A remote console answer goes out here, and a queued command runs
        ; here: the shell is the only context that can execute one, and an
        ; empty prompt is the only moment it can be taken from the machine.
        call console_flush
        call console_take
        jc .execute
        cmp byte [shell_from_park], 0
        jne .read_idle_poll
        mov byte [shell_from_park], 1
        call sched_start_ready          ; returns if no task is ready
.read_idle_poll:
        call kb_pollchar
        or al, al
        jnz .read_dispatch
        call sched_start_ready          ; another slice for a parked task
        call kb_pollchar
        or al, al
        jnz .read_dispatch
        hlt                             ; nothing to do: wait for an interrupt
        jmp .read_loop
.read_wait:
        call kb_getchar
.read_dispatch:

        cmp al, 0x0D            ; Enter?
        je .execute
        cmp al, 0x0A            ; Linefeed?
        je .execute
        cmp al, 0x08            ; Backspace?
        je .backspace
        cmp al, 0x7F            ; Delete (also backspace on some terms)?
        je .backspace
        cmp al, KEY_UP          ; Up arrow - history prev
        je .hist_up
        cmp al, KEY_DOWN        ; Down arrow - history next
        je .hist_down
        cmp al, KEY_LEFT        ; Left arrow - move cursor left
        je .cursor_left
        cmp al, KEY_RIGHT       ; Right arrow - move cursor right
        je .cursor_right
        cmp al, TAB_KEY         ; Tab - auto-complete
        je .tab_complete
        cmp al, CTRL_C_CODE     ; Ctrl+C - cancel
        je .ctrl_c

        ; v4.0: Enhanced line editing shortcuts
        cmp al, 0x01            ; Ctrl+A - move to beginning of line
        je .ctrl_a
        cmp al, 0x05            ; Ctrl+E - move to end of line
        je .ctrl_e
        cmp al, 0x0B            ; Ctrl+K - kill from cursor to end of line
        je .ctrl_k
        cmp al, 0x15            ; Ctrl+U - kill from cursor to beginning of line
        je .ctrl_u
        cmp al, 0x17            ; Ctrl+W - delete previous word
        je .ctrl_w
        cmp al, 0x0C            ; Ctrl+L - clear screen, redraw prompt
        je .ctrl_l
        cmp al, 0x04            ; Ctrl+D - delete character at cursor
        je .delete_forward

        ; Store character if buffer not full
        cmp ecx, LINE_BUFFER_SIZE - 1
        jge .read_loop
        push eax
        mov edx, [line_len]
        lea esi, [line_buffer + edx]
.insert_shift:
        cmp edx, ecx
        je .insert_ready
        mov bl, [esi - 1]
        mov [esi], bl
        dec esi
        dec edx
        jmp .insert_shift
.insert_ready:
        pop eax
        mov [edi], al
        inc ecx
        inc dword [line_len]    ; Keep total-length tracker in sync
        call vga_putchar
        inc edi
        call .redraw_tail
        jmp .read_loop

.redraw_tail:
        mov edx, [line_len]
        sub edx, ecx
        mov esi, edi
        push edx
.redraw_tail_chars:
        cmp edx, 0
        je .redraw_tail_back
        mov al, [esi]
        inc esi
        call vga_putchar
        dec edx
        jmp .redraw_tail_chars
.redraw_tail_back:
        pop edx
.redraw_tail_back_loop:
        cmp edx, 0
        je .redraw_tail_done
        call vga_cursor_left_preserve
        dec edx
        jmp .redraw_tail_back_loop
.redraw_tail_done:
        ret

.redraw_tail_clear:
        ; Redraw the suffix, erase its former last cell, then restore cursor.
        mov edx, [line_len]
        sub edx, ecx
        mov esi, edi
.redraw_clear_chars:
        test edx, edx
        jz .redraw_clear_blank
        lodsb
        call vga_putchar
        dec edx
        jmp .redraw_clear_chars
.redraw_clear_blank:
        mov al, ' '
        call vga_putchar
        mov edx, [line_len]
        sub edx, ecx
        inc edx
.redraw_tail_clear_loop:
        cmp edx, 0
        je .redraw_tail_clear_done
        call vga_cursor_left_preserve
        dec edx
        jmp .redraw_tail_clear_loop
.redraw_tail_clear_done:
        ret

; v4.0: Ctrl+A - cursor to beginning of line (visually backspace to prompt)
.ctrl_a:
.cursor_home:
        or ecx, ecx
        jz .read_loop
.ctrl_a_loop:
        cmp ecx, 0
        je .read_loop
        push ecx
        call vga_cursor_left_preserve
        pop ecx
        dec edi
        dec ecx
        jmp .ctrl_a_loop

; v4.0: Ctrl+E - cursor to end (no-op in simple append mode, but redraws line)
.ctrl_e:
.cursor_end:
        mov edx, [line_len]
        sub edx, ecx
        jz .read_loop
.cursor_end_loop:
        mov al, [edi]
        inc edi
        inc ecx
        call vga_putchar
        dec edx
        jnz .cursor_end_loop
        jmp .read_loop

.cursor_left:
        or ecx, ecx
        jz .read_loop
        dec edi
        dec ecx
        call vga_cursor_left_preserve
        jmp .read_loop

.cursor_right:
        cmp ecx, [line_len]
        jge .read_loop
        mov al, [edi]
        inc edi
        inc ecx
        call vga_putchar
        jmp .read_loop

.delete_forward:
        cmp ecx, [line_len]
        jge .read_loop
        mov eax, [line_len]
        sub eax, ecx
        mov esi, edi
.delete_shift:
        mov bl, [esi + 1]
        mov [esi], bl
        inc esi
        dec eax
        jnz .delete_shift
        dec dword [line_len]
        call .redraw_tail_clear
        jmp .read_loop

; v4.0: Ctrl+K - kill from cursor to end of line
.ctrl_k:
        ; Compute chars after cursor: line_len - ecx
        mov eax, [line_len]
        sub eax, ecx
        jz .read_loop           ; nothing after cursor
        ; Blank them on screen (print space, then backspace)
        push eax
.ctrl_k_blank:
        push eax
        mov al, ' '
        call vga_putchar
        pop eax
        dec eax
        jnz .ctrl_k_blank
        ; Move cursor back to kill point
        pop eax
        mov eax, [line_len]
        sub eax, ecx
.ctrl_k_back:
        push eax
        mov al, 0x08
        call vga_putchar
        pop eax
        dec eax
        jnz .ctrl_k_back
        ; Null-terminate at cursor, update line_len
        mov byte [edi], 0
        mov [line_len], ecx
        jmp .read_loop

; v4.0: Ctrl+U - kill from beginning to cursor (erase whole line)
.ctrl_u:
        ; Erase ECX chars visually, then erase any chars after cursor too
        mov eax, [line_len]
        sub eax, ecx            ; chars after cursor
        push eax
        or ecx, ecx
        jz .ctrl_u_after
        call .erase_input       ; erase before-cursor chars (ECX)
.ctrl_u_after:
        pop eax
        jz .ctrl_u_done
.ctrl_u_after_blank:
        push eax
        mov al, ' '
        call vga_putchar
        pop eax
        dec eax
        jnz .ctrl_u_after_blank
        ; backspace back
        mov eax, [line_len]
        sub eax, ecx
.ctrl_u_back:
        push eax
        mov al, 0x08
        call vga_putchar
        pop eax
        dec eax
        jnz .ctrl_u_back
.ctrl_u_done:
        mov edi, line_buffer
        xor ecx, ecx
        mov dword [line_len], 0
        jmp .read_loop

; v4.0: Ctrl+W - delete previous word
.ctrl_w:
        or ecx, ecx
        jz .read_loop
        ; Skip trailing spaces
.ctrl_w_spaces:
        cmp ecx, 0
        je .ctrl_w_done
        cmp byte [edi - 1], ' '
        jne .ctrl_w_word
        dec edi
        dec ecx
        push ecx
        mov al, 0x08
        call vga_putchar
        pop ecx
        jmp .ctrl_w_spaces
.ctrl_w_word:
        ; Delete non-space characters
        cmp ecx, 0
        je .ctrl_w_done
        cmp byte [edi - 1], ' '
        je .ctrl_w_done
        dec edi
        dec ecx
        push ecx
        mov al, 0x08
        call vga_putchar
        pop ecx
        jmp .ctrl_w_word
.ctrl_w_done:
        ; Phase 1.5: keep total-length tracker in sync with the cursor.
        mov [line_len], ecx
        mov byte [edi], 0
        jmp .read_loop

; v4.0: Ctrl+L - clear screen and redraw prompt + current input
.ctrl_l:
        push ecx
        push edi
        call vga_clear
        ; Redraw prompt
        call shell_print_prompt
        ; Redraw current input
        pop edi
        pop ecx
        push ecx
        mov esi, line_buffer
        mov edx, ecx
.ctrl_l_redraw:
        cmp edx, 0
        je .ctrl_l_done
        lodsb
        push edx
        call vga_putchar
        pop edx
        dec edx
        jmp .ctrl_l_redraw
.ctrl_l_done:
        pop ecx
        jmp .read_loop

.backspace:
        or ecx, ecx
        jz .read_loop
        dec edi
        dec ecx
        call vga_cursor_left_preserve
        jmp .delete_forward

.hist_up:
        cmp dword [hist_browse], 0
        je .read_loop           ; No more history
        dec dword [hist_browse]
        jmp .hist_recall

.hist_down:
        mov eax, [hist_browse]
        cmp eax, [hist_count]
        jge .read_loop          ; Already at end
        inc dword [hist_browse]
        ; If at end, clear line
        mov eax, [hist_browse]
        cmp eax, [hist_count]
        je .hist_clear_line
        jmp .hist_recall

.tab_complete:
        call shell_tab_complete
        mov [line_len], ecx     ; cursor at end after tab-complete
        lea edi, [line_buffer + ecx]
        mov [line_len], ecx     ; cursor at end after tab-complete
        jmp .read_loop

.ctrl_c:
        ; Print ^C and cancel current input
        push esi
        mov esi, msg_ctrl_c
        call vga_print
        pop esi
        mov edi, line_buffer
        xor ecx, ecx
        mov dword [line_len], 0
        jmp .prompt

.hist_clear_line:
        ; Erase current input on screen
        call .erase_input
        mov edi, line_buffer
        xor ecx, ecx
        mov dword [line_len], 0
        jmp .read_loop

.hist_recall:
        ; Erase current input on screen
        call .erase_input
        ; Copy history entry to line_buffer
        mov eax, [hist_browse]
        shl eax, 8              ; * 256 (HIST_ENTRY_SIZE)
        lea esi, [hist_buf + eax]
        mov edi, line_buffer
        xor ecx, ecx
.hist_copy:
        lodsb
        cmp al, 0
        je .hist_copy_done
        stosb
        inc ecx
        push ecx
        call vga_putchar        ; Echo the char
        pop ecx
        jmp .hist_copy
.hist_copy_done:
        mov [line_len], ecx     ; cursor == end after recall
        jmp .read_loop

.erase_input:
        ; Erase entire visible input line regardless of cursor position.
        ; Step 1: advance to end of line (over after-cursor chars)
        push ecx
        mov eax, [line_len]
        sub eax, ecx            ; chars after cursor
        jz .ei_no_fwd
.ei_fwd:
        push eax
        mov al, ' '
        call vga_putchar        ; overwrite and advance
        pop eax
        dec eax
        jnz .ei_fwd
.ei_no_fwd:
        ; Step 2: cursor is now at end; bs-space-bs over all line_len chars
        mov ecx, [line_len]
.erase_loop:
        cmp ecx, 0
        je .erase_done
        push ecx
        mov al, 0x08
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov al, 0x08
        call vga_putchar
        pop ecx
        dec ecx
        jmp .erase_loop
.erase_done:
        pop ecx
        ret

.execute:
        mov ecx, [line_len]
        lea edi, [line_buffer + ecx]
        mov byte [edi], 0 ; Execute the full line, not just the prefix.
        mov al, 0x0A
        call vga_putchar

        ; Skip empty lines
        cmp ecx, 0
        je .prompt

        ; --- History recall: !! and !n ---
        cmp byte [line_buffer], '!'
        jne .no_hist_recall
        cmp byte [line_buffer+1], '!'
        je .recall_last
        ; Check for !n (digit)
        movzx eax, byte [line_buffer+1]
        cmp al, '0'
        jb .no_hist_recall
        cmp al, '9'
        ja .no_hist_recall
        ; Parse number from line_buffer+1
        lea esi, [line_buffer+1]
        xor eax, eax
.parse_bang_n:
        movzx edx, byte [esi]
        cmp dl, '0'
        jb .bang_n_done
        cmp dl, '9'
        ja .bang_n_done
        imul eax, 10
        sub dl, '0'
        movzx edx, dl
        add eax, edx
        inc esi
        jmp .parse_bang_n
.bang_n_done:
        ; EAX = 1-based history number
        dec eax                 ; convert to 0-based index
        cmp eax, 0
        jl .bad_hist_ref
        cmp eax, [hist_count]
        jge .bad_hist_ref
        jmp .do_recall

.recall_last:
        mov eax, [hist_count]
        dec eax
        cmp eax, 0
        jl .bad_hist_ref

.do_recall:
        ; Copy hist_buf[eax] to line_buffer
        imul eax, HIST_ENTRY_SIZE
        lea esi, [hist_buf + eax]
        mov edi, line_buffer
        xor ecx, ecx
.recall_copy:
        lodsb
        stosb
        cmp al, 0
        je .recall_show
        inc ecx
        jmp .recall_copy
.recall_show:
        ; Show the recalled command
        mov esi, line_buffer
        call vga_print
        call vga_newline
        jmp .no_hist_recall

.bad_hist_ref:
        mov esi, msg_bad_hist
        call vga_print
        jmp .prompt

.no_hist_recall:

        ; Save to history
        call shell_save_history

        ; Parse and execute command
        mov esi, line_buffer
        call shell_parse_cmd
        jmp .prompt

;---------------------------------------
; Save current line_buffer to history ring
;---------------------------------------
HIST_MAX        equ 256
HIST_ENTRY_SIZE equ 256

shell_save_history:
        pushad
        ; Shift history up if full
        mov eax, [hist_count]
        cmp eax, HIST_MAX
        jl .hist_not_full
        ; Shift entries 1..7 down to 0..6
        mov esi, hist_buf + HIST_ENTRY_SIZE
        mov edi, hist_buf
        mov ecx, (HIST_MAX - 1) * HIST_ENTRY_SIZE / 4
        rep movsd
        dec dword [hist_count]
.hist_not_full:
        ; Copy line_buffer to hist_buf[hist_count]
        mov eax, [hist_count]
        shl eax, 8              ; * 256
        lea edi, [hist_buf + eax]
        mov esi, line_buffer
        mov ecx, HIST_ENTRY_SIZE - 1
.copy_hist:
        lodsb
        stosb
        cmp al, 0
        je .copy_done
        loop .copy_hist
        mov byte [edi], 0       ; Ensure null termination
.copy_done:
        inc dword [hist_count]
        popad
        ret

;---------------------------------------
; Parse and dispatch command
; ESI = command line
;---------------------------------------
;-----------------------------------------------------------------------
; shell_line_is_control - CF set when the line is a control-flow construct.
;
; Those lines own their semicolons and their expansions: a `while` body must
; be expanded per iteration, not once when the line is read.
;-----------------------------------------------------------------------
shell_line_is_control:
        push esi
        push edi
        mov esi, line_buffer
        call skip_spaces
        mov edi, cmd_if_str
        call str_starts_with
        jc .slc_yes
        mov esi, line_buffer
        call skip_spaces
        mov edi, cmd_for_str
        call str_starts_with
        jc .slc_yes
        mov esi, line_buffer
        call skip_spaces
        mov edi, cmd_while_str
        call str_starts_with
        jc .slc_yes
        mov esi, line_buffer
        call skip_spaces
        mov edi, cmd_case_str
        call str_starts_with
        jc .slc_yes
        mov esi, line_buffer
        call skip_spaces
        mov edi, cmd_function_def_str
        call str_starts_with
        jc .slc_yes
        clc
        jmp .slc_done
.slc_yes:
        stc
.slc_done:
        pop edi
        pop esi
        ret

;-----------------------------------------------------------------------
; shell_auto_boot - run the command the boot menu chose (once)
;-----------------------------------------------------------------------
shell_auto_boot:
        cmp byte [live_boot_mode], 0
        je .sab_done
        mov al, [live_boot_mode]
        mov byte [live_boot_mode], 0
        cmp al, 1
        je .sab_install
        cmp al, 2
        je .sab_diag
.sab_done:
        ret
.sab_install:
        mov esi, auto_install_cmd
        mov edi, line_buffer
        call str_copy
        jmp .sab_run
.sab_diag:
        mov esi, auto_diag_cmd
        mov edi, line_buffer
        call str_copy
.sab_run:
        mov esi, line_buffer
        call shell_parse_cmd
        ret

shell_parse_cmd:
        ; Skip leading spaces
        call skip_spaces

        ; $? must report the command that ran before this line, so keep it
        ; before the status is cleared for the command about to run.
        mov eax, [shell_last_status]
        mov [shell_prev_status], eax
        mov dword [shell_last_status], 0
        mov byte [bg_launch_flag], 0    ; Reset background flag

        ; Expand $(...) command substitution and $((...)) arithmetic first.
        ; Control-flow lines defer that to each body execution.
        call shell_line_is_control
        jc .parse_no_cmdsubst
        call shell_expand_cmdsubst
.parse_no_cmdsubst:

        ; --- Check for trailing '&' (background job request) ---
        call shell_strip_bg_ampersand

        ; --- Semicolon separator: split on ';' and run each segment ---
        call shell_execute_semicolons
        jc .parse_done

        call shell_execute_conditionals
        jc .parse_done

        call shell_execute_pipeline
        jc .parse_done

        call shell_prepare_redirection
        jc .parse_done

        ; Expand wildcards in arguments before dispatching
        call shell_expand_globs

        mov esi, line_buffer
        call skip_spaces

        cmp byte [esi], 0
        je .parse_finish

        call shell_dispatch_core
.parse_finish:
        call shell_finish_redirection
.parse_done:
        ret

shell_status_fail:
        mov dword [shell_last_status], 1
        ret

;---------------------------------------
; shell_execute_semicolons - Split line_buffer on ';' and run each segment.
; Does NOT split on ';' inside '&&'/'||' sequences (those are handled later).
; Returns CF=1 if split occurred (caller should skip further dispatch),
;         CF=0 if no semicolon found (caller continues normally).
;---------------------------------------
shell_execute_semicolons:
        pushad
        ; Control-flow lines own their semicolons: `for ...; do ...; done` must
        ; reach the construct with its separators intact, so do not split them.
        call shell_line_is_control
        jc .ses_none

        ; Scan for ';' not inside quotes, not part of &&/||
        mov esi, line_buffer
.ses_scan:
        mov al, [esi]
        test al, al
        jz .ses_none
        cmp al, ';'
        je .ses_found
        inc esi
        jmp .ses_scan
.ses_none:
        popad
        clc
        ret
.ses_found:
        ; Copy line_buffer to semi_work_buf
        mov esi, line_buffer
        mov edi, semi_work_buf
        call str_copy
        mov byte [ses_running], 1
        mov esi, semi_work_buf
.ses_stage:
        call skip_spaces
        cmp byte [esi], 0
        je .ses_done

        ; Find next ';'
        mov edi, esi
.ses_find:
        mov al, [esi]
        test al, al
        jz .ses_last
        cmp al, ';'
        je .ses_split
        inc esi
        jmp .ses_find
.ses_split:
        mov byte [esi], 0
        mov ebx, esi
        inc ebx                 ; ebx = start of remainder
        jmp .ses_exec
.ses_last:
        xor ebx, ebx            ; no more segments

.ses_exec:
        ; Copy segment to line_buffer and run it
        push esi
        push ebx
        mov esi, edi
        call skip_spaces
        cmp byte [esi], 0
        je .ses_next
        mov edi, line_buffer
        call str_copy
        call shell_execute_conditionals
        jc .ses_next2
        call shell_execute_pipeline
        jc .ses_next2
        call shell_prepare_redirection
        jc .ses_next2
        call shell_expand_globs
        mov esi, line_buffer
        call skip_spaces
        cmp byte [esi], 0
        je .ses_next2
        call shell_dispatch_core
        call shell_finish_redirection
.ses_next2:
.ses_next:
        pop ebx
        pop esi
        cmp ebx, 0
        je .ses_done
        mov esi, ebx
        jmp .ses_stage

.ses_done:
        popad
        stc
        ret

ses_running: db 0

;---------------------------------------
; shell_print_elapsed - Print elapsed time since time_start_ticks
; Output: "real 1.23s" format (seconds with 2 decimal places)
;---------------------------------------
shell_print_elapsed:
        pushad
        mov byte [time_active], 0

        ; Calculate elapsed ticks
        mov eax, [tick_count]
        sub eax, [time_start_ticks]

        ; Convert ticks to centiseconds: ticks * 100 / PIT_HZ
        ; Since PIT_HZ=100, ticks already ARE centiseconds (10ms each)
        mov ecx, eax            ; ECX = centiseconds total

        ; Print prefix
        mov esi, msg_elapsed
        call vga_print

        ; Print whole seconds: centiseconds / 100
        mov eax, ecx
        xor edx, edx
        mov ebx, 100
        div ebx                 ; EAX = seconds, EDX = remainder
        push edx
        call vga_print_dec

        ; Print decimal point
        mov esi, msg_dot
        call vga_print

        ; Print fractional part (2 digits, zero-padded)
        pop eax                 ; remainder (0-99)
        cmp eax, 10
        jge .no_pad
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.no_pad:
        call vga_print_dec

        ; Print "s\n"
        mov esi, msg_s_nl
        call vga_print

        popad
        ret

;---------------------------------------
; shell_expand_globs - Pre-process line_buffer to expand
; wildcard arguments (* and ?) against directory entries.
;
; Copies the command name (first token) unchanged, then for
; each subsequent token, if it contains * or ?, expands it by
; matching against the current directory listing.
; Result is written back to line_buffer.
; If a glob matches nothing, the literal pattern is kept (POSIX).
;---------------------------------------
shell_expand_globs:
        pushad

        ; Skip if line_buffer is empty
        mov esi, line_buffer
        cmp byte [esi], 0
        je .seg_done

        ; Quick check: does line_buffer contain any wildcard chars at all?
        push esi
        mov esi, line_buffer
        call str_has_wildcards
        pop esi
        jnc .seg_done           ; No wildcards — nothing to do

        ; Load current directory for matching
        call hbfs_load_root_dir
        jc .seg_done            ; On error, skip expansion

        ; EDI -> output buffer (expand_buf)
        mov edi, expand_buf
        mov esi, line_buffer

        ; Copy command name (first token) as-is
        call skip_spaces
.seg_copy_cmd:
        lodsb
        cmp al, 0
        je .seg_finish
        cmp al, ' '
        je .seg_cmd_done
        stosb
        jmp .seg_copy_cmd
.seg_cmd_done:
        stosb                   ; Copy the space

        ; Process arguments
.seg_next_arg:
        ; Skip spaces
        cmp byte [esi], ' '
        jne .seg_check_arg
        movsb
        jmp .seg_next_arg

.seg_check_arg:
        cmp byte [esi], 0
        je .seg_finish

        ; Extract token into glob_token_buf
        push edi
        mov edi, glob_token_buf
        xor ecx, ecx
.seg_tok:
        mov al, [esi + ecx]
        cmp al, 0
        je .seg_tok_end
        cmp al, ' '
        je .seg_tok_end
        mov [edi + ecx], al
        inc ecx
        cmp ecx, 255
        jb .seg_tok
.seg_tok_end:
        mov byte [edi + ecx], 0
        pop edi                 ; Restore output pointer

        ; Does this token have wildcards?
        push esi
        mov esi, glob_token_buf
        call str_has_wildcards
        pop esi
        jnc .seg_copy_literal   ; No wildcards — copy as-is

        ; Expand against directory entries
        push esi
        mov dword [.seg_match_count], 0
        mov ebp, hbfs_dir_buf
        push edi                ; Save output pointer
        call hbfs_get_max_entries
        mov edx, eax            ; EDX = max entries

.seg_dir_loop:
        cmp edx, 0
        je .seg_dir_done
        cmp byte [ebp + DIRENT_TYPE], FTYPE_FREE
        je .seg_dir_next
        cmp byte [ebp + DIRENT_TYPE], FTYPE_STREAM
        je .seg_dir_next        ; a stream goes when its file does

        ; Match this entry name against pattern
        push esi
        push edi
        mov esi, glob_token_buf ; pattern
        mov edi, ebp            ; candidate = entry name (at start of dirent)
        call wildcard_match
        pop edi
        pop esi
        jnc .seg_dir_next

        ; Match! Append filename to output
        pop edi                 ; Restore output pointer
        ; Add space separator if not first match
        cmp dword [.seg_match_count], 0
        je .seg_no_sep
        mov al, ' '
        stosb
.seg_no_sep:
        ; Copy entry name
        push esi
        lea esi, [ebp]          ; Entry name at start of dirent
.seg_cp_name:
        lodsb
        cmp al, 0
        je .seg_cp_name_done
        stosb
        jmp .seg_cp_name
.seg_cp_name_done:
        pop esi
        inc dword [.seg_match_count]
        push edi                ; Save output pointer again

.seg_dir_next:
        add ebp, HBFS_DIR_ENTRY_SIZE
        dec edx
        jmp .seg_dir_loop

.seg_dir_done:
        pop edi                 ; Restore output pointer
        pop esi                 ; Restore line_buffer pointer

        ; If no matches, copy the literal glob pattern
        cmp dword [.seg_match_count], 0
        je .seg_copy_literal

        ; Skip past the token in source
        add esi, ecx            ; ECX still = token length
        jmp .seg_next_arg

.seg_copy_literal:
        ; Copy token as-is (no matches or no wildcards)
.seg_lit:
        lodsb
        cmp al, 0
        je .seg_finish
        cmp al, ' '
        je .seg_lit_space
        stosb
        jmp .seg_lit
.seg_lit_space:
        stosb
        jmp .seg_next_arg

.seg_finish:
        mov byte [edi], 0

        ; Copy expanded result back into line_buffer
        mov esi, expand_buf
        mov edi, line_buffer
        mov ecx, LINE_BUFFER_SIZE - 1
.seg_copy_back:
        lodsb
        stosb
        test al, al
        jz .seg_done
        dec ecx
        jnz .seg_copy_back
        mov byte [edi], 0

.seg_done:
        popad
        ret

.seg_match_count: dd 0

;---------------------------------------
; shell_expand_cmdsubst
; Expand $((expr)) arithmetic and $(cmd) command substitution in line_buffer.
; Scans for '$(' patterns, evaluates them, and splices results in-place.
;---------------------------------------
shell_expand_cmdsubst:
        pushad
        ; Copy line_buffer to expand_buf as working copy
        mov esi, line_buffer
        mov edi, expand_buf
        mov ecx, LINE_BUFFER_SIZE
        rep movsb
        ; Write result back to line_buffer using expand_buf as source
        mov esi, expand_buf
        mov edi, line_buffer
        xor ecx, ecx            ; ECX = write position in line_buffer
.ecs_scan:
        mov al, [esi]
        test al, al
        jz .ecs_finish
        cmp al, '$'
        jne .ecs_pass
        ; $? — last exit code
        cmp byte [esi + 1], '?'
        jne .ecs_not_question
        add esi, 2
        push esi
        mov eax, [shell_prev_status]
        call vga_dec_to_str
        mov esi, dec_str_buf
.ecs_q_splice:
        lodsb
        test al, al
        jz .ecs_q_done
        mov [edi + ecx], al
        inc ecx
        jmp .ecs_q_splice
.ecs_q_done:
        pop esi
        jmp .ecs_scan
.ecs_not_question:
        cmp byte [esi + 1], '('
        jne .ecs_pass
        ; Found '$(' — check for '$(('
        cmp byte [esi + 2], '('
        je .ecs_arith

        ; ------- Command substitution: $( cmd ) -------
        add esi, 2              ; Skip '$('
        ; Extract inner command up to matching ')'
        push edi
        push ecx
        mov edi, cmd_sub_work
        xor ecx, ecx
.ecs_cs_extract:
        mov al, [esi]
        test al, al
        jz .ecs_cs_unbalanced
        cmp al, ')'
        je .ecs_cs_extracted
        mov [edi + ecx], al
        inc ecx
        inc esi
        cmp ecx, LINE_BUFFER_SIZE - 1
        jb .ecs_cs_extract
.ecs_cs_extracted:
        inc esi                 ; Skip the ')'
        mov byte [edi + ecx], 0
        ; Execute command, capturing stdout to cmd_sub_buf
        push esi
        push edi
        ; Save redirection state
        push dword [stdout_redir_len]
        push eax                ; save EAX
        movzx eax, byte [stdout_redir_active]
        push eax
        ; Enable capture to cmd_sub_buf
        mov byte [stdout_redir_active], 1
        mov dword [stdout_redir_len], 0
        ; Copy inner command to line_buffer and run it
        mov esi, cmd_sub_work
        mov edi, line_buffer
        call str_copy
        ; Run inner command (non-recursive: use batch dispatch)
        call shell_dispatch_core
        call shell_finish_redirection
        ; Grab captured output length
        mov ecx, [stdout_redir_len]
        ; Restore redirection state
        pop eax
        mov [stdout_redir_active], al
        pop eax
        mov [stdout_redir_len], eax
        pop edi                 ; cmd_sub_work pointer (no longer needed)
        pop esi                 ; resume scan ESI
        ; Strip trailing newlines from captured output (cmd_sub_buf)
        push esi
        mov esi, redir_out_buf
        ; ECX = captured length
        test ecx, ecx
        jz .ecs_cs_empty
.ecs_strip_nl:
        cmp ecx, 0
        je .ecs_cs_copy_done
        mov al, [esi + ecx - 1]
        cmp al, 0x0A
        je .ecs_strip_nl_dec
        cmp al, 0x0D
        je .ecs_strip_nl_dec
        jmp .ecs_cs_copy_done
.ecs_strip_nl_dec:
        dec ecx
        jmp .ecs_strip_nl
.ecs_cs_copy_done:
        ; Copy to cmd_sub_buf
        push ecx
        mov edi, cmd_sub_buf
        push esi
        cld
        rep movsb
        mov byte [edi], 0
        pop esi
        pop ecx
.ecs_cs_empty:
        pop esi                 ; resume scan ESI (already past ')')
        pop ecx                 ; restore write position
        pop edi                 ; restore write pointer
        ; Splice captured output into output stream
        push esi
        mov esi, cmd_sub_buf
.ecs_cs_splice:
        lodsb
        test al, al
        jz .ecs_cs_splice_done
        mov [edi + ecx], al
        inc ecx
        jmp .ecs_cs_splice
.ecs_cs_splice_done:
        pop esi
        jmp .ecs_scan

.ecs_cs_unbalanced:
        ; Unbalanced $(, just pass through
        pop ecx
        pop edi
        sub esi, 2              ; back to '$'
        jmp .ecs_pass

        ; ------- Arithmetic expansion: $(( expr )) -------
.ecs_arith:
        add esi, 3              ; Skip '$(('
        ; Find closing '))'
        push edi
        push ecx
        mov edi, cmd_sub_work
        xor ecx, ecx
.ecs_ae_extract:
        mov al, [esi]
        test al, al
        jz .ecs_ae_unbalanced
        cmp al, ')'
        jne .ecs_ae_more
        cmp byte [esi + 1], ')'
        je .ecs_ae_extracted
.ecs_ae_more:
        mov [edi + ecx], al
        inc ecx
        inc esi
        cmp ecx, LINE_BUFFER_SIZE - 1
        jb .ecs_ae_extract
.ecs_ae_extracted:
        add esi, 2              ; Skip '))'
        mov byte [edi + ecx], 0
        ; Evaluate arithmetic expression from cmd_sub_work
        push esi
        mov esi, cmd_sub_work
        call shell_eval_arith   ; EAX = result
        pop esi
        pop ecx
        pop edi
        ; Convert EAX to decimal string and write into output
        push esi
        push eax
        call vga_dec_to_str     ; ESI = scratch, result in dec_str_buf
        mov esi, dec_str_buf
.ecs_ae_splice:
        lodsb
        test al, al
        jz .ecs_ae_splice_done
        mov [edi + ecx], al
        inc ecx
        jmp .ecs_ae_splice
.ecs_ae_splice_done:
        pop eax
        pop esi
        jmp .ecs_scan

.ecs_ae_unbalanced:
        pop ecx
        pop edi
        sub esi, 3
        jmp .ecs_pass

.ecs_pass:
        mov al, [esi]
        mov [edi + ecx], al
        inc ecx
        inc esi
        jmp .ecs_scan

.ecs_finish:
        mov byte [edi + ecx], 0
        popad
        ret

;---------------------------------------
; shell_eval_arith - Evaluate a simple arithmetic expression
; ESI = pointer to null-terminated expression (with whitespace allowed)
; Returns: EAX = integer result
; Supports: integers, +, -, *, /, % with proper precedence
;---------------------------------------
shell_eval_arith:
        push esi
        push ebx
        push ecx
        push edx
        call .sea_expr
        pop edx
        pop ecx
        pop ebx
        pop esi
        ret

.sea_skip_ws:
        cmp byte [esi], ' '
        je .sea_skip_ws_do
        cmp byte [esi], 9
        je .sea_skip_ws_do
        ret
.sea_skip_ws_do:
        inc esi
        jmp .sea_skip_ws

; parse_expr: parse addition / subtraction
.sea_expr:
        call .sea_term          ; EAX = left
.sea_expr_loop:
        call .sea_skip_ws
        mov bl, [esi]
        cmp bl, '+'
        je .sea_add
        cmp bl, '-'
        je .sea_sub
        ret
.sea_add:
        inc esi
        push eax
        call .sea_term
        pop ecx
        add eax, ecx
        jmp .sea_expr_loop
.sea_sub:
        inc esi
        push eax
        call .sea_term
        xchg eax, [esp]         ; swap: stack=term result, eax=left
        sub eax, [esp]
        add esp, 4
        jmp .sea_expr_loop

; parse_term: parse multiplication / division / modulo
.sea_term:
        call .sea_primary       ; EAX = left
.sea_term_loop:
        call .sea_skip_ws
        mov bl, [esi]
        cmp bl, '*'
        je .sea_mul
        cmp bl, '/'
        je .sea_div
        cmp bl, '%'
        je .sea_mod
        ret
.sea_mul:
        inc esi
        push eax
        call .sea_primary
        pop ecx
        imul eax, ecx
        jmp .sea_term_loop
.sea_div:
        inc esi
        push eax
        call .sea_primary
        mov ecx, eax            ; divisor
        pop eax                 ; dividend
        test ecx, ecx
        jz .sea_div_zero
        cdq
        idiv ecx
        jmp .sea_term_loop
.sea_div_zero:
        xor eax, eax
        jmp .sea_term_loop
.sea_mod:
        inc esi
        push eax
        call .sea_primary
        mov ecx, eax
        pop eax
        test ecx, ecx
        jz .sea_mod_zero
        cdq
        idiv ecx
        mov eax, edx            ; remainder
        jmp .sea_term_loop
.sea_mod_zero:
        xor eax, eax
        jmp .sea_term_loop

; parse_primary: parse number or parenthesized expression
.sea_primary:
        call .sea_skip_ws
        mov bl, [esi]
        cmp bl, '('
        je .sea_paren
        cmp bl, '-'
        je .sea_unary_neg
        ; A name resolves to its environment value, so $((N + 1)) works.
        cmp bl, 'A'
        jb .sea_maybe_digit
        cmp bl, 'Z'
        jbe .sea_varname
.sea_maybe_digit:
        cmp bl, 'a'
        jb .sea_maybe_underscore
        cmp bl, 'z'
        jbe .sea_varname
.sea_maybe_underscore:
        cmp bl, '_'
        je .sea_varname
        ; Parse decimal number
        xor eax, eax
.sea_digits:
        mov bl, [esi]
        cmp bl, '0'
        jb .sea_prim_done
        cmp bl, '9'
        ja .sea_prim_done
        imul eax, 10
        sub bl, '0'
        movzx ecx, bl
        add eax, ecx
        inc esi
        jmp .sea_digits
.sea_prim_done:
        ret
.sea_varname:
        push edi
        mov edi, env_name_buf
.sea_vn_cp:
        mov bl, [esi]
        cmp bl, 'A'
        jb .sea_vn_low
        cmp bl, 'Z'
        jbe .sea_vn_take
.sea_vn_low:
        cmp bl, 'a'
        jb .sea_vn_us
        cmp bl, 'z'
        jbe .sea_vn_take
.sea_vn_us:
        cmp bl, '_'
        je .sea_vn_take
        cmp bl, '0'
        jb .sea_vn_end
        cmp bl, '9'
        ja .sea_vn_end
.sea_vn_take:
        mov [edi], bl
        inc edi
        inc esi
        jmp .sea_vn_cp
.sea_vn_end:
        mov byte [edi], 0
        pop edi
        push esi
        mov esi, env_name_buf
        call env_get
        test eax, eax
        jz .sea_vn_zero
        mov esi, eax
        xor ecx, ecx
.sea_vn_digits:
        mov bl, [esi]
        cmp bl, '0'
        jb .sea_vn_value
        cmp bl, '9'
        ja .sea_vn_value
        imul ecx, 10
        sub bl, '0'
        movzx edx, bl
        add ecx, edx
        inc esi
        jmp .sea_vn_digits
.sea_vn_value:
        mov eax, ecx
        pop esi
        ret
.sea_vn_zero:
        xor eax, eax
        pop esi
        ret

.sea_paren:
        inc esi                 ; skip '('
        call .sea_expr
        call .sea_skip_ws
        cmp byte [esi], ')'
        jne .sea_paren_done
        inc esi                 ; skip ')'
.sea_paren_done:
        ret
.sea_unary_neg:
        inc esi
        call .sea_primary
        neg eax
        ret

;---------------------------------------
; vga_dec_to_str - Convert EAX to decimal string in dec_str_buf
; EAX = value to convert
;---------------------------------------
vga_dec_to_str:
        pushad
        mov edi, dec_str_buf + 15
        mov byte [edi], 0
        dec edi
        xor ecx, ecx
        test eax, eax
        jns .dts_positive
        neg eax
        inc ecx                 ; ECX = 1 means negative
.dts_positive:
        test eax, eax
        jnz .dts_loop
        ; Special case: 0
        mov byte [edi], '0'
        dec edi
        jmp .dts_done
.dts_loop:
        test eax, eax
        jz .dts_sign
        mov edx, 0
        push ecx
        mov ecx, 10
        div ecx
        pop ecx
        add dl, '0'
        mov [edi], dl
        dec edi
        jmp .dts_loop
.dts_sign:
        test ecx, ecx
        jz .dts_done
        mov byte [edi], '-'
        dec edi
.dts_done:
        inc edi
        ; Copy result to start of dec_str_buf for easy access
        push esi
        mov esi, edi
        mov edi, dec_str_buf
        call str_copy
        pop esi
        popad
        ret

;---------------------------------------
; Check for trailing '&' (not '&&') in line_buffer.
; If found, strip it and set bg_launch_flag = 1.
;---------------------------------------
shell_strip_bg_ampersand:
        pushad
        mov esi, line_buffer
        ; Find end of input
        xor ecx, ecx
.sba_len:
        cmp byte [esi + ecx], 0
        je .sba_got_len
        inc ecx
        jmp .sba_len
.sba_got_len:
        test ecx, ecx
        jz .sba_done                ; empty string
        ; Scan backward past trailing spaces
.sba_skip_sp:
        dec ecx
        js .sba_done                ; all spaces
        cmp byte [esi + ecx], ' '
        je .sba_skip_sp
        ; ECX = index of last non-space char
        cmp byte [esi + ecx], '&'
        jne .sba_done               ; no trailing &
        ; Check it's not '&&': preceding char must not be '&'
        test ecx, ecx
        jz .sba_is_bg               ; single '&' at very start → bg
        cmp byte [esi + ecx - 1], '&'
        je .sba_done                ; it's '&&', leave alone
.sba_is_bg:
        ; Strip the '&' (null-terminate there) and set bg launch flag
        mov byte [esi + ecx], 0
        mov byte [bg_launch_flag], 1
.sba_done:
        popad
        ret

shell_execute_conditionals:
        pushad
        mov esi, line_buffer
.sec_scan:
        mov al, [esi]
        test al, al
        jz .sec_none
        cmp al, '&'
        jne .sec_try_or
        cmp byte [esi + 1], '&'
        je .sec_found
.sec_try_or:
        cmp al, '|'
        jne .sec_scan_next
        cmp byte [esi + 1], '|'
        je .sec_found
.sec_scan_next:
        inc esi
        jmp .sec_scan

.sec_none:
        popad
        clc
        ret

.sec_found:
        mov esi, line_buffer
        mov edi, cond_work_buf
        call str_copy
        mov byte [cond_prev_op], 0
        mov esi, cond_work_buf

.sec_stage:
        call skip_spaces
        cmp byte [esi], 0
        je .sec_done

        mov edi, esi
.sec_find_end:
        mov al, [esi]
        test al, al
        jz .sec_last
        cmp al, '&'
        jne .sec_check_or
        cmp byte [esi + 1], '&'
        je .sec_split_and
.sec_check_or:
        cmp al, '|'
        jne .sec_advance
        cmp byte [esi + 1], '|'
        je .sec_split_or
.sec_advance:
        inc esi
        jmp .sec_find_end

.sec_split_and:
        mov byte [esi], 0
        lea ebx, [esi + 2]
        mov byte [cond_next_op], '&'
        jmp .sec_maybe_exec

.sec_split_or:
        mov byte [esi], 0
        lea ebx, [esi + 2]
        mov byte [cond_next_op], '|'
        jmp .sec_maybe_exec

.sec_last:
        xor ebx, ebx
        mov byte [cond_next_op], 0

.sec_maybe_exec:
        cmp byte [cond_prev_op], '&'
        jne .sec_check_prev_or
        cmp dword [shell_last_status], 0
        jne .sec_continue
        jmp .sec_exec
.sec_check_prev_or:
        cmp byte [cond_prev_op], '|'
        jne .sec_exec
        cmp dword [shell_last_status], 0
        je .sec_continue

.sec_exec:
        mov esi, edi
        call skip_spaces
        cmp byte [esi], 0
        je .sec_syntax
        mov edi, line_buffer
        call str_copy
        ; Save remaining chain so external programs can resume it via shell_main
        cmp ebx, 0
        je .sec_no_pending
        push esi
        mov esi, ebx
        mov edi, cond_pending_buf
        call str_copy
        mov al, [cond_next_op]
        mov [cond_pending_op], al
        pop esi
        jmp .sec_run_cmd
.sec_no_pending:
        mov byte [cond_pending_buf], 0
        mov byte [cond_pending_op], 0
.sec_run_cmd:
        mov esi, line_buffer
        call shell_parse_cmd
        ; Returned normally (builtin) — clear pending so shell_main won't re-run it
        mov byte [cond_pending_buf], 0

.sec_continue:
        mov al, [cond_next_op]
        mov [cond_prev_op], al
        cmp ebx, 0
        je .sec_done
        mov esi, ebx
        jmp .sec_stage

.sec_syntax:
        call shell_status_fail
        mov esi, msg_redir_syntax
        call vga_print
        popad
        stc
        ret

.sec_done:
        popad
        stc
        ret

shell_dispatch_core:
        ; --- Alias expansion ---
        ; Extract first word, check alias table
        ; Guard: only expand once per command to prevent infinite recursion
        cmp byte [alias_expanding], 1
        je .alias_skip_nofix
        push esi
        mov ecx, [alias_count]
        cmp ecx, 0
        je .alias_skip
        xor ebx, ebx
        mov edx, alias_table
.alias_lookup:
        cmp ebx, ecx
        jge .alias_skip
        ; Check if command starts with alias name
        push esi
        mov edi, edx
        call str_compare
        pop esi
        jc .alias_found
        add edx, ALIAS_ENTRY_SIZE
        inc ebx
        jmp .alias_lookup
.alias_found:
        ; Copy alias command into alias_expand_buf, then append rest of args
        push esi          ; ESI now points past the alias name
        lea esi, [edx + ALIAS_NAME_LEN]
        mov edi, alias_expand_buf
        mov ecx, 255
.aexp_copy_cmd:
        lodsb
        cmp al, 0
        je .aexp_cmd_done
        stosb
        dec ecx
        jnz .aexp_copy_cmd
.aexp_cmd_done:
        pop esi
        ; Append remaining arguments
.aexp_copy_rest:
        lodsb
        stosb
        cmp al, 0
        je .aexp_done
        dec ecx
        jnz .aexp_copy_rest
.aexp_done:
        mov byte [edi], 0
        pop esi            ; discard saved ESI
        mov esi, alias_expand_buf
        mov byte [alias_expanding], 1  ; Prevent re-expansion
        jmp shell_parse_cmd  ; Re-parse with expanded command
.alias_skip:
        pop esi
.alias_skip_nofix:
        mov byte [alias_expanding], 0  ; Reset for next command

        ; A locked session runs one command, `unlock PASSWORD`, and nothing
        ; else - built-in or program. The refusal is here, before the table, so
        ; a command added later cannot forget to ask.
        call sess_command_allowed
        jnc .dispatch_unlocked
        mov esi, msg_sess_lockedcmd
        call vga_print
        mov dword [shell_last_status], 1
        ret
.dispatch_unlocked:
        mov edi, cmd_stream_str
        call str_starts_with
        jc .cmd_stream

        mov edi, cmd_compact_str
        call str_starts_with
        jc .cmd_compact

        mov edi, cmd_expand_str
        call str_starts_with
        jc .cmd_expand

        mov edi, cmd_label_str
        call str_starts_with
        jc .cmd_label

        mov edi, cmd_snapshot_str
        call str_starts_with
        jc .cmd_snapshot

        mov edi, cmd_eject_str
        call str_starts_with
        jc .cmd_eject

        ; Compare against known commands
        mov edi, cmd_help_str
        call str_starts_with
        jc .cmd_help

        mov edi, cmd_locks_str
        call str_starts_with
        jc .cmd_locks

        mov edi, cmd_objects_str
        call str_starts_with
        jc .cmd_objects

        mov edi, cmd_handles_str
        call str_starts_with
        jc .cmd_handles

        mov edi, cmd_cmod_str
        call str_starts_with
        jc .cmd_cmod

        mov edi, cmd_fpu_str
        call str_starts_with
        jc .cmd_fpu

        mov edi, cmd_acpi_str
        call str_starts_with
        jc .cmd_acpi

        mov edi, cmd_bootlog_str
        call str_starts_with
        jc .cmd_bootlog

        mov edi, cmd_chronicle_str
        call str_starts_with
        jc .cmd_chronicle

        mov edi, cmd_drivers_str
        call str_starts_with
        jc .cmd_drivers

        mov edi, cmd_volumes_str
        call str_starts_with
        jc .cmd_volumes

        mov edi, cmd_quota_str
        call str_starts_with
        jc .cmd_quota

        mov edi, cmd_smpstress_str
        call str_starts_with
        jc .cmd_smpstress

        mov edi, cmd_ver_str
        call str_starts_with
        jc .cmd_ver

        mov edi, cmd_clear_str
        call str_starts_with
        jc .cmd_clear

        mov edi, cmd_dir_str
        call str_starts_with
        jc .cmd_dir

        mov edi, cmd_ls_str
        call str_starts_with
        jc .cmd_dir

        mov edi, cmd_del_str
        call str_starts_with
        jc .cmd_del

        mov edi, cmd_rm_str
        call str_starts_with
        jc .cmd_del

        mov edi, cmd_assoc_str
        call str_starts_with
        jc .cmd_assoc

        mov edi, cmd_open_str
        call str_starts_with
        jc .cmd_open

        mov edi, cmd_format_str
        call str_starts_with
        jc .cmd_format

        mov edi, cmd_cat_str
        call str_starts_with
        jc .cmd_cat

        mov edi, cmd_write_str
        call str_starts_with
        jc .cmd_write

        mov edi, cmd_hex_str
        call str_starts_with
        jc .cmd_hexdump

        mov edi, cmd_mem_str
        call str_starts_with
        jc .cmd_mem

        mov edi, cmd_time_str
        call str_starts_with
        jc .cmd_time

        mov edi, cmd_net_str
        call str_starts_with
        jc .cmd_net

        mov edi, cmd_disk_str
        call str_starts_with
        jc .cmd_diskinfo

        mov edi, cmd_run_str
        call str_starts_with
        jc .cmd_run

        mov edi, cmd_enter_str
        call str_starts_with
        jc .cmd_enter

        mov edi, cmd_copy_str
        call str_starts_with
        jc .cmd_copy

        mov edi, cmd_ren_str
        call str_starts_with
        jc .cmd_rename

        mov edi, cmd_mv_str
        call str_starts_with
        jc .cmd_rename

        mov edi, cmd_move_str
        call str_starts_with
        jc .cmd_rename

        mov edi, cmd_df_str
        call str_starts_with
        jc .cmd_df

        mov edi, cmd_more_str
        call str_starts_with
        jc .cmd_more

        mov edi, cmd_echo_str
        call str_starts_with
        jc .cmd_echo

        mov edi, cmd_wc_str
        call str_starts_with
        jc .cmd_wc

        mov edi, cmd_find_str
        call str_starts_with
        jc .cmd_find

        mov edi, cmd_append_str
        call str_starts_with
        jc .cmd_append

        mov edi, cmd_date_str
        call str_starts_with
        jc .cmd_date

        mov edi, cmd_beep_str
        call str_starts_with
        jc .cmd_beep

        mov edi, cmd_batch_str
        call str_starts_with
        jc .cmd_batch

        mov edi, cmd_mkdir_str
        call str_starts_with
        jc .cmd_mkdir

        mov edi, cmd_cd_str
        call str_starts_with
        jc .cmd_cd

        mov edi, cmd_pwd_str
        call str_starts_with
        jc .cmd_pwd

        mov edi, cmd_pushd_str
        call str_starts_with
        jc .cmd_pushd

        mov edi, cmd_popd_str
        call str_starts_with
        jc .cmd_popd

        mov edi, cmd_dirs_str
        call str_starts_with
        jc .cmd_dirs

        mov edi, cmd_touch_str
        call str_starts_with
        jc .cmd_touch

        mov edi, cmd_print_str
        call str_starts_with
        jc .cmd_print

        mov edi, cmd_printq_str
        call str_starts_with
        jc .cmd_printq

        mov edi, cmd_printcancel_str
        call str_starts_with
        jc .cmd_printcancel

        mov edi, cmd_printflush_str
        call str_starts_with
        jc .cmd_printflush

        mov edi, cmd_set_str
        call str_starts_with
        jc .cmd_set

        mov edi, cmd_unset_str
        call str_starts_with
        jc .cmd_unset

        mov edi, cmd_shutdown_str
        call str_starts_with
        jc .cmd_shutdown

        mov edi, cmd_reboot_str
        call str_starts_with
        jc .cmd_reboot

        mov edi, cmd_install_str
        call str_starts_with
        jc .cmd_install

        mov edi, cmd_cls_str
        call str_starts_with
        jc .cmd_clear

        mov edi, cmd_head_str
        call str_starts_with
        jc .cmd_head

        mov edi, cmd_tail_str
        call str_starts_with
        jc .cmd_tail

        mov edi, cmd_type_str
        call str_starts_with
        jc .cmd_cat

        mov edi, cmd_diff_str
        call str_starts_with
        jc .cmd_diff

        mov edi, cmd_uniq_str
        call str_starts_with
        jc .cmd_uniq

        mov edi, cmd_rev_str
        call str_starts_with
        jc .cmd_rev

        mov edi, cmd_tac_str
        call str_starts_with
        jc .cmd_tac

        mov edi, cmd_alias_str
        call str_starts_with
        jc .cmd_alias

        mov edi, cmd_history_str
        call str_starts_with
        jc .cmd_history

        mov edi, cmd_which_str
        call str_starts_with
        jc .cmd_which

        mov edi, cmd_sleep_str
        call str_starts_with
        jc .cmd_sleep

        mov edi, cmd_watch_str
        call str_starts_with
        jc .cmd_watch

        mov edi, cmd_color_str
        call str_starts_with
        jc .cmd_color

        mov edi, cmd_size_str
        call str_starts_with
        jc .cmd_size

        mov edi, cmd_strings_str
        call str_starts_with
        jc .cmd_strings

        mov edi, cmd_mouse_str
        call str_starts_with
        jc .cmd_mouse

        mov edi, cmd_gui_str
        call str_starts_with
        jc .cmd_gui

        mov edi, cmd_logonui_str
        call str_starts_with
        jc .cmd_logonui

        mov edi, cmd_props_str
        call str_starts_with
        jc .cmd_props

        mov edi, cmd_gfx_str
        call str_starts_with
        jc .cmd_gfx

        mov edi, cmd_ping_str
        call str_starts_with
        jc .cmd_ping

        mov edi, cmd_ssh_str
        call str_starts_with
        jc .cmd_ssh

        mov edi, cmd_ifconfig_str
        call str_starts_with
        jc .cmd_ifconfig

        mov edi, cmd_dhcp_str
        call str_starts_with
        jc .cmd_dhcp

        mov edi, cmd_arp_str
        call str_starts_with
        jc .cmd_arp

        mov edi, cmd_scrsaver_str
        call str_starts_with
        jc .cmd_scrsaver

        mov edi, cmd_sc_str
        call str_starts_with
        jc .cmd_sc

        mov edi, cmd_tasks_str
        call str_starts_with
        jc .cmd_tasks

        mov edi, cmd_account_str
        call str_starts_with
        jc .cmd_account

        mov edi, cmd_profile_str
        call str_starts_with
        jc .cmd_profile

        mov edi, cmd_logon_str
        call str_starts_with
        jc .cmd_logon

        mov edi, cmd_logoff_str
        call str_starts_with
        jc .cmd_logoff

        mov edi, cmd_sessions_str
        call str_starts_with
        jc .cmd_sessions

        mov edi, cmd_lock_str
        call str_starts_with
        jc .cmd_lock

        mov edi, cmd_unlock_str
        call str_starts_with
        jc .cmd_unlock

        mov edi, cmd_switch_str
        call str_starts_with
        jc .cmd_switch

        mov edi, cmd_whoami_str
        call str_starts_with
        jc .cmd_whoami

        mov edi, cmd_stat_str
        call str_starts_with
        jc .cmd_stat

        mov edi, cmd_repair_str
        call str_starts_with
        jc .cmd_repair

        mov edi, cmd_fsck_str
        call str_starts_with
        jc .cmd_fsck

        mov edi, cmd_ln_str
        call str_starts_with
        jc .cmd_ln

        mov edi, cmd_chmod_str
        call str_starts_with
        jc .cmd_chmod

        mov edi, cmd_acl_str
        call str_starts_with
        jc .cmd_acl

        mov edi, cmd_key_str
        call str_starts_with
        jc .cmd_key

        mov edi, cmd_crypt_str
        call str_starts_with
        jc .cmd_crypt

        mov edi, cmd_sett_str
        call str_starts_with
        jc .cmd_sett

        mov edi, cmd_chown_str
        call str_starts_with
        jc .cmd_chown

        ; v4.0 commands
        mov edi, cmd_jobs_str
        call str_starts_with
        jc .cmd_jobs

        mov edi, cmd_kill_str
        call str_starts_with
        jc .cmd_kill

        mov edi, cmd_ps_str
        call str_starts_with
        jc .cmd_ps

        mov edi, cmd_bg_str
        call str_starts_with
        jc .cmd_bg

        mov edi, cmd_fg_str
        call str_starts_with
        jc .cmd_fg

        mov edi, cmd_nice_str
        call str_starts_with
        jc .cmd_nice

        mov edi, cmd_export_str
        call str_starts_with
        jc .cmd_export

        mov edi, cmd_source_str
        call str_starts_with
        jc .cmd_source

        mov edi, cmd_dotcmd_str
        call str_starts_with
        jc .cmd_source

        mov edi, cmd_printf_str
        call str_starts_with
        jc .cmd_printf

        mov edi, cmd_read_str
        call str_starts_with
        jc .cmd_read

        mov edi, cmd_exit_str
        call str_starts_with
        jc .cmd_exit

        mov edi, cmd_shift_str
        call str_starts_with
        jc .cmd_shift

        ; Scripting constructs
        mov edi, cmd_if_str
        call str_starts_with
        jc .cmd_if

        mov edi, cmd_while_str
        call str_starts_with
        jc .cmd_while

        mov edi, cmd_for_str
        call str_starts_with
        jc .cmd_for

        mov edi, cmd_test_str
        call str_starts_with
        jc .cmd_test

        mov edi, cmd_lbracket_str
        call str_starts_with
        jc .cmd_test

        mov edi, cmd_function_def_str
        call str_starts_with
        jc .cmd_func_def

        mov edi, cmd_break_str
        call str_starts_with
        jc .cmd_break

        mov edi, cmd_continue_str
        call str_starts_with
        jc .cmd_continue

        mov edi, cmd_return_str
        call str_starts_with
        jc .cmd_return

        mov edi, cmd_case_str
        call str_starts_with
        jc .cmd_case

        ; Check for user-defined shell function call
        call shell_func_call
        jnc .func_called

        ; Unknown command - try to execute as program
        mov esi, line_buffer
        call cmd_exec_program
        jc .unknown
        ret

.func_called:
        ret

.unknown:
        call shell_status_fail
        cmp byte [program_refused], 0
        je .unknown_report
        mov byte [program_refused], 0
        call vga_reset_color
        ret
.unknown_report:
        call vga_set_error
        mov esi, msg_unknown_pre
        call vga_print
        mov esi, line_buffer
        call vga_print
        mov esi, msg_unknown_post
        call vga_print
        call vga_reset_color

        ; Suggest a near built-in name, then say where to look.
        mov esi, line_buffer
        mov edi, help_arg_buf
        mov ecx, 63
        call copy_word_n
        mov esi, help_arg_buf
        call shell_suggest
        call vga_set_dim
        mov esi, msg_try_help
        call vga_print
        call vga_reset_color
        ret

;---- Command implementations ----

.cmd_help:
        mov esi, line_buffer
        mov edi, cmd_help_str
        call str_starts_with
        jnc help_command_usage
        call help_command
        ret

.cmd_locks:
        call lock_selftest
        ret

.cmd_objects:
        call obj_show_objects
        ret

.cmd_handles:
        call obj_show_handles
        ret

.cmd_cmod:
        call cmod_selftest
        call cmod_dispatch_report
        ret

.cmd_fpu:
        call sched_fpu_report
        ret

.cmd_acpi:
        call acpi_dump
        ret

.cmd_bootlog:
        call bootlog_show
        ret

.cmd_chronicle:
        call chronicle_command
        ret

.cmd_drivers:
        call driver_show
        ret

.cmd_volumes:
        call vol_show
        ret

.cmd_quota:
        call quota_command
        ret

.cmd_smpstress:
        call skip_spaces
        call cmd_smpstress
        ret

.cmd_ver:
        call vga_set_info
        mov esi, version_text
        call vga_print
        call vga_reset_color

        ; Print memory info
        mov esi, msg_mem_total
        call vga_print
        mov eax, [total_free_pages]
        shl eax, 2              ; Pages * 4 = KB
        push eax
        shr eax, 10             ; KB / 1024 = MB
        call vga_print_dec
        mov esi, msg_mb
        call vga_print
        pop eax
        ret

.cmd_clear:
        call vbe_restore_text
        call vga_init
        call vga_clear
        ret

.cmd_dir:
        call parse_flags
        call cmd_list_dir
        ret

.cmd_del:
        call skip_spaces
        call parse_flags
        call cmd_delete_file
        ret

.cmd_assoc:
        call assoc_command
        ret

.cmd_open:
        call assoc_open_file
        ret

.cmd_format:
        mov esi, msg_format_confirm
        call vga_print
        call kb_getchar
        or al, 0x20             ; Convert to lowercase
        cmp al, 'y'
        jne .format_cancel
        call hbfs_format
        ret
.format_cancel:
        call shell_status_fail
        mov esi, msg_cancelled
        call vga_print
        ret

.cmd_cat:
        call skip_spaces
        call parse_flags
        call cmd_cat_file
        ret

.cmd_write:
        call skip_spaces
        call cmd_write_file
        ret

.cmd_hexdump:
        call skip_spaces
        call parse_flags
        call cmd_hexdump_file
        ret

.cmd_mem:
        call cmd_show_memory
        ret

.cmd_time:
        ; If no arguments, show uptime
        cmp byte [esi], 0
        jne .cmd_time_cmd

        mov esi, msg_uptime
        call vga_print
        mov eax, [tick_count]
        xor edx, edx
        mov ebx, PIT_HZ
        div ebx                 ; EAX = seconds
        call vga_print_dec
        mov esi, msg_seconds
        call vga_print
        ret

.cmd_time_cmd:
        ; "time <command>" — measure execution duration
        ; Copy remaining args into line_buffer for re-dispatch
        mov edi, line_buffer
        mov ecx, 255
.tc_copy:
        lodsb
        stosb
        test al, al
        jz .tc_go
        dec ecx
        jnz .tc_copy
.tc_go:
        ; Record start ticks and set flag
        mov eax, [tick_count]
        mov [time_start_ticks], eax
        mov byte [time_active], 1

        ; Re-dispatch the command in line_buffer
        mov esi, line_buffer
        call skip_spaces
        call shell_dispatch_core

        ; If we get here, it was a built-in (externals don't return)
        cmp byte [time_active], 1
        jne .tc_done
        call shell_print_elapsed
.tc_done:
        ret

.cmd_net:
        ; `net share` and `net view` are the share protocol's surface; every
        ; other form prints the interface status, as it always has.
        push esi
        call skip_spaces
        mov edi, net_share_word
        call str_starts_with
        jc .cmd_net_share
        pop esi
        push esi
        call skip_spaces
        mov edi, net_view_word
        call str_starts_with
        jc .cmd_net_view
        pop esi
        push esi
        call skip_spaces
        mov edi, net_use_word
        call str_starts_with
        jc .cmd_net_use
        pop esi
        push esi
        call skip_spaces
        mov edi, net_get_word
        call str_starts_with
        jc .cmd_net_get
        pop esi
        push esi
        call skip_spaces
        mov edi, net_put_word
        call str_starts_with
        jc .cmd_net_put
        pop esi
        push esi
        call skip_spaces
        mov edi, net_svc_word
        call str_starts_with
        jc .cmd_net_svc
        pop esi
        push esi
        call skip_spaces
        mov edi, net_logon_word
        call str_starts_with
        jc .cmd_net_logon
        pop esi
        push esi
        call skip_spaces
        mov edi, net_print_word
        call str_starts_with
        jc .cmd_net_print
        pop esi
        push esi
        call skip_spaces
        mov edi, net_sess_word
        call str_starts_with
        jc .cmd_net_sess
        pop esi
        push esi
        call skip_spaces
        mov edi, net_console_word
        call str_starts_with
        jc .cmd_net_console
        pop esi
        push esi
        call skip_spaces
        mov edi, net_cfg_word
        call str_starts_with
        jc .cmd_net_cfg
        pop esi
        push esi
        call skip_spaces
        ; after `logon` in the chain, not before it: "logon" also starts with
        ; "log", and the first match wins.
        mov edi, net_log_word
        call str_starts_with
        jc .cmd_net_log
        pop esi
        push esi
        call skip_spaces
        mov edi, net_iface_word
        call str_starts_with
        jc .cmd_net_iface
        pop esi
        push esi
        call skip_spaces
        mov edi, net_fw_word
        call str_starts_with
        jc .cmd_net_fw
        pop esi
        call cmd_net_status
        ret
.cmd_net_fw:
        pop esi
        call skip_spaces
        call skip_one_word
        call cmd_net_fw
        ret
.cmd_net_sess:
        pop esi
        call cmd_net_sess
        ret
.cmd_net_cfg:
        pop esi
        call skip_spaces
        call skip_one_word
        call cmd_net_cfg
        ret
.cmd_net_console:
        pop esi
        call skip_spaces
        call skip_one_word
        call cmd_net_console
        ret
.cmd_net_log:
        pop esi
        call skip_spaces
        call skip_one_word
        call cmd_net_log
        ret
.cmd_net_iface:
        pop esi
        call cmd_net_iface
        ret
.cmd_net_share:
        pop esi
        call skip_spaces
        call skip_one_word             ; drop "share"
        call cmd_net_share
        ret
.cmd_net_view:
        pop esi
        call skip_spaces
        call skip_one_word             ; drop "view"
        call cmd_net_view
        ret
.cmd_net_use:
        pop esi
        call skip_spaces
        call skip_one_word             ; drop "use"
        call cmd_net_use
        ret
.cmd_net_get:
        pop esi
        call skip_spaces
        call skip_one_word             ; drop "get"
        call cmd_net_get
        ret
.cmd_net_put:
        pop esi
        call skip_spaces
        call skip_one_word
        call cmd_net_put
        ret
.cmd_net_svc:
        pop esi
        call skip_spaces
        call skip_one_word
        call cmd_net_svc
        ret
.cmd_net_logon:
        pop esi
        call skip_spaces
        call skip_one_word
        call cmd_net_logon
        ret
.cmd_net_print:
        pop esi
        call skip_spaces
        call skip_one_word
        call cmd_net_print
        ret



.cmd_diskinfo:
        call cmd_show_disk
        ret

.cmd_run:
        call skip_spaces
        call cmd_exec_program
        jnc .cmd_run_done
        call shell_status_fail
.cmd_run_done:
        ret

.cmd_enter:
        call cmd_enter_hex
        ret

.cmd_copy:
        call skip_spaces
        call parse_flags
        call cmd_copy_file
        ret

.cmd_stream:
        call skip_spaces
        call cmd_stream_handle
        ret

.cmd_compact:
        call skip_spaces
        mov dword [comp_mode], 0
        call cmd_comp_handle
        ret

.cmd_expand:
        call skip_spaces
        mov dword [comp_mode], 1
        call cmd_comp_handle
        ret

.cmd_snapshot:
        call cmd_snapshot
        ret

.cmd_label:
        call skip_spaces
        call cmd_label
        ret

.cmd_eject:
        call skip_spaces
        call cmd_eject
        ret

.cmd_rename:
        call skip_spaces
        call cmd_rename_file
        ret

.cmd_df:
        call cmd_df_info
        ret

.cmd_more:
        call skip_spaces
        call parse_flags
        call cmd_more_file
        ret

.cmd_echo:
        call parse_flags
        call cmd_echo
        ret

.cmd_wc:
        call skip_spaces
        call parse_flags
        call cmd_wc_file
        ret

.cmd_find:
        call skip_spaces
        call parse_flags
        call cmd_find_file
        ret

.cmd_append:
        call skip_spaces
        call cmd_append_file
        ret

.cmd_date:
        call skip_spaces
        cmp byte [esi], 0
        je .cmd_date_show_only
        call cmd_date_set
        ret
.cmd_date_show_only:
        call cmd_date_show
        ret

.cmd_beep:
        call cmd_beep
        ret

.cmd_batch:
        call skip_spaces
        call cmd_exec_batch
        ret

.cmd_mkdir:
        call skip_spaces
        call cmd_mkdir
        ret

.cmd_cd:
        call skip_spaces
        call cmd_cd
        ret

.cmd_pwd:
        call cmd_pwd
        ret

.cmd_pushd:
        call skip_spaces
        call cmd_pushd
        ret

.cmd_popd:
        call cmd_popd
        ret

.cmd_dirs:
        call cmd_dirs
        ret

.cmd_touch:
        call skip_spaces
        call cmd_touch_file
        ret

.cmd_print:
        call skip_spaces
        call cmd_print_file
        ret

.cmd_printq:
        call cmd_print_queue
        ret

.cmd_printcancel:
        call skip_spaces
        call cmd_print_cancel
        ret

.cmd_printflush:
        call cmd_print_flush
        ret

.cmd_set:
        call cmd_set_env
        ret

.cmd_unset:
        call skip_spaces
        call cmd_unset_env
        ret

.cmd_shutdown:
        call cmd_shutdown
        ret

.cmd_reboot:
        call cmd_reboot
        ret

.cmd_install:
        call install_entry
        ret

.cmd_head:
        call skip_spaces
        call parse_flags
        call cmd_head_file
        ret

.cmd_tail:
        call skip_spaces
        call parse_flags
        call cmd_tail_file
        ret

.cmd_diff:
        call skip_spaces
        call cmd_diff_files
        ret

.cmd_uniq:
        call skip_spaces
        call parse_flags
        call cmd_uniq_file
        ret

.cmd_rev:
        call skip_spaces
        call cmd_rev_file
        ret

.cmd_tac:
        call skip_spaces
        call cmd_tac_file
        ret

.cmd_alias:
        call skip_spaces
        call cmd_alias
        ret

.cmd_history:
        call cmd_history
        ret

.cmd_which:
        call skip_spaces
        call cmd_which
        ret

.cmd_sleep:
        call skip_spaces
        call cmd_sleep
        ret

.cmd_watch:
        call skip_spaces
        call cmd_watch
        ret

.cmd_color:
        call skip_spaces
        call cmd_color
        ret

.cmd_size:
        call skip_spaces
        call cmd_size_file
        ret

.cmd_strings:
        call skip_spaces
        call parse_flags
        call cmd_strings_file
        ret

.cmd_mouse:
        call cmd_mouse_status
        ret

.cmd_gfx:
        call gfx_report
        ret

.cmd_gui:
        call gui_desktop_main
        ; If Burrows returns directly instead of tail-jumping back into
        ; the shell, force the text console restore here as well.
        call vbe_restore_text
        call vga_init
        mov byte [vbe_restore_pending], 0
        ret

.cmd_logonui:
        cmp dword [sess_current], 0
        jne .logonui_active
        mov byte [gui_login_required], 1
        call gui_desktop_main
        call vbe_restore_text
        call vga_init
        mov byte [vbe_restore_pending], 0
        ret
.logonui_active:
        mov esi, burrows_login_active
        call serial_print
        mov esi, msg_logonui_active
        call vga_print
        ret

.cmd_props:
        call cmd_props
        ret

.cmd_whoami:
        call sess_whoami
        ret

.cmd_sc:
        call svc_command
        ret

.cmd_tasks:
        call taskq_command
        ret

.cmd_account:
        call sess_account_command
        ret

.cmd_profile:
        call sess_profile_command
        ret

.cmd_logon:
        call sess_logon_command
        ret

.cmd_logoff:
        call sess_logoff_command
        ret

.cmd_sessions:
        call sess_sessions_command
        ret

.cmd_lock:
        call sess_lock_command
        ret

.cmd_unlock:
        call sess_unlock_command
        ret

.cmd_switch:
        call sess_switch_command
        ret

.cmd_stat:
        call cmd_stat
        ret

.cmd_repair:
        call cmd_repair
        ret

.cmd_fsck:
        ; `fsck` is the name operators reach for; it runs the same walk as
        ; `repair`, which is where the checks and the fixes live.
        call cmd_repair
        ret

.cmd_ln:
        call cmd_ln
        ret

.cmd_acl:
        call acl_command
        ret

.cmd_key:
        call key_command
        ret

.cmd_crypt:
        call crypt_command
        ret

.cmd_sett:
        call sett_command
        ret

.cmd_chmod:
        call cmd_chmod
        ret

.cmd_chown:
        call cmd_chown
        ret

;---- v4.0 command implementations ----

.cmd_ps:
        call cmd_ps_impl
        ret

.cmd_jobs:
        call cmd_ps_impl           ; jobs = ps for now (same view)
        ret

.cmd_kill:
        ; Parse: kill <pid> [signal]
        mov esi, line_buffer
        mov edi, cmd_kill_str
        call str_starts_with
        call skip_spaces
        cmp byte [esi], 0
        je .kill_usage
        ; Parse PID
        call parse_decimal
        test eax, eax
        jz .kill_usage
        mov ebx, eax            ; EBX = PID
        ; Check for optional signal number
        call skip_spaces
        cmp byte [esi], 0
        je .kill_default
        call parse_decimal
        mov ecx, eax            ; ECX = signal number
        jmp .kill_send
.kill_default:
        mov ecx, SIGTERM         ; Default signal = SIGTERM
.kill_send:
        mov eax, SYS_SIGNAL
        int 0x80
        cmp eax, 0
        jne .kill_failed
        mov esi, msg_kill_ok
        call vga_print
        ret
.kill_failed:
        mov esi, msg_kill_fail
        call vga_print
        call shell_status_fail
        ret
.kill_usage:
        mov esi, msg_kill_usage
        call vga_print
        ret

.cmd_bg:
        ; bg <pid> - resume a stopped task in background
        mov esi, line_buffer
        mov edi, cmd_bg_str
        call str_starts_with
        call skip_spaces
        cmp byte [esi], 0
        je .bg_usage
        call parse_decimal
        mov ebx, eax
        mov ecx, SIGCONT
        mov eax, SYS_SIGNAL
        int 0x80
        ret
.bg_usage:
        mov esi, msg_kill_usage
        call vga_print
        ret

.cmd_fg:
        ; fg <pid> - resume a stopped task and give it the console
        mov esi, line_buffer
        mov edi, cmd_fg_str
        call str_starts_with
        call skip_spaces
        cmp byte [esi], 0
        je .bg_usage
        call parse_decimal
        mov ebx, eax
        mov ecx, SIGCONT
        mov eax, SYS_SIGNAL
        int 0x80
        ; The resumed job owns the terminal again, so Ctrl+C/Ctrl+Z reach it.
        ; A shell-launched task's PGID is its own PID.
        mov eax, SYS_TCSETPGRP
        int 0x80
        ret

.cmd_nice:
        ; nice <priority> <command> - run command with given priority
        mov esi, line_buffer
        mov edi, cmd_nice_str
        call str_starts_with
        call skip_spaces
        cmp byte [esi], 0
        je .nice_usage
        ; Parse priority (0-3)
        call parse_decimal
        cmp eax, 3
        ja .nice_usage
        mov [nice_priority], eax
        ; Rest of line is the command to run
        call skip_spaces
        cmp byte [esi], 0
        je .nice_usage
        ; Copy rest to line_buffer and re-dispatch
        push esi
        mov edi, line_buffer
        call str_copy
        pop esi
        ; The program will inherit this priority via task_create
        mov esi, line_buffer
        call cmd_exec_program
        ret
.nice_usage:
        mov esi, msg_nice_usage
        call vga_print
        ret

.cmd_export:
        ; export NAME=VALUE (synonym for set)
        mov esi, line_buffer
        mov edi, cmd_export_str
        call str_starts_with
        call skip_spaces
        cmp byte [esi], 0
        je .export_usage
        ; Treat as env_set_str
        call env_set_str
        ret
.export_usage:
        mov esi, msg_export_usage
        call vga_print
        ret

.cmd_source:
        ; source <file> or . <file> - run batch script
        mov esi, line_buffer
        ; Skip command name
        cmp byte [esi], '.'
        je .source_dot
        mov edi, cmd_source_str
        call str_starts_with
        jmp .source_run
.source_dot:
        inc esi
.source_run:
        call skip_spaces
        cmp byte [esi], 0
        je .source_usage
        ; Copy filename to line_buffer so cmd_exec_batch can find it
        mov edi, line_buffer
        call str_copy
        mov esi, line_buffer
        call cmd_exec_batch
        ret
.source_usage:
        call vga_set_error
        mov esi, .source_usage_str
        call vga_print
        call vga_reset_color
        ret
.source_usage_str: db "Usage: source <script>", 0x0A, 0

.cmd_printf:
        call skip_spaces
        call cmd_printf
        ret

.cmd_read:
        call skip_spaces
        call cmd_read
        ret

.cmd_exit:
        call skip_spaces
        call cmd_exit
        ret

.cmd_shift:
        call skip_spaces
        call cmd_shift
        ret

;=========================================================
; SCRIPTING BUILTINS
;=========================================================

;----------------------------------------------------------
; if <cmd>; then ... [elif <cmd>; then ...] [else ...] fi
; Parses the current interactive line OR batch_line_buf.
; For interactive use, the whole if block must be on a
; single line using semicolons:
;   if test $x -eq 5; then echo yes; fi
;----------------------------------------------------------
.cmd_if:
        call skip_spaces
        call cmd_if_builtin
        ret

;----------------------------------------------------------
; while <cmd>; do ... done
;----------------------------------------------------------
.cmd_while:
        call skip_spaces
        call cmd_while_builtin
        ret

;----------------------------------------------------------
; for var in word...; do ... done
;----------------------------------------------------------
.cmd_for:
        call skip_spaces
        call cmd_for_builtin
        ret

;----------------------------------------------------------
; test expr  /  [ expr ]
;----------------------------------------------------------
.cmd_test:
        call skip_spaces
        call cmd_test_builtin
        ret

;----------------------------------------------------------
; funcname() { ... }  — define a shell function
;----------------------------------------------------------
.cmd_func_def:
        call cmd_func_define
        ret

;----------------------------------------------------------
; break / continue / return — set flow-control flag
;----------------------------------------------------------
.cmd_break:
        mov byte [sh_flow_flag], SH_FLOW_BREAK
        ret

.cmd_continue:
        mov byte [sh_flow_flag], SH_FLOW_CONTINUE
        ret

.cmd_return:
        call skip_spaces
        cmp byte [esi], 0
        je .return_zero
        call parse_decimal
        mov [shell_last_status], eax
.return_zero:
        mov byte [sh_flow_flag], SH_FLOW_RETURN
        ret

;----------------------------------------------------------
; case WORD in pat) ... ;; esac
;----------------------------------------------------------
.cmd_case:
        call skip_spaces
        call cmd_case_builtin
        ret

.cmd_ping:
        call cmd_ping
        ret

.cmd_ssh:
        call cmd_ssh
        ret

.cmd_ifconfig:
        call cmd_ifconfig
        ret

.cmd_dhcp:
        call cmd_dhcp_shell
        ret

.cmd_arp:
        call cmd_arp_show
        ret

.cmd_scrsaver:
        mov esi, line_buffer
        mov edi, cmd_scrsaver_str
        call str_starts_with
        call skip_spaces
        cmp byte [esi], 0
        je .scrsaver_show

        ; Parse mode number (0-4)
        movzx eax, byte [esi]
        sub eax, '0'
        cmp eax, 4
        ja .scrsaver_usage
        mov [scr_mode], al
        mov esi, msg_scrsaver_set
        call vga_print
        movzx eax, byte [scr_mode]
        add al, '0'
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov al, '('
        call vga_putchar
        movzx eax, byte [scr_mode]
        mov esi, [scr_mode_names + eax*4]
        call vga_print
        mov al, ')'
        call vga_putchar
        call vga_newline
        ret

.scrsaver_show:
        mov esi, msg_scrsaver_cur
        call vga_print
        movzx eax, byte [scr_mode]
        add al, '0'
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov al, '('
        call vga_putchar
        movzx eax, byte [scr_mode]
        mov esi, [scr_mode_names + eax*4]
        call vga_print
        mov al, ')'
        call vga_putchar
        call vga_newline
        mov esi, msg_scrsaver_help
        call vga_print
        ret

.scrsaver_usage:
        mov esi, msg_scrsaver_help
        call vga_print
        ret

;---------------------------------------
; Command: diff - Compare two files line by line
; Usage: diff FILE1 FILE2
;---------------------------------------
cmd_diff_files:
        pushad
        ; Parse two filenames
        mov edi, filename_buf
        call copy_word
        call skip_spaces
        cmp byte [filename_buf], 0
        je .diff_usage
        mov edi, filename_buf2
        call copy_word
        cmp byte [filename_buf2], 0
        je .diff_usage

        ; Read file1 into PROGRAM_BASE
        mov esi, filename_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .diff_not_found1
        mov [.diff_size1], ecx

        ; Read file2 into PROGRAM_BASE + 64K
        mov esi, filename_buf2
        mov edi, PROGRAM_BASE + 0x10000
        call hbfs_read_file
        jc .diff_not_found2
        mov [.diff_size2], ecx

        ; Null-terminate both
        mov edi, PROGRAM_BASE
        add edi, [.diff_size1]
        mov byte [edi], 0
        mov edi, PROGRAM_BASE + 0x10000
        add edi, [.diff_size2]
        mov byte [edi], 0

        ; Print headers
        call vga_set_info
        mov esi, msg_diff_header1
        call vga_print
        mov esi, filename_buf
        call vga_print
        call vga_newline
        mov esi, msg_diff_header2
        call vga_print
        mov esi, filename_buf2
        call vga_print
        call vga_newline
        call vga_reset_color

        ; Compare line by line
        mov esi, PROGRAM_BASE
        mov edi, PROGRAM_BASE + 0x10000
        mov dword [.diff_line], 1
        mov dword [.diff_diffs], 0

.diff_loop:
        cmp byte [esi], 0
        jne .diff_not_end
        cmp byte [edi], 0
        jne .diff_f2_extra
        jmp .diff_done

.diff_not_end:
        cmp byte [edi], 0
        je .diff_f1_extra

        ; Compare current lines
        push esi
        push edi
        call .diff_cmp_line
        jc .diff_lines_same

        ; Lines differ
        inc dword [.diff_diffs]
        call vga_set_info
        mov esi, msg_diff_line
        call vga_print
        mov eax, [.diff_line]
        call vga_print_dec
        call vga_newline
        ; Print file1 line
        call vga_set_error
        pop edi
        pop esi
        push esi
        push edi
        mov al, '<'
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov ebx, esi
.diff_p1:
        mov al, [ebx]
        cmp al, 0
        je .diff_p1e
        cmp al, 0x0A
        je .diff_p1e
        call vga_putchar
        inc ebx
        jmp .diff_p1
.diff_p1e:
        call vga_newline
        ; Print file2 line
        call vga_set_success
        pop edi
        pop esi
        push esi
        push edi
        mov al, '>'
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov ebx, edi
.diff_p2:
        mov al, [ebx]
        cmp al, 0
        je .diff_p2e
        cmp al, 0x0A
        je .diff_p2e
        call vga_putchar
        inc ebx
        jmp .diff_p2
.diff_p2e:
        call vga_newline
        call vga_reset_color

.diff_lines_same:
        pop edi
        pop esi
        ; Advance both to next line
.diff_skip1:
        cmp byte [esi], 0
        je .diff_sk1d
        cmp byte [esi], 0x0A
        je .diff_sk1n
        inc esi
        jmp .diff_skip1
.diff_sk1n:
        inc esi
.diff_sk1d:
.diff_skip2:
        cmp byte [edi], 0
        je .diff_sk2d
        cmp byte [edi], 0x0A
        je .diff_sk2n
        inc edi
        jmp .diff_skip2
.diff_sk2n:
        inc edi
.diff_sk2d:
        inc dword [.diff_line]
        jmp .diff_loop

.diff_f1_extra:
        inc dword [.diff_diffs]
        call vga_set_error
.diff_f1e_loop:
        mov al, [esi]
        cmp al, 0
        je .diff_done
        call vga_putchar
        inc esi
        jmp .diff_f1e_loop

.diff_f2_extra:
        inc dword [.diff_diffs]
        call vga_set_success
.diff_f2e_loop:
        mov al, [edi]
        cmp al, 0
        je .diff_done
        call vga_putchar
        inc edi
        jmp .diff_f2e_loop

.diff_done:
        call vga_reset_color
        cmp dword [.diff_diffs], 0
        jne .diff_ret
        mov esi, msg_diff_same
        call vga_print
.diff_ret:
        cmp dword [.diff_diffs], 0
        je .diff_ok
        call shell_status_fail
.diff_ok:
        popad
        ret

.diff_usage:
        call shell_status_fail
        call vga_set_error
        mov esi, msg_need_2files
        call vga_print
        call vga_reset_color
        popad
        ret
.diff_not_found1:
        call shell_status_fail
        call vga_set_error
        mov esi, filename_buf
        call vga_print
        mov esi, msg_not_found_w
        call vga_print
        call vga_reset_color
        popad
        ret
.diff_not_found2:
        call shell_status_fail
        call vga_set_error
        mov esi, filename_buf2
        call vga_print
        mov esi, msg_not_found_w
        call vga_print
        call vga_reset_color
        popad
        ret

; Compare line at ESI vs line at EDI. CF=1 if same.
.diff_cmp_line:
        push esi
        push edi
.dcl_loop:
        mov al, [esi]
        mov ah, [edi]
        cmp al, 0x0A
        je .dcl_end1
        cmp al, 0
        je .dcl_end1
        cmp ah, 0x0A
        je .dcl_diff
        cmp ah, 0
        je .dcl_diff
        cmp al, ah
        jne .dcl_diff
        inc esi
        inc edi
        jmp .dcl_loop
.dcl_end1:
        cmp ah, 0x0A
        je .dcl_same
        cmp ah, 0
        je .dcl_same
.dcl_diff:
        pop edi
        pop esi
        clc
        ret
.dcl_same:
        pop edi
        pop esi
        stc
        ret

.diff_size1:  dd 0
.diff_size2:  dd 0
.diff_line:   dd 0
.diff_diffs:  dd 0

;---------------------------------------
; Command: uniq - Remove adjacent duplicate lines
; Flags: -c  prefix lines with count
;        -d  only show duplicates
;---------------------------------------
cmd_uniq_file:
        pushad
        mov edi, filename_buf
        call copy_word
        cmp byte [filename_buf], 0
        jne .uniq_from_file
        call shell_use_stdin_as_input
        jc .uniq_usage
        jmp .uniq_loaded

.uniq_from_file:
        mov esi, filename_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .uniq_nf
        mov edi, PROGRAM_BASE
        add edi, ecx
        mov byte [edi], 0
.uniq_loaded:

        mov esi, PROGRAM_BASE
        mov dword [.uniq_prev], 0
        mov dword [.uniq_count], 1

.uniq_loop:
        cmp byte [esi], 0
        je .uniq_flush
        mov [.uniq_cur], esi

        cmp dword [.uniq_prev], 0
        je .uniq_save_prev

        ; Compare current with previous
        push esi
        push edi
        mov edi, [.uniq_prev]
        call cmd_diff_files.diff_cmp_line
        pop edi
        pop esi
        jc .uniq_dup

        ; Lines differ - flush previous
        call .uniq_emit
        mov dword [.uniq_count], 1
        jmp .uniq_save_prev

.uniq_dup:
        inc dword [.uniq_count]
        jmp .uniq_advance

.uniq_save_prev:
        mov eax, [.uniq_cur]
        mov [.uniq_prev], eax
.uniq_advance:
        ; Skip to next line
.uniq_skip:
        cmp byte [esi], 0
        je .uniq_flush
        cmp byte [esi], 0x0A
        je .uniq_skipn
        inc esi
        jmp .uniq_skip
.uniq_skipn:
        inc esi
        jmp .uniq_loop

.uniq_flush:
        cmp dword [.uniq_prev], 0
        je .uniq_done
        call .uniq_emit
.uniq_done:
        popad
        ret

.uniq_emit:
        pushad
        ; Check -d flag (bit 3)
        mov eax, 3
        call test_flag
        jnc .uniq_no_d
        cmp dword [.uniq_count], 1
        je .uniq_emit_skip

.uniq_no_d:
        ; Check -c flag (bit 2)
        mov eax, 2
        call test_flag
        jnc .uniq_no_c
        call vga_set_info
        mov eax, [.uniq_count]
        call vga_print_dec
        mov al, ' '
        call vga_putchar
        call vga_reset_color
.uniq_no_c:
        mov esi, [.uniq_prev]
.uniq_pl:
        mov al, [esi]
        cmp al, 0
        je .uniq_pnl
        cmp al, 0x0A
        je .uniq_pnl
        call vga_putchar
        inc esi
        jmp .uniq_pl
.uniq_pnl:
        call vga_newline
.uniq_emit_skip:
        popad
        ret

.uniq_usage:
        call vga_set_error
        mov esi, msg_need_filename
        call vga_print
        call vga_reset_color
        popad
        ret
.uniq_nf:
        call vga_set_error
        mov esi, msg_file_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

.uniq_prev:   dd 0
.uniq_cur:    dd 0
.uniq_count:  dd 0

;---------------------------------------
; Command: rev - Reverse each line of a file
;---------------------------------------
cmd_rev_file:
        pushad
        mov edi, filename_buf
        call copy_word
        cmp byte [filename_buf], 0
        jne .rev_from_file
        call shell_use_stdin_as_input
        jc .rev_usage
        jmp .rev_loaded

.rev_from_file:
        mov esi, filename_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .rev_nf
        mov edi, PROGRAM_BASE
        add edi, ecx
        mov byte [edi], 0
.rev_loaded:

        mov esi, PROGRAM_BASE
.rev_loop:
        cmp byte [esi], 0
        je .rev_done
        ; Find end of line
        mov edi, esi
.rev_find_eol:
        cmp byte [edi], 0
        je .rev_eol
        cmp byte [edi], 0x0A
        je .rev_eol
        inc edi
        jmp .rev_find_eol
.rev_eol:
        mov ebx, edi
        cmp edi, esi
        je .rev_empty_line
        dec edi
.rev_print_rev:
        mov al, [edi]
        call vga_putchar
        cmp edi, esi
        je .rev_next
        dec edi
        jmp .rev_print_rev
.rev_empty_line:
.rev_next:
        call vga_newline
        mov esi, ebx
        cmp byte [esi], 0x0A
        jne .rev_done
        inc esi
        jmp .rev_loop
.rev_done:
        popad
        ret
.rev_usage:
        call vga_set_error
        mov esi, msg_need_filename
        call vga_print
        call vga_reset_color
        popad
        ret
.rev_nf:
        call vga_set_error
        mov esi, msg_file_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: tac - Print file lines in reverse order
;---------------------------------------
cmd_tac_file:
        pushad
        mov edi, filename_buf
        call copy_word
        cmp byte [filename_buf], 0
        jne .tac_from_file
        call shell_use_stdin_as_input
        jc .tac_usage
        jmp .tac_loaded

.tac_from_file:
        mov esi, filename_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .tac_nf
        mov edi, PROGRAM_BASE
        add edi, ecx
        mov byte [edi], 0
.tac_loaded:

        ; Build line pointer table at PROGRAM_BASE + 0x10000
        mov esi, PROGRAM_BASE
        mov edi, PROGRAM_BASE + 0x10000
        mov dword [.tac_lines], 0
        mov [edi], esi
        add edi, 4
        inc dword [.tac_lines]

.tac_scan:
        cmp byte [esi], 0
        je .tac_print
        cmp byte [esi], 0x0A
        jne .tac_next_ch
        inc esi
        cmp byte [esi], 0
        je .tac_print
        mov [edi], esi
        add edi, 4
        inc dword [.tac_lines]
        jmp .tac_scan
.tac_next_ch:
        inc esi
        jmp .tac_scan

.tac_print:
        mov ecx, [.tac_lines]
        cmp ecx, 0
        je .tac_done
.tac_print_loop:
        dec ecx
        mov esi, PROGRAM_BASE + 0x10000
        mov esi, [esi + ecx * 4]
.tac_pline:
        mov al, [esi]
        cmp al, 0
        je .tac_pnl
        cmp al, 0x0A
        je .tac_pnl
        call vga_putchar
        inc esi
        jmp .tac_pline
.tac_pnl:
        call vga_newline
        cmp ecx, 0
        jne .tac_print_loop
.tac_done:
        popad
        ret
.tac_usage:
        call vga_set_error
        mov esi, msg_need_filename
        call vga_print
        call vga_reset_color
        popad
        ret
.tac_nf:
        call vga_set_error
        mov esi, msg_file_not_found
        call vga_print
        call vga_reset_color
        popad
        ret
.tac_lines: dd 0

;---------------------------------------
; Command: alias - Define or list command aliases
; Usage: alias              (list all)
;        alias NAME CMD     (define alias)
;---------------------------------------
cmd_alias:
        pushad
        cmp byte [esi], 0
        je .alias_list

        ; Parse alias name
        mov edi, filename_buf
        call copy_word
        call skip_spaces
        cmp byte [esi], 0
        je .alias_show_one

        ; Find existing or empty slot
        mov ecx, [alias_count]
        xor ebx, ebx
        mov edx, alias_table
.alias_find:
        cmp ebx, ecx
        jge .alias_new_slot
        push esi
        mov esi, filename_buf
        mov edi, edx
        call str_compare
        pop esi
        je .alias_update
        add edx, ALIAS_ENTRY_SIZE
        inc ebx
        jmp .alias_find

.alias_new_slot:
        cmp ecx, ALIAS_MAX
        jge .alias_full
        mov eax, ecx
        imul eax, ALIAS_ENTRY_SIZE
        lea edx, [alias_table + eax]
        inc dword [alias_count]

.alias_update:
        push esi
        mov esi, filename_buf
        mov edi, edx
        mov ecx, ALIAS_NAME_LEN - 1
.alias_cpn:
        lodsb
        stosb
        cmp al, 0
        je .alias_nd
        dec ecx
        jnz .alias_cpn
        mov byte [edi], 0
.alias_nd:
        pop esi
        lea edi, [edx + ALIAS_NAME_LEN]
        mov ecx, ALIAS_CMD_LEN - 1
.alias_cpc:
        lodsb
        stosb
        cmp al, 0
        je .alias_cd
        dec ecx
        jnz .alias_cpc
        mov byte [edi], 0
.alias_cd:
        mov esi, msg_alias_set
        call vga_print
        popad
        ret

.alias_list:
        mov ecx, [alias_count]
        cmp ecx, 0
        je .alias_none
        xor ebx, ebx
        mov edx, alias_table
.alias_ll:
        cmp ebx, ecx
        jge .alias_ld
        call vga_set_info
        mov esi, edx
        call vga_print
        call vga_reset_color
        mov al, '='
        call vga_putchar
        lea esi, [edx + ALIAS_NAME_LEN]
        call vga_print
        call vga_newline
        add edx, ALIAS_ENTRY_SIZE
        inc ebx
        jmp .alias_ll
.alias_ld:
        popad
        ret

.alias_none:
        mov esi, msg_no_aliases
        call vga_print
        popad
        ret

.alias_show_one:
        mov ecx, [alias_count]
        xor ebx, ebx
        mov edx, alias_table
.alias_sf:
        cmp ebx, ecx
        jge .alias_snf
        push esi
        mov esi, filename_buf
        mov edi, edx
        call str_compare
        pop esi
        je .alias_sp
        add edx, ALIAS_ENTRY_SIZE
        inc ebx
        jmp .alias_sf
.alias_sp:
        lea esi, [edx + ALIAS_NAME_LEN]
        call vga_print
        call vga_newline
        popad
        ret
.alias_snf:
        mov esi, filename_buf
        call vga_print
        mov esi, msg_not_found_w
        call vga_print
        popad
        ret

.alias_full:
        call vga_set_error
        mov esi, msg_table_full
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: history - Show command history
;---------------------------------------
cmd_history:
        pushad
        mov ecx, [hist_count]
        cmp ecx, 0
        je .hist_empty
        xor ebx, ebx
.hist_loop:
        cmp ebx, ecx
        jge .hist_done
        call vga_set_info
        mov eax, ebx
        inc eax
        call vga_print_dec
        call vga_reset_color
        mov al, ' '
        call vga_putchar
        mov eax, ebx
        imul eax, HIST_ENTRY_SIZE
        lea esi, [hist_buf + eax]
        call vga_print
        call vga_newline
        inc ebx
        jmp .hist_loop
.hist_done:
        popad
        ret
.hist_empty:
        mov esi, msg_no_history
        call vga_print
        popad
        ret

;---------------------------------------
; Command: which - Show if a name is built-in or external
;---------------------------------------
cmd_which:
        pushad
        mov edi, which_name_buf
        call copy_word
        cmp byte [which_name_buf], 0
        je .which_usage

        ; The command table is the only list of built-in names.
        mov ebx, cmd_table
.which_check:
        mov edi, [ebx]
        test edi, edi
        jz .which_try_fs
        mov esi, which_name_buf
        call str_compare
        jz .which_builtin
        add ebx, CMD_ENTRY_SIZE
        jmp .which_check

.which_try_fs:
        ; First check current directory
        call hbfs_load_root_dir
        mov esi, which_name_buf
        call hbfs_find_file
        jnc .which_found_cwd

        ; Search PATH directories
        call path_save_cwd
        mov esi, path_env_name
        mov edi, path_search_buf
        call env_get_var
        jc .which_path_done

        mov esi, path_search_buf
.which_path_next:
        cmp byte [esi], 0
        je .which_path_done
        mov edi, temp_path_buf
.which_pcopy:
        lodsb
        cmp al, ':'
        je .which_pready
        cmp al, 0
        je .which_plast
        stosb
        jmp .which_pcopy
.which_plast:
        dec esi
.which_pready:
        mov byte [edi], 0
        push esi
        call path_restore_cwd

        mov esi, temp_path_buf
        call cmd_cd_internal
        test eax, eax
        jnz .which_pskip

        call hbfs_load_root_dir
        mov esi, which_name_buf
        call hbfs_find_file
        jc .which_pskip

        ; Found in this PATH directory
        call path_restore_cwd
        pop esi
        ; Print: "name is /dir/name (external)"
        mov esi, which_name_buf
        call vga_print
        mov esi, msg_is_str
        call vga_print
        mov esi, temp_path_buf
        call vga_print
        mov al, '/'
        call vga_putchar
        mov esi, which_name_buf
        call vga_print
        mov esi, msg_external
        call vga_print
        popad
        ret

.which_pskip:
        pop esi
        jmp .which_path_next

.which_path_done:
        call path_restore_cwd
        ; Not found anywhere
        mov esi, which_name_buf
        call vga_print
        mov esi, msg_not_found_w
        call vga_print
        popad
        ret

.which_found_cwd:
        ; Show as ./name (external)
        mov esi, which_name_buf
        call vga_print
        mov esi, msg_is_str
        call vga_print
        ; Show cwd path
        mov edi, temp_path_buf
        call build_cwd_path
        mov esi, temp_path_buf
        call vga_print
        mov al, '/'
        call vga_putchar
        mov esi, which_name_buf
        call vga_print
        mov esi, msg_external
        call vga_print
        popad
        ret

.which_builtin:
        mov esi, which_name_buf
        call vga_print
        mov esi, msg_builtin
        call vga_print
        popad
        ret

.which_usage:
        call vga_set_error
        mov esi, msg_need_filename
        call vga_print
        call vga_reset_color
        popad
        ret


;---------------------------------------
; Command: sleep - Sleep for N seconds
;---------------------------------------
cmd_sleep:
        pushad
        xor eax, eax
.sleep_parse:
        movzx ecx, byte [esi]
        cmp cl, '0'
        jb .sleep_do
        cmp cl, '9'
        ja .sleep_do
        imul eax, 10
        sub cl, '0'
        add eax, ecx
        inc esi
        jmp .sleep_parse

.sleep_do:
        cmp eax, 0
        je .sleep_usage
        push eax
        mov esi, msg_sleeping
        call vga_print
        mov eax, [esp]
        call vga_print_dec
        mov esi, msg_sleep_sec
        call vga_print
        pop eax
        imul eax, 100
        mov ebx, [tick_count]
        add ebx, eax
.sleep_wait:
        hlt
        call svc_tick
        cmp byte [ctrl_c_flag], 0
        jne .sleep_abort
        mov eax, [tick_count]
        cmp eax, ebx
        jl .sleep_wait
        popad
        ret

.sleep_abort:
        mov byte [ctrl_c_flag], 0
        popad
        ret

.sleep_usage:
        call vga_set_error
        mov esi, msg_sleep_usage
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: watch - Repeat a command every N seconds
; Usage: watch N command...
;---------------------------------------
cmd_watch:
        pushad
        ; Parse integer interval
        xor eax, eax
.watch_parse_n:
        movzx ecx, byte [esi]
        cmp cl, '0'
        jb .watch_got_n
        cmp cl, '9'
        ja .watch_got_n
        imul eax, 10
        sub cl, '0'
        add eax, ecx
        inc esi
        jmp .watch_parse_n
.watch_got_n:
        cmp eax, 0
        je .watch_usage
        mov [watch_interval], eax
        ; Skip space
        cmp byte [esi], ' '
        jne .watch_no_space
        inc esi
.watch_no_space:
        ; Copy remaining command into watch_cmd_buf
        mov edi, watch_cmd_buf
        mov ecx, 255
.watch_copy_cmd:
        lodsb
        cmp al, 0
        je .watch_cmd_done
        stosb
        dec ecx
        jnz .watch_copy_cmd
.watch_cmd_done:
        mov byte [edi], 0

.watch_loop:
        ; Ctrl-C check
        cmp byte [ctrl_c_flag], 0
        jne .watch_ctrlc

        ; Clear screen
        call vga_clear
        ; Print header
        mov esi, msg_watch_hdr
        call vga_print
        mov esi, watch_cmd_buf
        call vga_print
        mov al, 0x0A
        call vga_putchar
        mov esi, msg_watch_sep
        call vga_print

        ; Execute the command
        mov esi, watch_cmd_buf
        mov edi, line_buffer
        mov ecx, 255
.watch_copy_lb:
        lodsb
        stosb
        cmp al, 0
        je .watch_exec
        dec ecx
        jnz .watch_copy_lb
.watch_exec:
        mov esi, line_buffer
        call shell_dispatch_core

        ; Sleep N seconds
        mov eax, [watch_interval]
        imul eax, 100
        mov ebx, [tick_count]
        add ebx, eax
.watch_sleep:
        hlt
        cmp byte [ctrl_c_flag], 0
        jne .watch_ctrlc
        mov eax, [tick_count]
        cmp eax, ebx
        jl .watch_sleep

        jmp .watch_loop

.watch_ctrlc:
        mov byte [ctrl_c_flag], 0
        popad
        ret

.watch_usage:
        call vga_set_error
        mov esi, msg_watch_usage
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: color - Set terminal foreground/background color
; Usage: color FG [BG]  (hex values 0-F)
;---------------------------------------
cmd_color:
        pushad
        cmp byte [esi], 0
        je .color_usage

        movzx eax, byte [esi]
        call .color_hex_val
        jc .color_usage
        mov ebx, eax
        inc esi

        call skip_spaces
        cmp byte [esi], 0
        je .color_set

        movzx eax, byte [esi]
        call .color_hex_val
        jc .color_usage
        shl eax, 4
        or ebx, eax

.color_set:
        mov [vga_color], bl
        mov esi, msg_color_set
        call vga_print
        popad
        ret

.color_usage:
        mov esi, msg_color_usage
        call vga_print
        popad
        ret

.color_hex_val:
        cmp al, '0'
        jb .chv_fail
        cmp al, '9'
        jbe .chv_digit
        or al, 0x20
        cmp al, 'a'
        jb .chv_fail
        cmp al, 'f'
        ja .chv_fail
        sub al, 'a' - 10
        clc
        ret
.chv_digit:
        sub al, '0'
        clc
        ret
.chv_fail:
        stc
        ret

;---------------------------------------
; Command: size - Show file size and type
;---------------------------------------
cmd_size_file:
        pushad
        mov edi, filename_buf
        call copy_word
        cmp byte [filename_buf], 0
        je .size_usage

        mov esi, filename_buf
        call hbfs_find_file_global
        jc .size_nf

        call vga_set_info
        mov esi, filename_buf
        call vga_print
        mov esi, msg_file_colon
        call vga_print
        call vga_reset_color

        mov eax, [edi + DIRENT_SIZE]
        call vga_print_dec
        mov esi, msg_size_bytes
        call vga_print

        mov eax, [edi + DIRENT_BLOCK_COUNT]
        call vga_print_dec
        mov esi, msg_size_blocks
        call vga_print

        movzx eax, byte [edi + DIRENT_TYPE]
        cmp al, FTYPE_TEXT
        je .size_text
        cmp al, FTYPE_DIR
        je .size_dir
        cmp al, FTYPE_EXEC
        je .size_exec
        cmp al, FTYPE_BATCH
        je .size_batch
        mov esi, msg_type_unknown
        jmp .size_ptype
.size_text:
        mov esi, msg_type_text
        jmp .size_ptype
.size_dir:
        mov esi, msg_type_dir
        jmp .size_ptype
.size_exec:
        mov esi, msg_type_exec
        jmp .size_ptype
.size_batch:
        mov esi, msg_type_batch
.size_ptype:
        call vga_print
        ; Restore CWD if global search changed it
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .size_no_restore
        call gff_restore_cwd
.size_no_restore:
        popad
        ret

.size_usage:
        call vga_set_error
        mov esi, msg_need_filename
        call vga_print
        call vga_reset_color
        popad
        ret
.size_nf:
        call vga_set_error
        mov esi, msg_file_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: strings - Extract printable strings from a file
; Flags: -n N  minimum string length (default 4)
;---------------------------------------
cmd_strings_file:
        pushad
        mov edi, filename_buf
        call copy_word
        cmp byte [filename_buf], 0
        je .strings_usage

        mov dword [strings_min_len], 4
        mov eax, [cmd_flag_num]
        cmp eax, 0
        je .strings_read
        mov [strings_min_len], eax

.strings_read:
        mov esi, filename_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .strings_nf
        mov [.strings_total], ecx

        mov esi, PROGRAM_BASE
        xor ebx, ebx            ; run length
        mov edx, esi             ; run start
.strings_scan:
        cmp ecx, 0
        je .strings_flush
        movzx eax, byte [esi]
        cmp al, 0x20
        jb .strings_check_ws
        cmp al, 0x7E
        ja .strings_not_print
        cmp ebx, 0
        jne .strings_cont
        mov edx, esi
.strings_cont:
        inc ebx
        inc esi
        dec ecx
        jmp .strings_scan

.strings_check_ws:
        cmp al, 9
        je .strings_ws
        cmp al, 10
        je .strings_ws
        cmp al, 13
        je .strings_ws
        jmp .strings_not_print
.strings_ws:
        cmp ebx, 0
        jne .strings_cont
        mov edx, esi
        jmp .strings_cont

.strings_not_print:
        call .strings_flush_run
        inc esi
        dec ecx
        jmp .strings_scan

.strings_flush:
        call .strings_flush_run
        popad
        ret

.strings_flush_run:
        cmp ebx, [strings_min_len]
        jb .strings_reset
        push esi
        push ecx
        mov esi, edx
        mov ecx, ebx
.strings_ploop:
        mov al, [esi]
        call vga_putchar
        inc esi
        dec ecx
        jnz .strings_ploop
        call vga_newline
        pop ecx
        pop esi
.strings_reset:
        xor ebx, ebx
        ret

.strings_usage:
        call vga_set_error
        mov esi, msg_need_filename
        call vga_print
        call vga_reset_color
        popad
        ret
.strings_nf:
        call vga_set_error
        mov esi, msg_file_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

.strings_total: dd 0

;---------------------------------------
; Command: mouse - Show PS/2 mouse status
;---------------------------------------
cmd_mouse_status:
        pushad
        cmp byte [mouse_present], 0
        je .mouse_not_present

        call vga_set_info
        mov esi, msg_mouse_hdr
        call vga_print

        ; Position
        mov esi, msg_mouse_pos
        call vga_print
        mov eax, [mouse_x]
        call vga_print_dec
        mov al, ','
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov eax, [mouse_y]
        call vga_print_dec
        call vga_newline

        ; Buttons
        mov esi, msg_mouse_btn
        call vga_print
        movzx eax, byte [mouse_buttons]
        test al, 0x01
        jz .no_left
        mov esi, msg_mouse_left
        call vga_print
.no_left:
        test byte [mouse_buttons], 0x02
        jz .no_right
        mov esi, msg_mouse_right
        call vga_print
.no_right:
        test byte [mouse_buttons], 0x04
        jz .no_middle
        mov esi, msg_mouse_mid
        call vga_print
.no_middle:
        ; If no buttons, print "none"
        cmp byte [mouse_buttons], 0
        jne .btn_done
        mov esi, msg_mouse_none
        call vga_print
.btn_done:
        call vga_newline
        call vga_reset_color
        popad
        ret

.mouse_not_present:
        call vga_set_error
        mov esi, msg_mouse_absent
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: dir/ls - List directory
; Flags: -l  long format (type, size, blocks, name)
;        -s  sort by size, largest first (pointer sort + long display)
;---------------------------------------
cmd_list_dir:
        pushad
        ; `ls path` / `dir path` list the named directory. The listing code
        ; below only ever looks at the current directory, so enter the path,
        ; list, and come back. Flags are already in cmd_flags, but ESI still
        ; points at them.
        mov ebx, esi                    ; keep the tail for the listing body
        call skip_flag_words
        cmp byte [esi], 0
        je .cld_wrap_body
        mov edi, list_arg_buf
        mov ecx, 255
        call copy_word_n
        call path_save_cwd
        mov esi, list_arg_buf
        call cmd_cd_internal
        test eax, eax
        js .cld_wrap_missing
        mov esi, ebx
        call cmd_list_dir_body
        call path_restore_cwd
        popad
        ret
.cld_wrap_missing:
        call path_restore_cwd
        call vga_set_error
        mov esi, msg_no_such_dir
        call vga_print
        call vga_reset_color
        popad
        ret
.cld_wrap_body:
        mov esi, ebx
        call cmd_list_dir_body
        popad
        ret

cmd_list_dir_body:
        pushad
        ; VFS virtual directories (proc/dev/tmp): bypass HBFS listing
        cmp dword [current_dir_lba], 0xFFFFFFFF
        jne .cld_hbfs_ok
        jmp .cld_vfs_list       ; unconditional near jump — no short-range limit
.cld_hbfs_ok:
        call hbfs_load_root_dir

        ; Check for -s flag (sort by size, largest first)
        mov eax, 18             ; 's' - 'a'
        call test_flag
        jc .sort_format

        ; Check for -l flag (long format)
        mov eax, 11             ; 'l' - 'a'
        call test_flag
        jc .long_format

        ; Short format: just filenames in columns
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        xor ebx, ebx           ; File counter
        xor edx, edx           ; Column counter

.short_loop:
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .short_next
        cmp byte [edi + DIRENT_TYPE], FTYPE_STREAM
        je .short_next

        inc ebx

        ; Set color by type
        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        je .sc_dir
        cmp byte [edi + DIRENT_TYPE], FTYPE_EXEC
        je .sc_exec
        cmp byte [edi + DIRENT_TYPE], FTYPE_BATCH
        je .sc_batch
        cmp byte [edi + DIRENT_TYPE], FTYPE_LINK
        je .sc_link
        call vga_reset_color
        jmp .sc_print
.sc_dir:
        call vga_set_info
        jmp .sc_print
.sc_exec:
        mov byte [vga_color], COLOR_EXEC
        jmp .sc_print
.sc_batch:
        mov byte [vga_color], COLOR_BATCH
        jmp .sc_print
.sc_link:
        call vga_set_info
.sc_print:
        ; Print filename padded to 16 chars
        push esi
        push ecx
        mov esi, edi
        xor ecx, ecx
.sc_name:
        lodsb
        test al, al
        jz .sc_pad
        call vga_putchar
        inc ecx
        jmp .sc_name
.sc_pad:
        cmp ecx, 16
        jge .sc_col
        mov al, ' '
        call vga_putchar
        inc ecx
        jmp .sc_pad
.sc_col:
        pop ecx
        pop esi
        call vga_reset_color
        inc edx
        cmp edx, 4             ; 4 columns
        jl .short_next
        mov al, 0x0A
        call vga_putchar
        xor edx, edx

.short_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jnz .short_loop

        ; Final newline if not already at start of line
        test edx, edx
        jz .short_summary
        mov al, 0x0A
        call vga_putchar
.short_summary:
        mov esi, msg_dir_count
        call vga_print
        mov eax, ebx
        call vga_print_dec
        mov esi, msg_dir_files
        call vga_print
        popad
        ret

.long_format:
        mov byte [vga_color], COLOR_HEADER
        mov esi, dir_header
        call vga_print
        call vga_reset_color
        mov esi, dir_separator
        call vga_print

        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        xor ebx, ebx           ; File counter

.loop:
        cmp byte [edi + 253], FTYPE_FREE
        je .next
        cmp byte [edi + 253], FTYPE_STREAM
        je .next

        inc ebx

        ; Print type indicator
        cmp byte [edi + 253], FTYPE_DIR
        je .type_dir
        cmp byte [edi + 253], FTYPE_EXEC
        je .type_exec
        cmp byte [edi + 253], FTYPE_BATCH
        je .type_batch
        cmp byte [edi + 253], FTYPE_LINK
        je .type_link
        ; Default: text file
        call vga_reset_color
        mov esi, type_text
        call vga_print
        jmp .print_size
.type_link:
        call vga_set_info
        mov esi, type_link
        call vga_print
        jmp .print_size
.type_dir:
        call vga_set_info
        mov esi, type_dir
        call vga_print
        jmp .print_size
.type_exec:
        mov byte [vga_color], COLOR_EXEC
        mov esi, type_exec
        call vga_print
        jmp .print_size
.type_batch:
        mov byte [vga_color], COLOR_BATCH
        mov esi, type_batch
        call vga_print

.print_size:
        ; Size and timestamp are secondary: dim, so names stay dominant.
        call vga_set_dim
        mov al, ' '
        call vga_putchar

        ; Print file size right-aligned in 9-char field
        mov eax, [edi + 256]
        mov edx, 9
        call vga_print_dec_width

        mov al, ' '
        call vga_putchar

        ; Print modified timestamp as YYYY-MM-DD HH:MM
        push ebx
        mov ebx, [edi + 272]        ; DIRENT_MODIFIED (packed RTC)
        ; Extract year: bits 31-25 + 2000
        mov eax, ebx
        shr eax, 25
        and eax, 0x7F
        add eax, 2000
        call vga_print_dec
        mov al, '-'
        call vga_putchar
        ; Extract month: bits 24-21
        mov eax, ebx
        shr eax, 21
        and eax, 0x0F
        cmp eax, 10
        jge .mon_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.mon_ok:
        call vga_print_dec
        mov al, '-'
        call vga_putchar
        ; Extract day: bits 20-16
        mov eax, ebx
        shr eax, 16
        and eax, 0x1F
        cmp eax, 10
        jge .day_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.day_ok:
        call vga_print_dec
        mov al, ' '
        call vga_putchar
        ; Extract hour: bits 15-11
        mov eax, ebx
        shr eax, 11
        and eax, 0x1F
        cmp eax, 10
        jge .hour_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.hour_ok:
        call vga_print_dec
        mov al, ':'
        call vga_putchar
        ; Extract minute: bits 10-5
        mov eax, ebx
        shr eax, 5
        and eax, 0x3F
        cmp eax, 10
        jge .tmin_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.tmin_ok:
        call vga_print_dec
        pop ebx

        mov al, ' '
        call vga_putchar

        ; Print filename
        call vga_reset_color
        push esi
        mov esi, edi
        call vga_print
        pop esi

        call vga_reset_color
        mov al, 0x0A
        call vga_putchar

.next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jnz .loop

        ; Print summary
        mov esi, msg_dir_count
        call vga_print
        mov eax, ebx
        call vga_print_dec
        mov esi, msg_dir_files
        call vga_print

        popad
        ret

;---------------------------------------
; -s: sort entries by size (largest first) then display in long format.
; Collects valid-entry pointers into path_search_buf, insertion-sorts
; them descending by file size, then prints each entry.
;---------------------------------------
.sort_format:
        ; Phase 1: collect pointers of valid entries
        ; path_search_buf[0]   = count (dword)
        ; path_search_buf[4..] = entry pointers (dwords)
        call hbfs_get_max_entries
        mov ecx, eax            ; ECX = total dir slots
        mov edi, hbfs_dir_buf
        mov esi, path_search_buf + 4
        xor ebx, ebx            ; EBX = valid count
.sf_col:
        test ecx, ecx
        jz .sf_col_done
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .sf_col_next
        cmp byte [edi + DIRENT_TYPE], FTYPE_STREAM
        je .sf_col_next
        mov [esi], edi
        add esi, 4
        inc ebx
.sf_col_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jmp .sf_col
.sf_col_done:
        mov [path_search_buf], ebx      ; save count

        ; Phase 2: insertion sort descending by [ptr + 256] (file size)
        ; EBX = count
        cmp ebx, 2
        jl .sf_print            ; 0 or 1 entries: already sorted
        mov ecx, ebx
        dec ecx                 ; N-1 outer passes
        mov esi, path_search_buf + 8    ; start from element [1]
.sf_outer:
        mov edi, esi            ; insertion slot
        mov eax, [esi]          ; current entry ptr
        mov edx, [eax + 256]    ; current file size
.sf_inner:
        cmp edi, path_search_buf + 4   ; at array start?
        jbe .sf_place
        mov ebx, [edi - 4]      ; previous entry ptr
        cmp edx, [ebx + 256]    ; current > previous?
        jnbe .sf_place          ; no: stop shifting
        mov [edi], ebx          ; shift previous right
        sub edi, 4
        jmp .sf_inner
.sf_place:
        mov [edi], eax          ; place current element
        add esi, 4
        dec ecx
        jnz .sf_outer

.sf_print:
        ; Phase 3: print in long format (header + sorted entries + summary)
        mov byte [vga_color], COLOR_HEADER
        mov esi, dir_header
        call vga_print
        call vga_reset_color
        mov esi, dir_separator
        call vga_print

        mov ecx, [path_search_buf]      ; entry count
        xor ebx, ebx                    ; printed count
        test ecx, ecx
        jnz .sf_ploop                   ; non-zero: run loop (+7 bytes forward)
        jmp .sf_pdone                   ; zero: skip to summary
.sf_ploop:
        push ecx                        ; save remaining count
        mov eax, ebx
        shl eax, 2
        mov edi, [path_search_buf + 4 + eax]   ; current entry ptr

        ; Type indicator + color
        cmp byte [edi + 253], FTYPE_DIR
        je .sf_ptype_dir
        cmp byte [edi + 253], FTYPE_EXEC
        je .sf_ptype_exec
        cmp byte [edi + 253], FTYPE_BATCH
        je .sf_ptype_batch
        cmp byte [edi + 253], FTYPE_LINK
        je .sf_ptype_link
        call vga_reset_color
        push esi
        mov esi, type_text
        call vga_print
        pop esi
        jmp .sf_psize
.sf_ptype_dir:
        call vga_set_info
        push esi
        mov esi, type_dir
        call vga_print
        pop esi
        jmp .sf_psize
.sf_ptype_exec:
        mov byte [vga_color], COLOR_EXEC
        push esi
        mov esi, type_exec
        call vga_print
        pop esi
        jmp .sf_psize
.sf_ptype_batch:
        mov byte [vga_color], COLOR_BATCH
        push esi
        mov esi, type_batch
        call vga_print
        pop esi
        jmp .sf_psize
.sf_ptype_link:
        call vga_set_info
        push esi
        mov esi, type_link
        call vga_print
        pop esi

.sf_psize:
        call vga_reset_color
        mov al, ' '
        call vga_putchar
        mov eax, [edi + 256]    ; file size
        mov edx, 9
        call vga_print_dec_width
        mov al, ' '
        call vga_putchar

        ; Timestamp (packed RTC at [edi+272])
        push ebx
        mov ebx, [edi + 272]
        mov eax, ebx
        shr eax, 25
        and eax, 0x7F
        add eax, 2000
        call vga_print_dec
        mov al, '-'
        call vga_putchar
        mov eax, ebx
        shr eax, 21
        and eax, 0x0F
        cmp eax, 10
        jge .sf_mon_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.sf_mon_ok:
        call vga_print_dec
        mov al, '-'
        call vga_putchar
        mov eax, ebx
        shr eax, 16
        and eax, 0x1F
        cmp eax, 10
        jge .sf_day_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.sf_day_ok:
        call vga_print_dec
        mov al, ' '
        call vga_putchar
        mov eax, ebx
        shr eax, 11
        and eax, 0x1F
        cmp eax, 10
        jge .sf_hr_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.sf_hr_ok:
        call vga_print_dec
        mov al, ':'
        call vga_putchar
        mov eax, ebx
        shr eax, 5
        and eax, 0x3F
        cmp eax, 10
        jge .sf_mn_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.sf_mn_ok:
        call vga_print_dec
        pop ebx

        mov al, ' '
        call vga_putchar
        push esi
        mov esi, edi            ; filename at offset 0
        call vga_print
        pop esi
        call vga_reset_color
        mov al, 0x0A
        call vga_putchar

        pop ecx                 ; restore remaining count
        inc ebx                 ; advance index / printed count
        dec ecx
        jz .sf_pnext_done
        jmp .sf_ploop
.sf_pnext_done:
        jmp .sf_pdone
.sf_pdone:
        mov esi, msg_dir_count
        call vga_print
        mov eax, ebx
        call vga_print_dec
        mov esi, msg_dir_files
        call vga_print
        popad
        ret

;---------------------------------------
; VFS virtual-directory listing for cmd_list_dir
; Used when current_dir_lba == 0xFFFFFFFF (proc/dev/tmp)
;---------------------------------------
.cld_vfs_list:
        ; Build CWD path into path_search_buf (e.g. "/proc")
        mov edi, path_search_buf
        call build_cwd_path
        xor ebp, ebp            ; EBP = entry index
        xor ebx, ebx            ; EBX = file count
        xor edx, edx            ; EDX = column counter

.cld_vfs_loop:
        ; vfs_readdir(EBX=path, ECX=name_buf, EDX=index) -> EAX=type or -1
        push ebp
        push ebx
        push edx
        mov  ebx, path_search_buf
        lea  ecx, [path_search_buf + 256]
        mov  edx, ebp
        call vfs_readdir
        pop  edx
        pop  ebx
        pop  ebp
        cmp  eax, -1
        je   .cld_vfs_done

        ; Set display colour by entry type
        cmp  eax, FTYPE_DIR
        je   .cld_vfs_dir
        cmp  eax, FTYPE_EXEC
        je   .cld_vfs_exec
        call vga_reset_color
        jmp  .cld_vfs_print
.cld_vfs_dir:
        call vga_set_info
        jmp  .cld_vfs_print
.cld_vfs_exec:
        mov  byte [vga_color], COLOR_EXEC

.cld_vfs_print:
        push esi
        push ecx
        lea  esi, [path_search_buf + 256]   ; name scratch
        xor  ecx, ecx
.cld_vfs_nm:
        lodsb
        test al, al
        jz   .cld_vfs_pad
        call vga_putchar
        inc  ecx
        jmp  .cld_vfs_nm
.cld_vfs_pad:
        cmp  ecx, 16
        jge  .cld_vfs_col
        mov  al, ' '
        call vga_putchar
        inc  ecx
        jmp  .cld_vfs_pad
.cld_vfs_col:
        pop  ecx
        pop  esi
        call vga_reset_color
        inc  ebx                ; count++
        inc  edx                ; column++
        cmp  edx, 4
        jl   .cld_vfs_no_nl
        mov  al, 0x0A
        call vga_putchar
        xor  edx, edx
.cld_vfs_no_nl:
        inc  ebp                ; next index
        jmp  .cld_vfs_loop

.cld_vfs_done:
        ; Trailing newline if not at column 0
        test edx, edx
        jz   .cld_vfs_sum
        mov  al, 0x0A
        call vga_putchar
.cld_vfs_sum:
        mov  esi, msg_dir_count
        call vga_print
        mov  eax, ebx
        call vga_print_dec
        mov  esi, msg_dir_files
        call vga_print
        popad
        ret

;---------------------------------------
; Command: del/rm - Delete file
; Flags: -v  verbose (print each deleted filename)
;---------------------------------------
cmd_delete_file:
        pushad
        ; The argument may be a path: `del /a/b` deletes b from /a, and a
        ; wildcard path (`del /tmp/*.log`) expands inside the named directory.
        ; Flags are already recorded; step over them first.
        call skip_flag_words
        call path_split
        cmp byte [path_base_buf], 0
        je .not_found
        call path_enter
        cmp eax, 0
        jne .del_no_dir

        ; Wildcard mode?
        mov esi, path_base_buf
        call str_has_wildcards
        jc .wildcard

        ; Exact filename delete
        mov esi, path_base_buf
        call hbfs_find_file_global
        jc .not_found_leave
        ; -v: print name before delete
        mov eax, 21            ; 'v' - 'a'
        call test_flag
        jnc .del_exact_quiet
        push esi
        mov esi, msg_del_prefix
        call vga_print
        mov esi, edi
        call vga_print
        mov al, 0x0A
        call vga_putchar
        pop esi
.del_exact_quiet:
        call hbfs_delete_file_entry
        ; If CWD was changed by global search, restore it
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .del_no_restore
        call gff_restore_cwd
.del_no_restore:
        mov esi, msg_deleted
        call vga_print
        call path_leave
        popad
        ret

.del_no_dir:
        call path_enter_report
        popad
        ret

.not_found_leave:
        call path_leave
        jmp .not_found

.wildcard:
        call hbfs_load_root_dir
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        xor ebx, ebx                    ; match/delete count

.wc_loop:
        cmp ecx, 0
        je .wc_done
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .wc_next

        push ecx
        push edi
        mov esi, path_base_buf          ; pattern
        call wildcard_match
        pop edi
        pop ecx
        jnc .wc_next

        ; -v: print name before delete
        mov eax, 21            ; 'v' - 'a'
        call test_flag
        jnc .wc_del_quiet
        push esi
        mov esi, msg_del_prefix
        call vga_print
        mov esi, edi
        call vga_print
        mov al, 0x0A
        call vga_putchar
        pop esi
.wc_del_quiet:
        call hbfs_delete_file_entry
        inc ebx

.wc_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jmp .wc_loop

.wc_done:
        cmp ebx, 0
        je .wc_none
        mov esi, msg_deleted
        call vga_print
        call path_leave
        popad
        ret
.wc_none:
        call path_leave
        jmp .not_found

.not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: shutdown - Cleanly power off
;---------------------------------------
cmd_shutdown:
        ; Print shutdown banner (consistent with boot banner style)
        mov al, 0x0A
        call vga_putchar
        mov byte [vga_color], COLOR_HEADER
        mov esi, msg_shutdown_bar
        call vga_print
        call vga_set_info
        mov esi, msg_shutdown
        call vga_print
        call vga_reset_color

        ; Put everything that is only in memory onto the disk before the power
        ; goes: the directory, the bitmap, the superblock, then the drive's own
        ; write cache.
        mov esi, msg_shutdown_sync
        call vga_print
        call hbfs_sync
        test eax, eax
        jz .sync_ok
        mov esi, msg_shutdown_sync_failed
        call vga_print
.sync_ok:

        mov esi, msg_shutdown_done
        call vga_print

        ; Small delay so user can see the message
        mov ecx, 0x3FFFFFF
.delay:
        dec ecx
        jnz .delay

        ; S5 through the machine's own ACPI description. This never returns:
        ; either the power goes, or acpi_poweroff says why and halts.
        call acpi_poweroff

;---------------------------------------
; Command: reboot - Warm reboot the system
;---------------------------------------
cmd_reboot:
        ; Print reboot banner
        mov al, 0x0A
        call vga_putchar
        mov byte [vga_color], COLOR_HEADER
        mov esi, msg_shutdown_bar
        call vga_print
        call vga_set_info
        mov esi, msg_reboot
        call vga_print
        call vga_reset_color

        ; Small delay so user can see the message without feeling stalled
        mov ecx, 0x0800000
.reboot_delay:
        dec ecx
        jnz .reboot_delay

        ; Flush what is only in memory before the machine goes away, then ask
        ; the FADT for the reset register: on a machine that publishes one that
        ; is the only reset that is guaranteed to work.
        call hbfs_sync
        cli
        call acpi_pm_reset

        ; Method 1: 8042 keyboard controller pulse reset.
        ; Wait until input buffer is clear before writing command 0xFE.
        mov ecx, 0x20000
.wait_kbc_ready:
        in al, 0x64
        test al, 0x02
        jz .kbc_ready
        dec ecx
        jnz .wait_kbc_ready
        jmp .try_cf9

.kbc_ready:
        mov al, 0xFE
        out 0x64, al

        ; Give hardware a short window to react.
        mov ecx, 0x200000
.wait_kbc_reset:
        dec ecx
        jnz .wait_kbc_reset

        ; Method 2: QEMU/PC chipset hard reset control register.
.try_cf9:
        mov dx, 0xCF9
        mov al, 0x02
        out dx, al
        mov al, 0x06
        out dx, al

        ; Method 3: Fast A20/reset register.
        in al, 0x92
        or al, 0x01
        out 0x92, al

        ; Method 4: Triple fault fallback.
        lidt [.reboot_null_idt]
        int 0

        ; Should never reach here
.reboot_halt:
        hlt
        jmp .reboot_halt

.reboot_null_idt:
        dw 0
        dd 0

;---------------------------------------
; Command: cat - Display file contents
;---------------------------------------
;---------------------------------------
; Command: head - Show first N lines of a file
; Usage: head [N] filename   or   head -n N filename
;        (default N=10)
;---------------------------------------
cmd_head_file:
        pushad
        ; Check for -n flag first (set by parse_flags)
        mov dword [head_lines], 10
        cmp dword [cmd_flag_num], 0
        je .head_no_flag_num
        mov eax, [cmd_flag_num]
        mov [head_lines], eax
        jmp .head_no_num
.head_no_flag_num:
        cmp byte [esi], 0
        je .head_no_num
        ; Check if first arg is a number (legacy positional syntax)
        cmp byte [esi], '0'
        jl .head_no_num
        cmp byte [esi], '9'
        jg .head_no_num
        ; Parse number
        xor eax, eax
.head_parse_num:
        movzx ebx, byte [esi]
        cmp bl, '0'
        jl .head_num_done
        cmp bl, '9'
        jg .head_num_done
        imul eax, 10
        sub bl, '0'
        add eax, ebx
        inc esi
        jmp .head_parse_num
.head_num_done:
        mov [head_lines], eax
        call skip_spaces
.head_no_num:
        cmp byte [esi], 0
        jne .head_from_file
        call shell_use_stdin_as_input
        jc .head_usage
        jmp .head_have_buf
.head_from_file:
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .head_not_found

        cmp ecx, PROGRAM_MAX_SIZE - 1
        jle .head_size_ok
        mov ecx, PROGRAM_MAX_SIZE - 1
.head_size_ok:
        mov byte [PROGRAM_BASE + ecx], 0
.head_have_buf:
        mov esi, PROGRAM_BASE
        xor ecx, ecx            ; line counter
.head_loop:
        lodsb
        cmp al, 0
        je .head_done
        call vga_putchar
        cmp al, 0x0A
        jne .head_loop
        inc ecx
        cmp ecx, [head_lines]
        jl .head_loop
.head_done:
        popad
        ret
.head_not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret
.head_usage:
        mov esi, msg_head_usage
        call vga_print
        popad
        ret

;---------------------------------------
; Command: tail - Show last N lines of a file
; Usage: tail [N] filename   or   tail -n N filename
;        (default N=10)
;---------------------------------------
cmd_tail_file:
        pushad
        ; Check for -n flag first (set by parse_flags)
        mov dword [head_lines], 10
        cmp dword [cmd_flag_num], 0
        je .tail_no_flag_num
        mov eax, [cmd_flag_num]
        mov [head_lines], eax
        jmp .tail_no_num
.tail_no_flag_num:
        cmp byte [esi], 0
        je .tail_no_num
        ; Check if first arg is a number (legacy positional syntax)
        cmp byte [esi], '0'
        jl .tail_no_num
        cmp byte [esi], '9'
        jg .tail_no_num
        xor eax, eax
.tail_parse_num:
        movzx ebx, byte [esi]
        cmp bl, '0'
        jl .tail_num_done
        cmp bl, '9'
        jg .tail_num_done
        imul eax, 10
        sub bl, '0'
        add eax, ebx
        inc esi
        jmp .tail_parse_num
.tail_num_done:
        mov [head_lines], eax
        call skip_spaces
.tail_no_num:
        cmp byte [esi], 0
        jne .tail_from_file
        call shell_use_stdin_as_input
        jc .tail_usage
        jmp .tail_have_buf
.tail_from_file:
        ; Read file
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .tail_not_found

        cmp ecx, PROGRAM_MAX_SIZE - 1
        jle .tail_size_ok
        mov ecx, PROGRAM_MAX_SIZE - 1
.tail_size_ok:
        mov byte [PROGRAM_BASE + ecx], 0
.tail_have_buf:

        ; Count total lines first
        mov esi, PROGRAM_BASE
        xor ebx, ebx            ; total line count
.tail_count:
        lodsb
        cmp al, 0
        je .tail_counted
        cmp al, 0x0A
        jne .tail_count
        inc ebx
        jmp .tail_count
.tail_counted:
        ; Calculate skip count: total - N
        mov eax, ebx
        sub eax, [head_lines]
        jle .tail_print_all      ; N >= total, print everything
        mov ecx, eax             ; lines to skip

        ; Skip past first ecx lines
        mov esi, PROGRAM_BASE
.tail_skip:
        lodsb
        cmp al, 0
        je .tail_print_done
        cmp al, 0x0A
        jne .tail_skip
        dec ecx
        jnz .tail_skip
        jmp .tail_print

.tail_print_all:
        mov esi, PROGRAM_BASE
.tail_print:
        lodsb
        cmp al, 0
        je .tail_print_done
        call vga_putchar
        jmp .tail_print
.tail_print_done:
        mov al, 0x0A
        call vga_putchar
        popad
        ret
.tail_not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret
.tail_usage:
        mov esi, msg_tail_usage
        call vga_print
        popad
        ret

;---------------------------------------
; Command: cat - Display file contents
; Flags: -n  show line numbers
;---------------------------------------
cmd_cat_file:
        pushad
        cmp byte [esi], 0
        jne .cat_from_file
        call shell_use_stdin_as_input
        jc .cat_usage
        jmp .cat_loaded
.cat_from_file:
        ; A file on a mounted file system that is not the volume itself -
        ; procfs, a share from another machine - has to be read through the
        ; VFS; only the volume's own files go through the HBFS reader.
        mov [.cat_name], esi
        mov ebx, esi
        call vfs_route
        test eax, eax
        jz .cat_hbfs
        cmp byte [eax + VFS_MT_TYPE], VFS_FS_HBFS
        je .cat_hbfs
        mov ebx, [.cat_name]
        mov ecx, FD_FLAG_READ
        call vfs_open
        cmp eax, -1
        je .not_found
        mov [.cat_vfd], eax
        mov ebx, eax
        mov ecx, PROGRAM_BASE
        mov edx, PROGRAM_MAX_SIZE - 1
        call vfs_read
        mov [.cat_size], eax
        mov ebx, [.cat_vfd]
        call vfs_close
        mov ecx, [.cat_size]
        test ecx, ecx
        js .not_found
        jmp .cat_loaded
.cat_hbfs:
        mov esi, [.cat_name]
        mov edi, PROGRAM_BASE   ; Use program area as temp buffer
        call hbfs_read_file
        jc .not_found
.cat_loaded:

        ; ECX = file size from hbfs_read_file
        ; Clamp to buffer size to prevent overflow
        cmp ecx, PROGRAM_MAX_SIZE - 1
        jle .cat_size_ok
        mov ecx, PROGRAM_MAX_SIZE - 1
.cat_size_ok:
        ; Null-terminate the content at the file size boundary
        mov byte [PROGRAM_BASE + ecx], 0

        ; Check for -n flag (line numbers)
        mov eax, 13             ; 'n' - 'a'
        call test_flag
        jc .cat_numbered

        ; Plain output
        mov esi, PROGRAM_BASE
        call vga_print
        mov al, 0x0A
        call vga_putchar
        popad
        ret

.cat_numbered:
        mov esi, PROGRAM_BASE
        xor ebx, ebx           ; line counter
.cat_n_line:
        cmp byte [esi], 0
        je .cat_n_done
        inc ebx
        ; Print line number right-aligned in 4-char field
        push esi
        call vga_set_info
        mov eax, ebx
        mov edx, 4
        call vga_print_dec_width
        mov al, ' '
        call vga_putchar
        call vga_reset_color
        pop esi
        ; Print chars until newline or end
.cat_n_char:
        lodsb
        cmp al, 0
        je .cat_n_done
        call vga_putchar
        cmp al, 0x0A
        jne .cat_n_char
        jmp .cat_n_line
.cat_n_done:
        mov al, 0x0A
        call vga_putchar
        popad
        ret

.cat_usage:
        call vga_set_error
        mov esi, msg_need_filename
        call vga_print
        call vga_reset_color
        popad
        ret

.not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: more - Page-by-page file viewer
; Flags: -n N  lines per page (default 23)
;---------------------------------------
PAGER_LINES equ 23

.cat_name: dd 0
.cat_vfd:  dd 0
.cat_size: dd 0

cmd_more_file:
        pushad
        ; Set page size from -n flag or default
        mov dword [.more_page], PAGER_LINES
        cmp dword [cmd_flag_num], 0
        je .more_default_page
        mov eax, [cmd_flag_num]
        mov [.more_page], eax
.more_default_page:
        cmp byte [esi], 0
        jne .more_from_file
        call shell_use_stdin_as_input
        jc .more_not_found
        jmp .more_have_buf
.more_from_file:
        mov edi, PROGRAM_BASE   ; Use program area as temp buffer
        call hbfs_read_file
        jc .more_not_found

        ; ECX = file size
        cmp ecx, PROGRAM_MAX_SIZE - 1
        jle .more_size_ok
        mov ecx, PROGRAM_MAX_SIZE - 1
.more_size_ok:
        mov byte [PROGRAM_BASE + ecx], 0
.more_have_buf:
        mov esi, PROGRAM_BASE
        xor ecx, ecx            ; Line counter

.more_loop:
        lodsb
        cmp al, 0
        je .more_done

        call vga_putchar

        cmp al, 0x0A             ; Newline?
        jne .more_loop
        inc ecx
        cmp ecx, [.more_page]
        jl .more_loop

        ; Show pager prompt
        push esi
        call vga_set_info
        mov esi, msg_more_prompt
        call vga_print
        call vga_reset_color
        pop esi

        ; Wait for keypress
        call kb_getchar
        cmp al, 27              ; ESC
        je .more_done
        cmp al, 'q'
        je .more_done

        ; Erase the prompt line
        mov al, 0x0D             ; CR
        call vga_putchar
        push esi
        mov esi, msg_more_erase
        call vga_print
        pop esi
        mov al, 0x0D
        call vga_putchar

        xor ecx, ecx            ; Reset line counter
        jmp .more_loop

.more_done:
        mov al, 0x0A
        call vga_putchar
        popad
        ret

.more_not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret
.more_page: dd PAGER_LINES

;---------------------------------------
; Command: write - Write text to file
; Usage: write filename
; Then type content, end with empty line
;---------------------------------------
cmd_write_file:
        pushad

        ; ESI points to filename - copy it
        mov edi, filename_buf
        call copy_word           ; Copy filename to filename_buf

        ; Now read lines of content
        mov edi, PROGRAM_BASE   ; Write content here
        xor ebx, ebx           ; Byte counter

        mov esi, msg_write_prompt
        call vga_print

.read_content:
        ; Read a line
        push edi
        push ebx
        mov edi, temp_line_buf
        xor ecx, ecx

.read_char:
        call kb_getchar
        cmp al, 0x0D
        je .end_line
        cmp al, 0x0A
        je .end_line
        cmp al, 0x08
        je .bs
        mov [edi], al
        inc edi
        inc ecx
        call vga_putchar
        jmp .read_char

.bs:
        or ecx, ecx
        jz .read_char
        dec edi
        dec ecx
        mov al, 0x08
        call vga_putchar
        jmp .read_char

.end_line:
        mov byte [edi], 0
        mov al, 0x0A
        call vga_putchar

        pop ebx
        pop edi

        ; Check for empty line (end of input)
        cmp ecx, 0
        je .save_file

        ; Copy line to content buffer
        mov esi, temp_line_buf
.copy_line:
        lodsb
        mov [edi + ebx], al
        inc ebx
        test al, al
        jnz .copy_line
        ; Replace null with newline
        dec ebx
        mov byte [edi + ebx], 0x0A
        inc ebx
        jmp .read_content

.save_file:
        ; Null-terminate content
        mov byte [PROGRAM_BASE + ebx], 0

        ; Create file - detect type by extension
        mov esi, filename_buf
        mov edx, FTYPE_TEXT     ; Default to text
        call detect_file_type   ; Sets EDX based on filename in ESI
        mov ecx, ebx            ; Size
        mov edi, PROGRAM_BASE   ; Data
        call hbfs_create_file
        jc .write_error

        mov esi, msg_saved
        call vga_print
        popad
        ret

.write_error:
        call vga_set_error
        mov esi, msg_write_err
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: touch - Create empty file
;---------------------------------------
cmd_touch_file:
        pushad
        ; A path is a name plus a place: split it so the file lands in the
        ; named directory instead of being stored under its whole path.
        call path_split
        cmp byte [path_base_buf], 0
        je .touch_usage

        call path_enter
        cmp eax, 0
        jne .touch_no_dir

        ; Create empty file
        mov esi, path_base_buf
        mov edi, PROGRAM_BASE
        mov ecx, 0              ; Empty file
        mov edx, FTYPE_TEXT     ; Default to text
        call detect_file_type
        call hbfs_create_file
        jc .touch_err
        mov esi, msg_saved
        call vga_print
        call path_leave
        jmp .touch_done

.touch_usage:
        mov esi, msg_touch_usage
        call vga_print
        jmp .touch_done

.touch_no_dir:
        call path_enter_report
        jmp .touch_done

.touch_err:
        mov esi, msg_write_err
        call vga_print
        call path_leave

.touch_done:
        popad
        ret

;-----------------------------------------------------------------------
; Printing spooler (M6): queue, cancel and flush.
; Jobs live in kernel state so `print` and `printq` see the same queue across
; invocations. The console's serial port is the printer for this wave: a flush
; records each job's completion on COM1 as it is handed to the printer.
;-----------------------------------------------------------------------
cmd_print_file:
        pushad
        mov edi, filename_buf
        mov edx, SPOOL_NAME_LEN - 1
        call sett_word
        jc .print_usage
        cmp byte [filename_buf], 0
        je .print_usage

        xor ecx, ecx
.find_free:
        cmp ecx, SPOOL_MAX_JOBS
        jae .print_full
        cmp byte [spool_status + ecx], 0
        je .have_slot
        inc ecx
        jmp .find_free
.have_slot:
        mov eax, ecx
        imul eax, SPOOL_NAME_LEN
        lea edi, [spool_names + eax]
        mov esi, filename_buf
        call str_copy
        mov byte [spool_status + ecx], 1
        mov esi, msg_print_queued
        call vga_print
        mov eax, ecx
        inc eax
        call vga_print_dec
        mov esi, msg_print_tail_queued
        call vga_print
        jmp .done
.print_full:
        mov esi, msg_print_full
        call vga_print
        jmp .done
.print_usage:
        mov esi, msg_print_usage
        call vga_print
.done:
        popad
        ret

cmd_print_queue:
        pushad
        xor ecx, ecx
        xor edx, edx
.list_loop:
        cmp ecx, SPOOL_MAX_JOBS
        jae .list_done
        cmp byte [spool_status + ecx], 0
        je .next_slot
        mov eax, ecx
        inc eax
        call vga_print_dec
        mov al, ' '
        call vga_putchar
        cmp byte [spool_status + ecx], 1
        je .st_queued
        cmp byte [spool_status + ecx], 2
        je .st_done
        mov esi, msg_printq_status_cancelled
        jmp .st_print
.st_queued:
        mov esi, msg_printq_status_queued
        jmp .st_print
.st_done:
        mov esi, msg_printq_status_done
.st_print:
        call vga_print
        mov al, ' '
        call vga_putchar
        mov eax, ecx
        imul eax, SPOOL_NAME_LEN
        lea esi, [spool_names + eax]
        call vga_print
        call vga_newline
        inc edx
.next_slot:
        inc ecx
        jmp .list_loop
.list_done:
        test edx, edx
        jnz .done
        mov esi, msg_printq_empty
        call vga_print
.done:
        popad
        ret

cmd_print_cancel:
        pushad
        mov edi, filename_buf
        mov edx, 8
        call sett_word
        jc .bad_id
        cmp byte [filename_buf], 0
        je .bad_id
        mov esi, filename_buf
        call parse_decimal
        test eax, eax
        jz .bad_id
        cmp eax, SPOOL_MAX_JOBS
        ja .bad_id
        push eax
        dec eax
        cmp byte [spool_status + eax], 1
        jne .bad_id_pop
        mov byte [spool_status + eax], 3
        mov esi, msg_print_cancel
        call vga_print
        pop eax
        call vga_print_dec
        mov esi, msg_print_tail_cancel
        call vga_print
        jmp .done
.bad_id_pop:
        pop eax
.bad_id:
        mov esi, msg_print_bad_id
        call vga_print
.done:
        popad
        ret

cmd_print_flush:
        pushad
        xor ecx, ecx
.flush_loop:
        cmp ecx, SPOOL_MAX_JOBS
        jae .flush_done
        cmp byte [spool_status + ecx], 1
        jne .next_slot
        mov byte [spool_status + ecx], 2
        ; The completion record is the printer's own output on COM1.
        mov esi, msg_print_done
        call serial_print
        mov eax, ecx
        inc eax
        call serial_print_dec
        mov esi, msg_print_tail_done
        call serial_print
        mov esi, msg_print_done
        call vga_print
        mov eax, ecx
        inc eax
        call vga_print_dec
        mov esi, msg_print_tail_done
        call vga_print
.next_slot:
        inc ecx
        jmp .flush_loop
.flush_done:
        popad
        ret

;---------------------------------------
; Command: hex - Hexdump a file
; Flags: -n N  limit to N bytes (default 512)
;---------------------------------------
cmd_hexdump_file:
        pushad
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .not_found

        ; ECX = file size returned by hbfs_read_file
        ; Check for -n flag limit
        mov eax, 512            ; default limit
        cmp dword [cmd_flag_num], 0
        je .hex_default_limit
        mov eax, [cmd_flag_num]
.hex_default_limit:
        cmp ecx, eax
        jle .size_ok
        mov ecx, eax
.size_ok:
        mov esi, PROGRAM_BASE
        mov edx, 0              ; Offset counter

.hex_line:
        cmp edx, ecx
        jge .hex_done

        ; Print offset
        mov eax, edx
        call vga_print_hex
        mov al, ':'
        call vga_putchar
        mov al, ' '
        call vga_putchar

        ; Print 16 hex bytes
        push ecx
        push edx
        mov ebx, 16
.hex_byte:
        cmp edx, ecx
        jge .hex_pad
        movzx eax, byte [esi + edx]
        push eax
        shr eax, 4
        call .print_nibble
        pop eax
        and eax, 0x0F

        mov al, ' '
        call vga_putchar
        inc edx
        dec ebx
        jnz .hex_byte
        jmp .hex_ascii

.hex_pad:
        ; Pad remaining with spaces
        mov al, ' '
        call vga_putchar
        call vga_putchar
        call vga_putchar
        dec ebx
        jnz .hex_pad

.hex_ascii:
        ; Print ASCII representation
        mov al, '|'
        call vga_putchar
        pop edx
        push edx
        mov ebx, 16
.ascii_byte:
        cmp edx, [esp + 4]     ; Compare with ecx on stack
        jge .ascii_done
        movzx eax, byte [esi + edx]
        cmp al, 0x20
        jl .non_printable
        cmp al, 0x7E
        jg .non_printable
        call vga_putchar
        jmp .ascii_next
.non_printable:
        mov al, '.'
        call vga_putchar
.ascii_next:
        inc edx
        dec ebx
        jnz .ascii_byte
.ascii_done:
        mov al, '|'
        call vga_putchar
        mov al, 0x0A
        call vga_putchar

        pop edx
        pop ecx
        jmp .hex_line

.print_nibble:
        cmp al, 10
        jl .pn_digit
        add al, 'A' - 10
        call vga_putchar
        ret
.pn_digit:
        add al, '0'
        call vga_putchar
        ret

.hex_done:
        popad
        ret

.not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: mem - Show memory information
;---------------------------------------
cmd_show_memory:
        pushad
        call vga_set_info
        mov esi, msg_mem_header
        call vga_print
        call vga_reset_color

        call pmm_count_free
        mov [total_free_pages], eax

        mov esi, msg_free_pages
        call vga_print
        mov eax, [total_free_pages]
        call vga_print_dec
        mov esi, msg_pages_suffix
        call vga_print

        mov esi, msg_free_mem
        call vga_print
        mov eax, [total_free_pages]
        shl eax, 2              ; * 4KB
        shr eax, 10             ; / 1024 = MB
        call vga_print_dec
        mov esi, msg_mb
        call vga_print

        mov esi, msg_tick_count
        call vga_print
        mov eax, [tick_count]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar

        popad
        ret

;---------------------------------------
; Command: disk - Show disk information
;---------------------------------------
; cmd_stream_handle - alternate data streams of a file
;   ESI = the arguments after "stream"
;
; stream list FILE
; stream read FILE STREAM
; stream write FILE STREAM TEXT
; stream delete FILE STREAM
;
; Writing a stream is a write to the file, so the file's own permission is
; what stream_create checks. Listing scans the current directory for entries
; named "FILE:..." - they are hidden from `dir` because they are part of the
; file, not siblings of it.
;---------------------------------------
cmd_stream_handle:
        pushad
        cmp byte [esi], 0
        je .usage
        mov edi, stream_verb_buf
        mov ecx, 15
        call copy_word_n
        call skip_spaces
        cmp byte [esi], 0
        je .usage

        mov edi, stream_arg1_buf
        mov ecx, 199
        call copy_word_n
        call skip_spaces
        mov [.rest], esi                ; where the stream name starts

        mov esi, stream_verb_buf
        mov edi, stream_verb_list
        call str_compare
        test eax, eax
        jz .list

        ; everything but list needs a stream name; the verb comparison left
        ; ESI on the verb buffer, so the argument cursor comes back from .rest
        mov esi, [.rest]
        mov edi, stream_arg2_buf
        mov ecx, 71
        call copy_word_n
        call skip_spaces
        mov [.rest], esi                ; the content, for write

        mov esi, stream_verb_buf
        mov edi, stream_verb_read
        call str_compare
        test eax, eax
        jz .read

        mov esi, stream_verb_buf
        mov edi, stream_verb_write
        call str_compare
        test eax, eax
        jz .write

        mov esi, stream_verb_buf
        mov edi, stream_verb_delete
        call str_compare
        test eax, eax
        jz .delete
        mov esi, stream_verb_buf
        mov edi, stream_verb_del
        call str_compare
        test eax, eax
        jz .delete
        jmp .usage

        ; --- list ---
.list:
        mov esi, stream_arg1_buf
        call stream_base_ok
        jc .no_base
        mov esi, stream_arg1_buf
        call stream_prefix
        jc .no_base
        call hbfs_load_root_dir
        jc .no_base

        ; prefix length, so a matching entry's name can start after it
        mov esi, stream_name2_buf
        xor ebp, ebp
.list_plen:
        cmp byte [esi + ebp], 0
        je .list_scan_start
        inc ebp
        jmp .list_plen
.list_scan_start:
        mov esi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        mov dword [.found], 0
.list_scan:
        cmp byte [esi + HBFS_DE_TYPE], FTYPE_STREAM
        jne .list_next
        mov edi, stream_name2_buf
        call stream_prefix_match
        jc .list_next
        inc dword [.found]

        mov ebx, esi                    ; the entry, for its size
        add esi, ebp                    ; the suffix, past "FILE:"
        call vga_print

        mov esi, msg_stream_size
        call vga_print
        mov eax, [ebx + HBFS_DE_SIZE]
        call vga_print_dec
        mov esi, msg_stream_bytes
        call vga_print

        mov esi, ebx                    ; back to the entry for the scan
.list_next:
        add esi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jnz .list_scan
        cmp dword [.found], 0
        jne .done
        mov esi, msg_stream_none
        call vga_print
        mov esi, stream_arg1_buf
        call vga_print
        mov al, 0x0A
        call vga_putchar
        jmp .done

        ; --- read ---
.read:
        mov esi, stream_arg1_buf
        mov edi, stream_arg2_buf
        call stream_compose
        jc .no_base
        mov esi, eax
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .no_stream
        cmp ecx, PROGRAM_MAX_SIZE - 1
        jle .read_size_ok
        mov ecx, PROGRAM_MAX_SIZE - 1
.read_size_ok:
        mov byte [PROGRAM_BASE + ecx], 0
        mov esi, PROGRAM_BASE
        call vga_print
        mov al, 0x0A
        call vga_putchar
        jmp .done

        ; --- write ---
.write:
        mov esi, [.rest]                ; the rest of the line is the content
        mov [.text], esi
        cmp byte [esi], 0
        je .usage
        xor edx, edx
.write_len:
        cmp byte [esi + edx], 0
        je .write_len_done
        inc edx
        jmp .write_len
.write_len_done:
        mov ecx, [.text]
        mov esi, stream_arg1_buf
        mov edi, stream_arg2_buf
        call stream_create
        jc .no_base
        mov esi, stream_arg1_buf
        mov edi, stream_arg2_buf
        call stream_compose
        jc .done
        mov esi, msg_stream_wrote
        call vga_print
        mov esi, stream_name_buf
        call vga_print
        mov al, 0x0A
        call vga_putchar
        jmp .done

        ; --- delete ---
.delete:
        mov esi, stream_arg1_buf
        mov edi, stream_arg2_buf
        call stream_delete
        jc .no_stream
        mov esi, msg_stream_deleted
        call vga_print
        mov esi, stream_arg1_buf
        mov edi, stream_arg2_buf
        call stream_compose
        jc .done
        mov esi, stream_name_buf
        call vga_print
        mov al, 0x0A
        call vga_putchar
        jmp .done

.no_base:
        mov esi, msg_stream_no_base
        call vga_print
        jmp .done
.no_stream:
        mov esi, msg_stream_no_stream
        call vga_print
        jmp .done
.usage:
        mov esi, msg_stream_usage1
        call vga_print
        mov esi, msg_stream_usage2
        call vga_print
.done:
        popad
        ret
.found: dd 0
.rest:  dd 0
.text:  dd 0

;---------------------------------------
cmd_show_disk:
        pushad
        call usb_scan
        call vga_set_info
        mov esi, msg_disk_header
        call vga_print
        call vga_reset_color

        cmp byte [ata_present], 0
        je .no_ata

        mov esi, msg_disk_sectors
        call vga_print
        mov eax, [ata_total_sectors]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar

        mov esi, msg_disk_size
        call vga_print
        mov eax, [ata_total_sectors]
        shr eax, 11             ; / 2048 = MB
        call vga_print_dec
        mov esi, msg_mb
        call vga_print
        jmp .usb

.no_ata:
        mov esi, msg_ata_none
        call vga_print

.usb:
        ; A USB stick is not a boot volume, so it is reported after the ATA
        ; disk. The scan above ran first, so a stick plugged in since the
        ; machine started is found here; the block is read now rather than
        ; remembered, because a capacity line that came from a real read is
        ; worth more than one that came from a descriptor.
        cmp dword [usb_msc_ready], 0
        je .done
        mov esi, msg_usb_disk_line
        call vga_print
        mov eax, [usb_msc_blocks]
        call vga_print_dec
        mov esi, msg_usb_disk_blocks
        call vga_print
        mov eax, [usb_msc_blocksize]
        call vga_print_dec
        mov esi, msg_usb_disk_bytes
        call vga_print

        xor eax, eax
        mov edi, [usb_mem]
        add edi, USB_MSC_BUF
        call usb_msc_read_block
        jc .usb_fail
        mov esi, msg_usb_disk_block0
        call vga_print
        mov esi, [usb_mem]
        add esi, USB_MSC_BUF
        mov ebp, 8
.print_block:
        movzx eax, byte [esi]
        call vga_print_hex_byte
        mov al, ' '
        call vga_putchar
        inc esi
        dec ebp
        jnz .print_block
        mov al, 0x0A
        call vga_putchar
        jmp .done
.usb_fail:
        mov esi, msg_usb_disk_read_err
        call vga_print

.done:
        popad
        ret

;---------------------------------------
; Command: df - Show HBFS filesystem usage
;---------------------------------------
cmd_df_info:
        pushad
        cmp byte [ata_present], 0
        je .df_no_disk

        call vga_set_info
        mov esi, msg_df_header
        call vga_print
        call vga_reset_color

        ; Count total data blocks available on disk
        ; Total data sectors = ata_total_sectors - HBFS_DATA_START
        mov eax, [ata_total_sectors]
        sub eax, HBFS_DATA_START
        shr eax, 3              ; / 8 sectors per block = total blocks
        mov ebx, eax            ; EBX = total blocks
        push ebx

        ; Count used blocks from bitmap
        call hbfs_load_bitmap
        mov ebp, ebx            ; total blocks
        add ebp, 7
        shr ebp, 3              ; bitmap bytes = ceil(total_blocks / 8)
        xor ecx, ecx            ; ECX = used blocks counter
        xor esi, esi            ; ESI = byte index
        mov edi, hbfs_bitmap_buf

.df_count:
        cmp esi, ebp            ; Scan all bitmap bytes for data blocks
        jge .df_counted
        movzx eax, byte [edi + esi]
        ; Count set bits in AL
        xor edx, edx
.df_bits:
        cmp edx, 8
        jge .df_next_byte
        bt eax, edx
        jnc .df_bit_clear
        inc ecx
.df_bit_clear:
        inc edx
        jmp .df_bits
.df_next_byte:
        inc esi
        jmp .df_count

.df_counted:
        ; ECX = used blocks, [esp] = total blocks
        pop ebx                 ; EBX = total blocks
        ; Clamp used to total
        cmp ecx, ebx
        jle .df_clamp_ok
        mov ecx, ebx
.df_clamp_ok:
        push ecx
        push ebx

        ; Print total blocks
        mov esi, msg_df_total
        call vga_print
        mov eax, ebx
        call vga_print_dec
        mov esi, msg_df_blocks
        call vga_print

        ; Print used blocks
        mov esi, msg_df_used
        call vga_print
        pop ebx                 ; total
        pop ecx                 ; used
        push ecx
        push ebx
        mov eax, ecx
        call vga_print_dec
        mov esi, msg_df_blocks
        call vga_print

        ; Print free blocks
        mov esi, msg_df_free
        call vga_print
        pop ebx                 ; total
        pop ecx                 ; used
        mov eax, ebx
        sub eax, ecx
        push eax
        call vga_print_dec
        mov esi, msg_df_blocks
        call vga_print

        ; Print free space in KB
        mov esi, msg_df_avail
        call vga_print
        pop eax                 ; free blocks
        shl eax, 2              ; * 4 = KB
        call vga_print_dec
        mov esi, msg_df_kb
        call vga_print

        ; Count files across ALL directories
        call path_save_cwd               ; Save user's CWD
        mov dword [.df_total_files], 0
        mov dword [.df_total_slots], 0
        mov dword [.df_dir_count], 0

        ; Count files in root directory
        mov dword [current_dir_lba], HBFS_ROOT_DIR_START
        mov dword [current_dir_sects], HBFS_ROOT_DIR_SECTS
        call hbfs_load_root_dir
        call .df_count_dir               ; ECX = files in root, EAX = max entries
        add [.df_total_files], ecx
        add [.df_total_slots], eax

        ; Iterate root entries looking for subdirectories
        mov dword [.df_scan_idx], 0
.df_scan_subdirs:
        ; Reload root (subdir scan overwrites hbfs_dir_buf)
        mov dword [current_dir_lba], HBFS_ROOT_DIR_START
        mov dword [current_dir_sects], HBFS_ROOT_DIR_SECTS
        call hbfs_load_root_dir
        call hbfs_get_max_entries
        cmp [.df_scan_idx], eax
        jge .df_all_counted

        mov eax, [.df_scan_idx]
        imul eax, HBFS_DIR_ENTRY_SIZE
        lea edi, [hbfs_dir_buf + eax]
        inc dword [.df_scan_idx]

        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        jne .df_scan_subdirs

        ; Switch into this subdirectory
        mov eax, [edi + DIRENT_START_BLOCK]
        shl eax, 3
        add eax, HBFS_DATA_START
        mov [current_dir_lba], eax
        mov eax, [edi + DIRENT_BLOCK_COUNT]
        shl eax, 3
        mov [current_dir_sects], eax

        call hbfs_load_root_dir
        call .df_count_dir
        add [.df_total_files], ecx
        add [.df_total_slots], eax
        inc dword [.df_dir_count]
        jmp .df_scan_subdirs

.df_all_counted:
        call path_restore_cwd            ; Restore user's CWD

        mov esi, msg_df_files
        call vga_print
        mov eax, [.df_total_files]
        call vga_print_dec
        mov esi, msg_df_in
        call vga_print
        mov eax, [.df_dir_count]
        inc eax                          ; +1 for root
        call vga_print_dec
        mov esi, msg_df_dirs
        call vga_print

        popad
        ret

; Helper: count files in currently loaded directory buffer
; Returns: ECX = file count, EAX = max entries
.df_count_dir:
        xor ecx, ecx
        xor ebx, ebx
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov edx, eax
.df_cd_loop:
        cmp ebx, edx
        jge .df_cd_done
        cmp byte [edi], 0
        je .df_cd_skip
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .df_cd_skip
        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        je .df_cd_skip           ; Don't count directory entries as files
        inc ecx
.df_cd_skip:
        add edi, HBFS_DIR_ENTRY_SIZE
        inc ebx
        jmp .df_cd_loop
.df_cd_done:
        mov eax, edx
        ret

.df_total_files: dd 0
.df_total_slots: dd 0
.df_dir_count:   dd 0
.df_scan_idx:    dd 0

.df_no_disk:
        mov esi, msg_hbfs_nodisk
        call vga_print
        popad
        ret

;---------------------------------------
; Per-user file associations and `open`
;---------------------------------------
assoc_command:
        pushad
        mov esi, line_buffer
        mov edi, cmd_assoc_str
        call str_starts_with
        jc .ac_args
        jmp .ac_usage
.ac_args:
        mov edi, assoc_ext_buf
        mov edx, 17
        call sett_word
        jc .ac_list
        mov al, [esi]
        test al, al
        jz .ac_ext_ok
        cmp al, ' '
        jne .ac_long_ext
.ac_ext_ok:
        call assoc_validate_extension
        jc .ac_bad_ext

        mov edi, assoc_handler_buf
        mov edx, 63
        call sett_word
        jc .ac_query
        mov al, [esi]
        test al, al
        jz .ac_handler_ok
        cmp al, ' '
        jne .ac_long_handler
.ac_handler_ok:
        mov esi, assoc_handler_buf
        mov edi, assoc_delete_word
        call sett_ci_equal
        jc .ac_delete
        call assoc_validate_handler
        jc .ac_bad_handler
        cmp dword [sess_current], 0
        je .ac_need_session

        call sett_txn_begin_internal
        call assoc_build_user_key
        jc .ac_store_abort
        mov edi, assoc_user_key_buf
        mov esi, assoc_open_value
        mov edx, assoc_handler_buf
        call sett_kv_set_str
        jc .ac_store_abort
        call sett_save
        jc .ac_store_abort
        call sett_txn_end_internal
        mov esi, assoc_set_serial
        call serial_print
        mov esi, assoc_saved_msg
        call vga_print
        mov esi, assoc_ext_buf
        call vga_print
        mov esi, assoc_opens_msg
        call vga_print
        mov esi, assoc_handler_buf
        call vga_print
        call vga_newline
        jmp .ac_done

.ac_query:
        call assoc_find_handler
        jc .ac_missing
        mov esi, assoc_query_serial
        call serial_print
        mov esi, assoc_query_msg
        call vga_print
        mov esi, assoc_ext_buf
        call vga_print
        mov esi, assoc_opens_msg
        call vga_print
        mov esi, assoc_handler_buf
        call vga_print
        call vga_newline
        jmp .ac_done

.ac_delete:
        cmp dword [sess_current], 0
        je .ac_need_session
        call sett_txn_begin_internal
        call assoc_build_user_key
        jc .ac_store_abort
        mov esi, assoc_user_key_buf
        call sett_key_find
        jc .ac_delete_missing
        mov esi, assoc_user_key_buf
        call sett_key_delete
        jc .ac_delete_missing
        call sett_save
        jc .ac_store_abort
        call sett_txn_end_internal
        mov esi, assoc_delete_serial
        call serial_print
        mov esi, assoc_removed_msg
        call vga_print
        mov esi, assoc_ext_buf
        call vga_print
        call vga_newline
        jmp .ac_done
.ac_delete_missing:
        call sett_txn_abort_internal
        jmp .ac_missing

.ac_store_abort:
        call sett_txn_abort_internal
        mov esi, assoc_store_fail_msg
        call vga_print
        jmp .ac_done
.ac_bad_ext:
        mov esi, assoc_valid_ext_msg
        call vga_print
        jmp .ac_done
.ac_long_ext:
        mov esi, assoc_long_ext_msg
        call vga_print
        jmp .ac_done
.ac_long_handler:
        mov esi, assoc_long_handler_msg
        call vga_print
        jmp .ac_done
.ac_bad_handler:
        mov esi, assoc_bad_handler_msg
        call vga_print
        jmp .ac_done
.ac_need_session:
        mov esi, assoc_need_session_msg
        call vga_print
        jmp .ac_done
.ac_missing:
        mov esi, assoc_missing_msg
        call vga_print
        jmp .ac_done
.ac_list:
        call assoc_list_all
        jmp .ac_done
.ac_usage:
        mov esi, assoc_usage_msg
        call vga_print
.ac_done:
        popad
        ret

;---------------------------------------
; assoc_list_all - `assoc` with no arguments
;
; Every registered extension: the signed-in user's own handlers first, then
; the machine defaults. A user entry for an extension wins over the machine
; one, which is the order `open` looks them up in, so the list reads top to
; bottom the way the shell resolves it.
;---------------------------------------
assoc_list_all:
        pushad
        mov dword [assoc_list_count], 0
        mov byte [assoc_ext_buf], 0
        cmp dword [sess_current], 0
        je .ala_machine
        call assoc_build_user_key       ; "...\Software\Classes\" + ""
        jc .ala_machine
        mov esi, assoc_user_key_buf
        call assoc_strip_trailing_slash
        mov edi, assoc_scope_user
        call assoc_list_key
.ala_machine:
        mov byte [assoc_ext_buf], 0
        call assoc_build_machine_key
        mov esi, assoc_machine_key_buf
        call assoc_strip_trailing_slash
        mov edi, assoc_scope_machine
        call assoc_list_key
        cmp dword [assoc_list_count], 0
        jne .ala_done
        mov esi, assoc_none_msg
        call vga_print
.ala_done:
        mov esi, assoc_list_serial
        call serial_print
        popad
        ret

; ESI = NUL-terminated path; drop one trailing backslash in place.
assoc_strip_trailing_slash:
        push eax
        push edi
        mov edi, esi
.ats_end:
        cmp byte [edi], 0
        je .ats_found
        inc edi
        jmp .ats_end
.ats_found:
        cmp edi, esi
        je .ats_done
        cmp byte [edi - 1], '\'
        jne .ats_done
        mov byte [edi - 1], 0
.ats_done:
        pop edi
        pop eax
        ret

; ESI = parent key ("...\Software\Classes"), EDI = scope label.
; Prints "  .ext       handler   (scope)" for each child with an Open value.
assoc_list_key:
        pushad
        mov [.alk_parent], esi
        mov [.alk_scope], edi
        mov dword [.alk_i], 0
.alk_loop:
        cmp dword [.alk_i], 64
        jae .alk_done
        mov eax, [.alk_i]
        mov esi, [.alk_parent]
        mov edi, assoc_list_name
        mov edx, 23
        call sett_child_name
        jc .alk_done
        inc dword [.alk_i]
        cmp byte [assoc_list_name], '.'
        jne .alk_loop
        ; Full key = parent + "\" + child
        mov esi, [.alk_parent]
        mov edi, assoc_list_key_buf
        call str_copy
        dec edi
        mov al, '\'
        stosb
        mov esi, assoc_list_name
        call str_copy
        mov edi, assoc_list_key_buf
        mov esi, assoc_open_value
        call sett_kv_get_str
        jc .alk_loop
        mov [.alk_handler], esi
        cmp dword [assoc_list_count], 0
        jne .alk_row
        mov esi, assoc_list_header
        call vga_print
.alk_row:
        inc dword [assoc_list_count]
        mov esi, assoc_indent
        call vga_print
        mov esi, assoc_list_name
        call vga_print
        mov esi, assoc_list_name
        mov ecx, 12
        call assoc_pad
        mov esi, [.alk_handler]
        call vga_print
        mov esi, [.alk_handler]
        mov ecx, 16
        call assoc_pad
        mov esi, [.alk_scope]
        call vga_print
        call vga_newline
        jmp .alk_loop
.alk_done:
        popad
        ret
.alk_parent:  dd 0
.alk_scope:   dd 0
.alk_handler: dd 0
.alk_i:       dd 0

; Pad to a column: ESI = text already printed, ECX = column width.
assoc_pad:
        pushad
.ap_len:
        cmp byte [esi], 0
        je .ap_fill
        inc esi
        dec ecx
        jmp .ap_len
.ap_fill:
        cmp ecx, 1
        jge .ap_spaces
        mov ecx, 1                      ; always at least one space
.ap_spaces:
        mov al, ' '
        call vga_putchar
        dec ecx
        jnz .ap_spaces
        popad
        ret

assoc_open_file:
        pushad
        mov esi, line_buffer
        mov edi, cmd_open_str
        call str_starts_with
        jc .aof_args
        jmp .aof_usage
.aof_args:
        mov edi, assoc_file_buf
        mov edx, 127
        call sett_word
        jc .aof_usage
        cmp byte [assoc_file_buf], 0
        je .aof_usage
        mov al, [esi]
        test al, al
        jz .aof_path_ok
        cmp al, ' '
        jne .aof_long_path
.aof_path_ok:
        mov dword [assoc_arg_buf], 0

        ; The command grammar accepts one path token. The path is a single
        ; whitespace-delimited word with no quote characters in it, so the
        ; handler command is plain `handler path` - no quoting is added, because
        ; the shell forwards quotes literally and the handler would then try to
        ; open a file whose name begins with a quote.
        mov esi, assoc_file_buf
.aof_scan:
        lodsb
        test al, al
        jz .aof_no_dot
        cmp al, '"'
        je .aof_bad_path
        cmp al, '/'
        je .aof_component
        cmp al, '\'
        je .aof_component
        cmp al, '.'
        je .aof_dot
        jmp .aof_scan
.aof_component:
        mov dword [assoc_arg_buf], 0
        mov dword [assoc_ext_buf], 0
        jmp .aof_scan
.aof_dot:
        mov [assoc_arg_buf], esi
        jmp .aof_scan
.aof_no_dot:
        cmp dword [assoc_arg_buf], 0
        je .aof_missing_ext
        mov esi, [assoc_arg_buf]
        dec esi
        mov edi, assoc_ext_buf
        mov edx, 17
        call str_copy_bounded
        jc .aof_missing_ext
        call assoc_validate_extension
        jc .aof_missing_ext
        call assoc_find_handler
        jc .aof_missing_handler

        mov edi, assoc_command_buf
        mov esi, assoc_handler_buf
        call str_copy
        dec edi
        mov al, ' '
        stosb
        mov esi, assoc_file_buf
        call str_copy
        xor al, al
        stosb
        mov esi, assoc_command_buf
        mov edi, line_buffer
        call str_copy
        mov byte [assoc_open_pending], 1
        mov esi, line_buffer
        call cmd_exec_program
        jc .aof_launch_fail
        jmp .aof_done

.aof_bad_path:
        jmp .aof_usage
.aof_missing_ext:
        mov esi, assoc_open_no_ext_msg
        call vga_print
        jmp .aof_done
.aof_long_path:
        mov esi, assoc_long_path_msg
        call vga_print
        jmp .aof_done
.aof_missing_handler:
        mov esi, assoc_missing_msg
        call vga_print
        jmp .aof_done
.aof_launch_fail:
        mov byte [assoc_open_pending], 0
        mov esi, assoc_not_found_msg
        call vga_print
        jmp .aof_done
.aof_usage:
        mov esi, assoc_usage_msg
        call vga_print
.aof_done:
        popad
        ret

; ESI = NUL-terminated source, EDI = destination, EDX = room including NUL.
; CF is set rather than silently truncating the path.
str_copy_bounded:
        push eax
        push ecx
        mov ecx, edx
.scb_loop:
        test ecx, ecx
        jz .scb_fail
        lodsb
        stosb
        test al, al
        jz .scb_ok
        dec ecx
        jmp .scb_loop
.scb_ok:
        pop ecx
        pop eax
        clc
        ret
.scb_fail:
        mov byte [edi - 1], 0
        pop ecx
        pop eax
        stc
        ret

assoc_find_handler:
        pushad
        cmp dword [sess_current], 0
        je .afh_machine
        call assoc_build_user_key
        jc .afh_machine
        mov edi, assoc_user_key_buf
        mov esi, assoc_open_value
        call sett_kv_get_str
        jnc .afh_copy
.afh_machine:
        call assoc_build_machine_key
        mov edi, assoc_machine_key_buf
        mov esi, assoc_open_value
        call sett_kv_get_str
        jc .afh_none
.afh_copy:
        mov edi, assoc_handler_buf
        call str_copy
        popad
        clc
        ret
.afh_none:
        popad
        stc
        ret

assoc_build_user_key:
        pushad
        cmp dword [sess_current], 0
        je .abuk_fail
        mov esi, assoc_user_prefix
        mov edi, assoc_user_key_buf
        call str_copy
        dec edi
        mov [assoc_build_ptr], edi
        mov eax, [sess_current]
        call sess_slot
        lea esi, [edi + SESS_F_NAME]
        mov edi, [assoc_build_ptr]
        call str_copy
        dec edi
        mov esi, assoc_classes_suffix
        call str_copy
        dec edi
        mov esi, assoc_ext_buf
        call str_copy
        popad
        clc
        ret
.abuk_fail:
        popad
        stc
        ret

assoc_build_machine_key:
        pushad
        mov esi, assoc_machine_prefix
        mov edi, assoc_machine_key_buf
        call str_copy
        dec edi
        mov esi, assoc_ext_buf
        call str_copy
        popad
        ret

assoc_validate_extension:
        pushad
        mov esi, assoc_ext_buf
        cmp byte [esi], '.'
        jne .ave_bad
        inc esi
        cmp byte [esi], 0
        je .ave_bad
.ave_loop:
        lodsb
        test al, al
        jz .ave_good
        cmp al, 'a'
        jb .ave_upper
        cmp al, 'z'
        jbe .ave_loop
.ave_upper:
        cmp al, 'A'
        jb .ave_digit
        cmp al, 'Z'
        jbe .ave_loop
.ave_digit:
        cmp al, '0'
        jb .ave_punct
        cmp al, '9'
        jbe .ave_loop
.ave_punct:
        cmp al, '.'
        je .ave_loop
        cmp al, '_'
        je .ave_loop
        cmp al, '-'
        je .ave_loop
        jmp .ave_bad
.ave_good:
        popad
        clc
        ret
.ave_bad:
        popad
        stc
        ret

assoc_validate_handler:
        pushad
        mov esi, assoc_handler_buf
        cmp byte [esi], 0
        je .avh_bad
.avh_loop:
        lodsb
        test al, al
        jz .avh_good
        cmp al, 'a'
        jb .avh_upper
        cmp al, 'z'
        jbe .avh_loop
.avh_upper:
        cmp al, 'A'
        jb .avh_digit
        cmp al, 'Z'
        jbe .avh_loop
.avh_digit:
        cmp al, '0'
        jb .avh_punct
        cmp al, '9'
        jbe .avh_loop
.avh_punct:
        cmp al, '.'
        je .avh_loop
        cmp al, '_'
        je .avh_loop
        cmp al, '-'
        je .avh_loop
        jmp .avh_bad
.avh_good:
        popad
        clc
        ret
.avh_bad:
        popad
        stc
        ret

;---------------------------------------
; Command: run - Execute a program from filesystem
;---------------------------------------
cmd_exec_program:
        pushad
        mov byte [program_refused], 0

        ; Parse program name (up to first space or null)
        mov edi, prog_name_buf
.parse_pname:
        lodsb
        cmp al, ' '
        je .pname_done
        cmp al, 0
        je .pname_end
        stosb
        jmp .parse_pname
.pname_done:
        mov byte [edi], 0
        call skip_spaces        ; Skip extra spaces before args
        jmp .copy_prog_args
.pname_end:
        mov byte [edi], 0
        dec esi                 ; Point back to null
.copy_prog_args:
        ; Copy remaining args to kernel argument buffer
        mov edi, program_args_buf
        mov ecx, 511
.cpa_loop:
        lodsb
        stosb
        test al, al
        jz .cpa_done
        loop .cpa_loop
        mov byte [edi], 0       ; Force null terminate
.cpa_done:

        ; Load file using parsed program name. A directory is not a program:
        ; the loader would read its (empty) data and execute it. Remember it
        ; as a candidate and search PATH first, so a program of the same name
        ; still wins and a bare directory name enters the directory below.
        mov dword [.dir_candidate], 0
        call hbfs_load_root_dir
        mov esi, prog_name_buf
        call hbfs_find_file
        jc .exec_read_file
        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        jne .exec_read_file
        mov dword [.dir_candidate], 1
        jmp .try_path_search
.exec_read_file:
        mov esi, prog_name_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .try_path_search
        ; The header decides the format; the loader also places the heap.
        mov eax, ecx
        call image_load_program
        jc .refused
        mov [program_entry], eax

        jmp .found_program

.try_path_search:
        ; File not found in current directory.
        ; Search each directory in PATH (colon-separated, e.g. "/bin:/games")
        ; Save the user's current working directory
        call path_save_cwd

        mov esi, path_env_name
        mov edi, path_search_buf
        call env_get_var
        jc .path_not_found      ; No PATH set

        ; Iterate colon-separated PATH components
        mov esi, path_search_buf
.path_next_dir:
        cmp byte [esi], 0
        je .path_not_found

        ; Extract this path component into temp_path_buf
        mov edi, temp_path_buf
.path_copy_dir:
        lodsb
        cmp al, ':'
        je .path_dir_ready
        cmp al, 0
        je .path_dir_last
        stosb
        jmp .path_copy_dir
.path_dir_last:
        dec esi                 ; point back at null for next iteration
.path_dir_ready:
        mov byte [edi], 0
        push esi                ; save position in PATH string

        ; Restore to user's cwd first (clean slate for cd)
        call path_restore_cwd

        ; cd into this PATH directory
        mov esi, temp_path_buf
        call cmd_cd_internal
        test eax, eax
        jnz .path_cd_fail
        cmp dword [current_dir_lba], 0xFFFFFFFF
        je .path_cd_fail                ; virtual directory: nothing to read

        ; Now search for the program in this directory
        call hbfs_load_root_dir
        mov esi, prog_name_buf
        call hbfs_find_file
        jc .path_cd_fail
        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        je .path_cd_fail

        ; Found it! Read the file data
        movzx ebx, byte [edi + 253]
        mov [last_file_type], bl
        mov ebx, [edi + 256]    ; file size
        mov [.path_fsize], ebx
        ; A compressed program is decoded chunk by chunk into the window, so a
        ; compressed executable loads through the same claim the plain one does.
        test word [edi + 254], HBFS4_DE_COMPRESSED
        jnz .path_packed
        ; A v4 extent entry names runs, not data; read it block by block
        ; through the run list. The inline case stays one contiguous read.
        test word [edi + 254], HBFS4_DE_EXTENTS
        jnz .path_extent
        mov eax, [edi + 260]    ; start block
        mov ecx, [edi + 264]    ; block count
        cmp ecx, HBFS_READ_MAX_BLOCKS
        ja  .path_too_big       ; would overflow the program window
        shl eax, 3
        add eax, HBFS_DATA_START
        shl ecx, 3
        mov edi, PROGRAM_BASE
        call blk_cache_read
        jc .path_cd_fail
        jmp .path_loaded

.path_packed:
        mov  eax, [edi + 260]           ; start = chunk table
        mov  ecx, [edi + 256]           ; plaintext size
        mov  edi, PROGRAM_BASE
        mov  edx, PROGRAM_MAX_SIZE
        call comp_read_all
        jc   .path_cd_fail
        jmp  .path_loaded

.path_extent:
        mov ecx, [edi + 264]    ; data blocks
        cmp ecx, HBFS_READ_MAX_BLOCKS
        ja  .path_too_big
        mov [.path_ext_blocks], ecx
        mov dword [.path_ext_index], 0
        mov dword [.path_ext_entry], edi
        mov dword [.path_ext_dest], PROGRAM_BASE
.path_ext_loop:
        cmp dword [.path_ext_blocks], 0
        je  .path_loaded
        mov edi, [.path_ext_entry]
        mov ebx, [.path_ext_index]
        call hbfs_map_block
        jc  .path_cd_fail
        shl eax, 3
        add eax, HBFS_DATA_START
        mov ecx, HBFS_SECTORS_PER_BLK
        mov edi, [.path_ext_dest]
        call blk_cache_read
        jc  .path_cd_fail
        add dword [.path_ext_dest], HBFS_BLOCK_SIZE
        inc dword [.path_ext_index]
        dec dword [.path_ext_blocks]
        jmp .path_ext_loop

.path_loaded:
        ; Restore user's cwd before execution
        call path_restore_cwd
        pop esi                 ; clean up PATH string pointer
        mov eax, [.path_fsize]
        call image_load_program
        jc .refused
        mov [program_entry], eax
        jmp .found_program

.path_cd_fail:
        pop esi                 ; restore PATH string position
        jmp .path_next_dir

.path_too_big:
        ; Program is larger than PROGRAM_MAX_SIZE; refuse it rather than load
        ; it over the paging structures that follow the program window.
        call path_restore_cwd
        pop esi                 ; discard saved PATH string position
        mov esi, msg_prog_too_big
        call vga_print
        jmp .not_found

.path_not_found:
        ; Restore user's cwd
        call path_restore_cwd

        ; Not a program: a bare directory name is entered instead, the way a
        ; program name runs. Arguments mean the line was meant as a command, so
        ; the fallback only applies without them.
        cmp dword [.dir_candidate], 1
        jne .not_found
        cmp byte [program_args_buf], 0
        jne .not_found
        mov esi, prog_name_buf
        call cmd_cd_internal
        test eax, eax
        jnz .not_found
        popad
        clc
        ret

.found_program:
        cmp byte [assoc_open_pending], 1
        jne .launch_marker_done
        mov byte [assoc_open_pending], 0
        mov esi, assoc_opened_serial
        call serial_print
.launch_marker_done:

        ; Remember the shell's colour once per foreground launch (an in-place
        ; SYS_EXEC keeps the first snapshot), so the exit can give it back.
        cmp byte [prog_color_saved], 0
        jne .color_saved
        push eax
        mov al, [default_color]
        mov [prog_saved_color], al
        pop eax
        mov byte [prog_color_saved], 1
        mov byte [prog_color_persist], 0
.color_saved:

        ; Set program running flag
        mov byte [program_running], 1
        ; Clear Ctrl+C flag and exit code
        mov byte [ctrl_c_flag], 0
        mov dword [program_exit_code], 0

        ; program_entry was set by image_load_program, which picked flat, ELF
        ; or HBX from the header.
.exec_program:
        ; A launch either creates a task or - when a program calls SYS_EXEC -
        ; replaces the running one in place. Pick the stack top first, because
        ; only one of the two may clear the window: exec in place is the same
        ; process and its stack is live.
        ;
        ; A new task's window starts as a copy of the shell's, so whatever the
        ; last program left above its own image - its heap, its mmap scratch and
        ; its whole user stack - would otherwise be readable by the next one.
        call sched_get_current_task
        mov [.exec_task], eax
        test eax, eax
        jz .exec_clear_window
        cmp byte [gui_launch_flag], 1
        je .exec_clear_window           ; a GUI launch creates a task
        mov eax, [eax + TCB_USTACK]
        test eax, eax
        jnz .exec_have_top              ; exec in place keeps the top it has
        call vm_random_stack_top        ; ...but has none to keep: draw one
        jmp .exec_have_top

.exec_clear_window:
        ; Clear [image end, window end): the loader has already put this image
        ; below that point, and the trampoline is written afterwards.
        mov edi, [program_brk_init]
        mov ecx, PROGRAM_END_ADDR
        sub ecx, edi
        shr ecx, 2
        xor eax, eax
        cld
        rep stosd

        ; The stack top is randomised per launch: the window leaves only a
        ; little slack, so the spread is small, but the address no longer
        ; repeats. The trampoline and the mapped window move with it.
        call vm_random_stack_top
.exec_have_top:
        mov [program_stack_top], eax

        ; Check if this should be a background job
        cmp byte [bg_launch_flag], 1
        je .exec_bg

        mov esi, msg_exec
        call vga_print


        ; Write the SYS_EXIT trampoline just above the top, and put its address
        ; where the stack's first dword points: B8 00 00 00 00 CD 80 =
        ; mov eax, 0 / int 0x80
        mov byte [eax + 4], 0xB8
        mov dword [eax + 5], 0
        mov byte [eax + 9], 0xCD
        mov byte [eax + 10], 0x80
        lea edx, [eax + 4]
        mov [eax], edx                  ; return address into the trampoline

        ; GUI launch (Burrows): create the task READY and return so the
        ; desktop can start it later and other GUI apps keep running.
        cmp byte [gui_launch_flag], 1
        je .exec_gui_task

        ; If a task is already running, this exec came from SYS_EXEC. execve
        ; replaces the current image, it does not create a second process: reusing
        ; the task keeps its TCB/CR3/fd page and avoids leaving two RUNNING TCBs
        ; (which would make sched_exit_task reap the wrong one).
        call sched_get_current_task
        test eax, eax
        jnz .exec_legacy_ring3

        ; Run the program as a real scheduler task so it gets a TCB, private
        ; fd page, errno, address space and (later) fork/exec semantics.
        ; If task creation fails (OOM), fall back to the legacy direct IRET.
        mov esi, prog_name_buf
        call sched_set_create_name
        mov ebx, [program_entry]
        mov ecx, [program_stack_top]
        call sched_create_task  ; EAX = pid or -1
        test eax, eax
        js .exec_legacy_ring3
        call sched_set_task_args ; snapshot this launch's argv for the task
        ; The console belongs to this job until it exits or is stopped: Ctrl+C
        ; and Ctrl+Z signal the terminal's foreground process group. A task's
        ; PGID starts as its own PID, which is the id sched_create_task returned.
        mov [tty_fg_pgid], eax
        ; An HBX image with relocations is mapped at its randomised base in
        ; this task's directory; a flat, ELF or fixed-base image was already
        ; copied into the window and there is nothing to do. A mapping that
        ; cannot be made (out of frames, no area record) falls back to the
        ; window copy, with the task's saved EIP moved to match.
        push eax
        mov edi, eax
        call hbx_map_task_image
        cmp eax, -1
        jne .exec_fore_mapped
        pop eax
        push eax
        mov edi, eax
        call hbx_fallback_window
.exec_fore_mapped:
        pop eax
        ; A library is mapped into this task's own directory, so it can only be
        ; mapped now that the task has one (EXEC.md section 6); its
        ; thread-local blocks likewise.
        push eax
        mov edi, eax
        call lib_map_modules
        pop eax
        push eax
        mov edi, eax
        call tls_setup_task
        pop eax
        ; Give the task a guarded, demand-grown stack before it runs. The
        ; unmapping has to happen in the task's own directory, so switch to it
        ; and back; sched_start_task installs it again when the task is entered.
        push eax
        imul eax, TCB_SIZE
        add eax, task_table
        push eax                        ; TCB, for the stack set-up below
        call sched_apply_cr3
        pop eax
        push eax
        call paging_setup_user_stack
        pop eax
        xor eax, eax
        call sched_apply_cr3
        pop eax
        call sched_start_task   ; switches CR3/fds and never returns

.exec_legacy_ring3:
        ; exec in place: the new image may be larger, so move the break with it
        push eax
        call sched_get_current_task
        test eax, eax
        jz .exec_no_brk_reset
        mov ecx, [program_brk_init]
        test ecx, ecx
        jz .exec_no_brk_reset
        mov [eax + TCB_BRK], ecx
.exec_no_brk_reset:
        pop eax
        ; exec replaces the image in the running task, so a prepared image is
        ; mapped into that task's own directory (exec has already released the
        ; old image's areas). With no task - the legacy direct launch - there
        ; is nowhere private to put it, and the window copy is used instead.
        cmp byte [hbx_map_pending], 0
        je .exec_inplace_ready
        call sched_get_current_task
        test eax, eax
        jz .exec_inplace_window
        mov edi, [eax + TCB_PID]
        push edi
        call hbx_map_task_image
        cmp eax, -1
        jne .exec_inplace_map
        mov edi, -1
        call hbx_fallback_window
        jmp .exec_inplace_libs
.exec_inplace_map:
        pop edi
        push edi
.exec_inplace_libs:
        pop edi
        push edi
        call lib_map_modules
        pop edi
        push edi
        call tls_setup_task
        pop edi
        jmp .exec_inplace_ready
.exec_inplace_window:
        mov edi, -1
        call hbx_fallback_window
.exec_inplace_ready:
        ; When an existing task execs, its own kernel stack must stay installed as
        ; TSS ESP0; using KERNEL_STACK here would let the next syscall overwrite
        ; the shell's stack underneath it.
        call sched_get_current_task
        test eax, eax
        jz .exec_legacy_shell
        ; exec in place: the task keeps its PID, so refresh its argv slot too
        mov eax, [eax + TCB_PID]
        call sched_set_task_args
        call sched_get_current_task
        mov eax, [eax + TCB_KSTACK]
        mov [tss_struct + 4], eax
        jmp .exec_legacy_iret
.exec_legacy_shell:
        mov dword [tss_struct + 4], KERNEL_STACK

.exec_legacy_iret:
        mov eax, [program_stack_top]
        mov ebx, [program_entry]
        push dword USER_DS      ; SS3
        push eax                ; ESP3
        pushfd
        or dword [esp], 0x200   ; Ensure interrupts enabled
        push dword USER_CS      ; CS3
        push ebx                ; EIP
        iretd
        ; SYS_EXIT will jump to shell_main, we never return here

;-----------------------------------------------------------------------
; .exec_gui_task - create a READY GUI task without switching to it
;   Returns CF=0, EAX = task id; CF=1 on failure.
;
; The program is already loaded at PROGRAM_BASE in the master directory. Give
; the new task a private copy of that window before the next launch overwrites
; it, then switch back to the master directory.
;-----------------------------------------------------------------------
.exec_gui_task:
        mov byte [.exec_want_bg], 0
        jmp .exec_spawn_task

;-----------------------------------------------------------------------
; .exec_spawn_task - create a task with its own copy of the program window
;   In : [.exec_want_bg] = 0 for a GUI task, 1 for a background one
;   Returns CF=0, EAX = task id; CF=1 on failure.
;
; A background launch used to copy the image to a frame the allocator handed
; back and jump to it at that physical address, which is not reachable from
; ring 3: every background program faulted on its first instruction. It now
; gets the same private window a GUI task gets, which is what makes a server
; able to run while the shell keeps working.
;-----------------------------------------------------------------------
.exec_spawn_task:
        mov esi, prog_name_buf
        call sched_set_create_name
        mov ebx, [program_entry]
        mov ecx, [program_stack_top]
        call sched_create_task          ; EAX = task id or -1
        test eax, eax
        js .exec_gui_create_fail
        call sched_set_task_args
        cmp byte [.exec_want_bg], 0
        jne .exec_spawn_no_fg
        mov [tty_fg_pgid], eax
.exec_spawn_no_fg:

        push eax                        ; keep the id across the mapping call
        mov edi, eax
        call hbx_map_task_image
        cmp eax, -1
        jne .exec_gui_mapped
        pop eax
        push eax
        mov edi, eax
        call hbx_fallback_window
.exec_gui_mapped:
        pop eax                         ; task id
        push eax
        mov edi, eax
        call lib_map_modules
        pop eax

        push eax                        ; save task id across CR3 switches
        imul eax, TCB_SIZE
        add eax, task_table
        push eax                        ; TCB, for the stack set-up below
        call sched_apply_cr3            ; run in the new task's directory
        call paging_isolate_program_window
        test eax, eax
        js .exec_gui_iso_fail_tcb
        pop eax
        push eax
        call paging_setup_user_stack    ; guard page + demand-grown stack
        pop eax
        xor eax, eax
        call sched_apply_cr3            ; back to the master directory
        pop eax                         ; task id
        cmp byte [.exec_want_bg], 0
        je .exec_spawn_done
        ; A background task owns no console and must not compete with it.
        push eax
        imul eax, TCB_SIZE
        add eax, task_table
        mov dword [eax + TCB_PRIORITY], PRIO_LOW
        pop eax
.exec_spawn_done:
        mov [esp + 28], eax             ; return it through the pushad frame
        cmp byte [.exec_want_bg], 0
        je .exec_spawn_return
        ; Tell the user what was started. The shell keeps the prompt: it does
        ; not wait for a background task.
        push eax
        mov byte [bg_launch_flag], 0
        call vga_set_info
        mov esi, msg_bg_launched
        call vga_print
        pop eax
        push eax
        call vga_print_dec
        mov al, 10
        call vga_putchar
        pop eax
        call vga_reset_color
.exec_spawn_return:
        popad
        clc
        ret

.exec_gui_iso_fail_tcb:
        pop eax                         ; drop the TCB copy
.exec_gui_iso_fail:
        pop eax
        call sched_free_ready_task
        mov dword [esp + 28], -1
        popad
        stc
        ret

.exec_gui_create_fail:
        cmp byte [.exec_want_bg], 0
        je .exec_create_fail_out
        mov byte [bg_launch_flag], 0
.exec_create_fail_out:
        mov dword [esp + 28], -1
        popad
        stc
        ret

.exec_bg:
        ; Launch program as a background scheduler task. The shell does not wait
        ; for it, and it owns no console.
        mov byte [program_running], 0
        mov byte [prog_color_saved], 0
        ; A prepared HBX image is mapped into the window before the task's own
        ; copy is taken.
        cmp byte [hbx_map_pending], 0
        je .exec_bg_mapped
        mov edi, -1
        call hbx_fallback_window
.exec_bg_mapped:
        mov byte [.exec_want_bg], 1
        jmp .exec_spawn_task

.exec_want_bg:   dd 0           ; 1 while a background task is being made
.exec_task:      dd 0           ; the task running at exec time, or 0

.path_fsize: dd 0               ; Temp storage for file size during PATH search
.path_ext_blocks: dd 0         ; Remaining data blocks of a v4 extent program
.path_ext_index: dd 0          ; Logical block being loaded
.path_ext_entry: dd 0          ; Directory entry describing the runs
.path_ext_dest:  dd 0          ; Where the next block lands in the program window
.dir_candidate: dd 0            ; 1 when the typed name is a directory here

.refused:
        ; The file was found and the loader refused it, and has already printed
        ; the reason; the dispatcher must not call it an unknown command.
        mov byte [program_refused], 1
.not_found:
        call shell_status_fail
        popad
        stc
        ret

;---------------------------------------
; Redirection helpers
;---------------------------------------
shell_redir_reset:
        mov byte [stdout_redir_active], 0
        mov byte [stdout_redir_append], 0
        mov byte [stdin_redir_active], 0
        mov dword [stdout_redir_len], 0
        mov dword [stdin_redir_len], 0
        mov dword [stdin_redir_pos], 0
        mov byte [redir_out_name], 0
        mov byte [redir_in_name], 0
        mov byte [redir_out_buf], 0
        ret

shell_prepare_redirection:
        pushad

        call shell_redir_reset
        mov esi, line_buffer
        ; 0 = outside quotes, 1 = inside "...", 2 = inside '...'. EBX carried
        ; whatever the caller left in it, so a `>` could be scanned as part of a
        ; quoted string and `echo x > file` would print the redirect instead.
        xor ebx, ebx
.spr_scan:
        mov al, [esi]
        test al, al
        jz .spr_ok

        ; --- Quote state tracking ---
        cmp al, '"'
        jne .spr_try_single
        cmp ebx, 2              ; Not if in single quotes
        je .spr_scan_next
        xor ebx, 1              ; Toggle double quote state
        jmp .spr_scan_next
.spr_try_single:
        cmp al, "'"
        jne .spr_check_redir
        cmp ebx, 1              ; Not if in double quotes
        je .spr_scan_next
        xor ebx, 2              ; Toggle single quote state
        jmp .spr_scan_next

.spr_check_redir:
        test ebx, ebx           ; Are we in quotes?
        jnz .spr_scan_next      ; If so, skip redirection checks

        ; --- Redirection character check (only if not in quotes) ---
        cmp al, '>'
        je .spr_stdout
        cmp al, '<'
        je .spr_stdin

.spr_scan_next:
        inc esi
        jmp .spr_scan

.spr_stdout:
        mov byte [esi], 0
        inc esi
        mov byte [stdout_redir_append], 0
        cmp byte [esi], '>'
        jne .spr_stdout_name
        mov byte [stdout_redir_append], 1
        inc esi
.spr_stdout_name:
        call skip_spaces
        mov edi, redir_out_name
        call copy_word
        cmp byte [redir_out_name], 0
        je .spr_syntax_err
        mov byte [stdout_redir_active], 1
        mov dword [stdout_redir_len], 0
        mov byte [redir_out_buf], 0
        jmp .spr_scan

.spr_stdin:
        mov byte [esi], 0
        inc esi
        call skip_spaces
        mov edi, redir_in_name
        call copy_word
        cmp byte [redir_in_name], 0
        je .spr_syntax_err
        push esi
        mov esi, redir_in_name
        call hbfs_find_file_global
        jc .spr_in_err_pop
        mov eax, [edi + 256]
        cmp eax, BATCH_BUFFER_SIZE - 1
        ja .spr_in_big_pop
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .spr_in_size_ok
        call gff_restore_cwd
.spr_in_size_ok:
        pop esi
        mov esi, redir_in_name
        mov edi, redir_in_buf
        call hbfs_read_file
        jc .spr_in_err
        mov [stdin_redir_len], ecx
        mov dword [stdin_redir_pos], 0
        mov byte [stdin_redir_active], 1
        jmp .spr_scan

.spr_in_err_pop:
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .spr_in_err_pop_done
        call gff_restore_cwd
.spr_in_err_pop_done:
        pop esi
.spr_in_err:
        call shell_status_fail
        call shell_redir_reset
        mov esi, msg_redir_in_err
        call vga_print
        popad
        stc
        ret

.spr_in_big_pop:
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .spr_in_big_pop_done
        call gff_restore_cwd
.spr_in_big_pop_done:
        pop esi
        call shell_status_fail
        call shell_redir_reset
        mov esi, msg_redir_too_big
        call vga_print
        popad
        stc
        ret

.spr_syntax_err:
        call shell_status_fail
        call shell_redir_reset
        mov esi, msg_redir_syntax
        call vga_print
        popad
        stc
        ret

.spr_ok:
        popad
        clc
        ret

shell_finish_redirection:
        pushad
        cmp byte [stdout_redir_active], 1
        jne .sfr_reset

        ; If redirection was active but for an internal buffer (like a pipe
        ; or command substitution), there's no file to write. Just reset.
        cmp byte [redir_out_name], 0
        je .sfr_reset

        mov eax, [stdout_redir_len]
        mov byte [redir_out_buf + eax], 0

        ; A mount that is not the volume itself - a share from another machine,
        ; procfs - takes the output through the VFS. The HBFS writer below
        ; cannot reach one, so without this `echo x > /mnt/file` would create a
        ; file on the volume named "/mnt/file".
        mov ebx, redir_out_name
        call vfs_route
        test eax, eax
        jz .sfr_hbfs
        cmp byte [eax + VFS_MT_TYPE], VFS_FS_HBFS
        je .sfr_hbfs
        mov ebx, redir_out_name
        mov ecx, FD_FLAG_WRITE
        call vfs_open
        cmp eax, -1
        je .sfr_fail
        mov [.sfr_vfd], eax
        mov ebx, eax
        mov ecx, redir_out_buf
        mov edx, [stdout_redir_len]
        call vfs_write
        mov ebx, [.sfr_vfd]
        call vfs_close
        jmp .sfr_reset

.sfr_hbfs:
        ; The name is a path, not just a name: `echo x > /dir/name` has to land
        ; in /dir. Taking the whole string as the name stored an entry nothing
        ; could look up, so the write appeared to succeed and `cat /dir/name`
        ; said "File not found".
        mov esi, redir_out_name
        call path_split
        call path_enter
        cmp eax, 0
        jne .sfr_fail_leave

        ; `>` replaces the file's contents; only `>>` reads the old ones first.
        ; The append flag was recorded but never read, so every `>` appended.
        cmp byte [stdout_redir_append], 1
        jne .sfr_write_new

        mov esi, path_base_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .sfr_write_new
        mov ebx, ecx
        mov eax, ebx
        add eax, [stdout_redir_len]
        cmp eax, PROGRAM_MAX_SIZE - 1
        ja .sfr_fail_leave
        mov esi, redir_out_buf
        mov edi, PROGRAM_BASE
        add edi, ebx
        mov ecx, [stdout_redir_len]
        rep movsb
        mov esi, path_base_buf
        mov ecx, ebx
        add ecx, [stdout_redir_len]
        mov edi, PROGRAM_BASE
        movzx edx, byte [last_file_type]
        cmp edx, FTYPE_FREE
        jne .sfr_append_type_ok
        mov edx, FTYPE_TEXT
.sfr_append_type_ok:
        call hbfs_create_file
        jc .sfr_fail_leave
        call path_leave
        jmp .sfr_reset

.sfr_write_new:
        mov esi, path_base_buf
        mov ecx, [stdout_redir_len]
        mov edi, redir_out_buf
        mov edx, FTYPE_TEXT
        call hbfs_create_file
        jc .sfr_fail_leave
        call path_leave
        jmp .sfr_reset

.sfr_fail_leave:
        call path_leave

.sfr_fail:
        call shell_status_fail
        call shell_redir_reset
        mov esi, msg_write_err
        call vga_print
        popad
        ret

.sfr_reset:
        call shell_redir_reset
        popad
        ret
.sfr_vfd: dd 0

shell_use_stdin_as_input:
        cmp byte [stdin_redir_active], 1
        jne .susi_no_input
        push edi
        mov ecx, [stdin_redir_len]
        cmp ecx, PROGRAM_MAX_SIZE - 1
        jle .susi_size_ok
        mov ecx, PROGRAM_MAX_SIZE - 1
.susi_size_ok:
        mov edx, ecx
        mov esi, redir_in_buf
        mov edi, PROGRAM_BASE
        rep movsb
        mov byte [PROGRAM_BASE + edx], 0
        mov [stdin_redir_pos], edx
        mov byte [stdin_redir_active], 0
        mov esi, PROGRAM_BASE
        mov ecx, edx
        pop edi
        clc
        ret
.susi_no_input:
        stc
        ret

shell_execute_pipeline:
        pushad
        mov esi, line_buffer
.sep_scan:
        mov al, [esi]
        test al, al
        jz .sep_none
        cmp al, '|'
        je .sep_found
        inc esi
        jmp .sep_scan

.sep_none:
        popad
        clc
        ret

.sep_found:
        mov esi, line_buffer
        mov edi, pipe_work_buf
        call str_copy
        mov byte [pipe_has_input], 0
        mov dword [pipe_input_len], 0
        mov esi, pipe_work_buf

.pipe_next_stage:
        call skip_spaces
        cmp byte [esi], 0
        je .pipe_done

        mov edi, esi
.pipe_find_end:
        mov al, [esi]
        test al, al
        jz .pipe_last_stage
        cmp al, '|'
        je .pipe_mid_stage
        inc esi
        jmp .pipe_find_end

.pipe_mid_stage:
        mov byte [esi], 0
        lea ebx, [esi + 1]
        mov esi, edi
        call skip_spaces
        cmp byte [esi], 0
        je .pipe_syntax
        mov edi, line_buffer
        call str_copy

        mov dl, [pipe_has_input]
        mov eax, [pipe_input_len]
        call shell_prepare_redirection
        jc .pipe_fail
        cmp dl, 0
        je .pipe_input_ready
        cmp byte [stdin_redir_active], 1
        je .pipe_input_ready
        mov byte [stdin_redir_active], 1
        mov dword [stdin_redir_len], eax
        mov dword [stdin_redir_pos], 0
.pipe_input_ready:
        mov byte [stdout_redir_active], 1
        mov byte [stdout_redir_append], 0
        mov dword [stdout_redir_len], 0
        mov byte [redir_out_name], 0
        mov byte [redir_out_buf], 0

        mov esi, line_buffer
        call skip_spaces
        cmp byte [esi], 0
        je .pipe_syntax
        call shell_dispatch_core

        mov eax, [stdout_redir_len]
        cmp eax, BATCH_BUFFER_SIZE - 1
        jbe .pipe_len_ok
        mov eax, BATCH_BUFFER_SIZE - 1
.pipe_len_ok:
        mov [pipe_input_len], eax
        mov byte [redir_out_buf + eax], 0
        mov esi, redir_out_buf
        mov edi, redir_in_buf
        mov ecx, eax
        rep movsb
        mov byte [redir_in_buf + eax], 0
        mov byte [pipe_has_input], 1
        mov byte [stdout_redir_active], 0
        mov byte [stdout_redir_append], 0
        mov dword [stdout_redir_len], 0

        mov esi, ebx
        jmp .pipe_next_stage

.pipe_last_stage:
        mov esi, edi
        call skip_spaces
        cmp byte [esi], 0
        je .pipe_syntax
        mov edi, line_buffer
        call str_copy

        mov dl, [pipe_has_input]
        mov eax, [pipe_input_len]
        call shell_prepare_redirection
        jc .pipe_fail
        cmp dl, 0
        je .pipe_last_input_ready
        cmp byte [stdin_redir_active], 1
        je .pipe_last_input_ready
        mov byte [stdin_redir_active], 1
        mov dword [stdin_redir_len], eax
        mov dword [stdin_redir_pos], 0
.pipe_last_input_ready:
        mov esi, line_buffer
        call skip_spaces
        cmp byte [esi], 0
        je .pipe_syntax
        call shell_dispatch_core
        call shell_finish_redirection

.pipe_done:
        call shell_redir_reset
        popad
        stc
        ret

.pipe_syntax:
        call shell_status_fail
        call shell_redir_reset
        mov esi, msg_redir_syntax
        call vga_print
        popad
        stc
        ret

.pipe_fail:
        call shell_status_fail
        call shell_redir_reset
        popad
        stc
        ret

;---------------------------------------
; Command: enter - Hex entry mode
;---------------------------------------
cmd_enter_hex:
        pushad
        mov edi, PROGRAM_BASE   ; Write hex data here

.hex_prompt:
        push edi
        mov byte [vga_color], COLOR_PROMPT
        mov al, 'h'
        call vga_putchar
        call vga_reset_color

        ; Read a line
        mov esi, temp_line_buf
        push esi
        mov edi, temp_line_buf
        xor ecx, ecx

.read_hex_line:
        call kb_getchar
        cmp al, 0x0D
        je .hex_line_done
        cmp al, 0x0A
        je .hex_line_done
        mov [edi], al
        inc edi
        inc ecx
        call vga_putchar
        jmp .read_hex_line

.hex_line_done:
        mov byte [edi], 0
        mov al, 0x0A
        call vga_putchar
        pop esi
        pop edi

        ; Empty line = end of hex input
        or ecx, ecx
        jz .hex_save

        ; Parse hex bytes from line
.parse_hex:
        call parse_hex_byte
        jc .hex_prompt          ; CF=set = end of input, get more
        stosb                   ; CF=clear = valid byte, store it
        jmp .parse_hex

.hex_save:
        ; Calculate size
        mov ecx, edi
        sub ecx, PROGRAM_BASE

        ; Ask for filename
        mov byte [vga_color], COLOR_PROMPT
        mov al, '*'
        call vga_putchar
        call vga_reset_color

        push ecx
        mov edi, filename_buf
        xor ecx, ecx
.read_name:
        call kb_getchar
        cmp al, 0x0D
        je .name_done
        cmp al, 0x0A
        je .name_done
        mov [edi], al
        inc edi
        inc ecx
        call vga_putchar
        jmp .read_name

.name_done:
        mov byte [edi], 0
        mov al, 0x0A
        call vga_putchar
        pop ecx

        ; Save file as executable
        mov esi, filename_buf
        mov edi, PROGRAM_BASE
        mov edx, FTYPE_EXEC
        call hbfs_create_file
        jc .save_fail

        mov esi, msg_saved
        call vga_print
        popad
        ret

.save_fail:
        call vga_set_error
        mov esi, msg_write_err
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: copy - Copy a file
; Flags: -v  verbose (print filenames)
;---------------------------------------
cmd_copy_file:
        pushad

        ; Parse source filename
        mov edi, filename_buf
        call copy_word
        call skip_spaces

        ; Parse dest filename
        mov edi, filename_buf2
        call copy_word

        ; Validate args
        cmp byte [filename_buf], 0
        je .usage_error
        cmp byte [filename_buf2], 0
        je .usage_error

        ; Wildcard source?
        mov esi, filename_buf
        call str_has_wildcards
        jc .copy_wild

        ; Load source file
        push esi
        mov esi, filename_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .src_not_found

        ; ECX = file size already returned by hbfs_read_file

        ; Create dest file, preserving source type
        mov esi, filename_buf2
        mov edi, PROGRAM_BASE
        movzx edx, byte [last_file_type]
        call hbfs_create_file
        jc .copy_fail

        pop esi
        ; -v: print what was copied
        mov eax, 21            ; 'v' - 'a'
        call test_flag
        jnc .copy_quiet
        push esi
        mov esi, msg_copy_prefix
        call vga_print
        mov esi, filename_buf
        call vga_print
        mov esi, msg_copy_arrow
        call vga_print
        mov esi, filename_buf2
        call vga_print
        mov al, 0x0A
        call vga_putchar
        pop esi
.copy_quiet:
        mov esi, msg_copied
        call vga_print
        popad
        ret

.usage_error:
        call vga_set_error
        mov esi, msg_copy_usage
        call vga_print
        call vga_reset_color
        popad
        ret

.copy_wild:
        ; Count matches first
        call hbfs_load_root_dir
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        xor ebx, ebx                    ; match count

.cw_count_loop:
        cmp ecx, 0
        je .cw_count_done
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .cw_count_next
        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        je .cw_count_next

        push ecx
        push edi
        mov esi, filename_buf
        call wildcard_match
        pop edi
        pop ecx
        jnc .cw_count_next
        inc ebx

.cw_count_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jmp .cw_count_loop

.cw_count_done:
        cmp ebx, 0
        je .wild_not_found

        ; If multiple matches, destination must contain '*'
        cmp ebx, 1
        jle .cw_copy_begin
        mov esi, filename_buf2
        call str_has_asterisk
        jc .cw_copy_begin
        call vga_set_error
        mov esi, msg_wild_needs_star
        call vga_print
        call vga_reset_color
        popad
        ret

.cw_copy_begin:
        call hbfs_load_root_dir
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        xor ebx, ebx                    ; copied count

.cw_loop:
        cmp ecx, 0
        je .cw_done
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .cw_next
        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        je .cw_next

        push ecx
        push edi
        mov esi, filename_buf
        call wildcard_match
        pop edi
        pop ecx
        jnc .cw_next

        ; source entry name -> wildcard_src_buf
        push ecx
        push edi
        mov esi, edi
        mov edi, wildcard_src_buf
        call str_copy
        pop edi
        pop ecx

        ; build destination name
        mov esi, filename_buf2
        call str_has_asterisk
        jc .cw_expand
        mov esi, filename_buf2
        mov edi, wildcard_dst_buf
        call str_copy
        jmp .cw_create

.cw_expand:
        mov esi, filename_buf2
        mov edi, wildcard_dst_buf
        mov edx, wildcard_src_buf
        call wildcard_expand_star

.cw_create:
        push ecx
        push edi
        mov esi, wildcard_dst_buf
        xor edx, edx
.cw_copy_name:
        cmp edx, HBFS_MAX_FILENAME
        jge .cw_name_trunc
        lodsb
        mov [edi + edx], al
        inc edx
        test al, al
        jnz .cw_copy_name
        jmp .cw_name_done
.cw_name_trunc:
        mov byte [edi + HBFS_MAX_FILENAME], 0
.cw_name_done:
        call rtc_get_timestamp
        mov [edi + DIRENT_MODIFIED], eax
        pop edi
        pop ecx
        inc ebx

.cw_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jmp .cw_loop

.cw_done:
        cmp ebx, 0
        je .wild_not_found
        mov esi, msg_copied
        call vga_print
        popad
        ret

.wild_not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

.src_not_found:
        pop esi
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

.copy_fail:
        pop esi
        call vga_set_error
        mov esi, msg_write_err
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: ren - Rename a file
; Usage: ren oldname newname
;---------------------------------------
cmd_rename_file:
        pushad

        ; Parse old filename
        mov edi, filename_buf
        call copy_word
        call skip_spaces

        ; Parse new filename
        mov edi, filename_buf2
        call copy_word

        ; Validate args
        cmp byte [filename_buf], 0
        je .ren_usage
        cmp byte [filename_buf2], 0
        je .ren_usage

        ; Wildcard source pattern?
        mov esi, filename_buf
        call str_has_wildcards
        jc .ren_wild

        ; Find old file in directory (global search)
        mov esi, filename_buf
        call hbfs_find_file_global
        jc .ren_not_found

        ; The new name has to be free, and free as a stream namespace too:
        ; two entries sharing a name, or two files' streams under one base,
        ; are states the delete path cannot undo whole.
        mov esi, filename_buf2
        call hbfs_find_file
        jnc .ren_taken
        mov esi, filename_buf2
        call stream_namespace_taken
        jc .ren_taken

        ; The streams follow the name, in the same transaction as the base.
        call hbfs_journal_begin
        mov esi, filename_buf
        mov edi, filename_buf2
        call stream_sweep_rename
        jc .ren_abort

        ; The sweep reloaded the directory, so find the base again by name.
        mov esi, filename_buf
        call hbfs_find_file
        jc .ren_abort

        ; Copy new name into entry (max 252 chars)
        push edi
        mov esi, filename_buf2
        xor ecx, ecx
.copy_new_name:
        cmp ecx, HBFS_MAX_FILENAME
        jge .name_truncate
        lodsb
        stosb
        inc ecx
        test al, al
        jnz .copy_new_name
        jmp .name_copied
.name_truncate:
        mov byte [edi], 0      ; Force null-terminate
.name_copied:
        pop edi

        ; Update modified timestamp
        mov eax, [tick_count]
        mov [edi + 272], eax

        call hbfs_save_root_dir
        jc .ren_abort
        call hbfs_journal_commit

        ; Restore CWD if global search changed it
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .ren_no_restore
        call gff_restore_cwd
.ren_no_restore:
        mov esi, msg_renamed
        call vga_print
        popad
        ret

.ren_taken:
        call vga_set_error
        mov esi, msg_ren_taken
        call vga_print
        call vga_reset_color
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .ren_taken_done
        call gff_restore_cwd
.ren_taken_done:
        popad
        ret

.ren_abort:
        call hbfs_journal_abort
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .ren_abort_done
        call gff_restore_cwd
.ren_abort_done:
        call vga_set_error
        mov esi, msg_ren_failed
        call vga_print
        call vga_reset_color
        popad
        ret

.ren_usage:
        call vga_set_error
        mov esi, msg_ren_usage
        call vga_print
        call vga_reset_color
        popad
        ret

.ren_wild:
        ; Count matches first
        call hbfs_load_root_dir
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        xor ebx, ebx                    ; match count

.rw_count_loop:
        cmp ecx, 0
        je .rw_count_done
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .rw_count_next
        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        je .rw_count_next
        cmp byte [edi + DIRENT_TYPE], FTYPE_STREAM
        je .rw_count_next

        push ecx
        push edi
        mov esi, filename_buf
        call wildcard_match
        pop edi
        pop ecx
        jnc .rw_count_next
        inc ebx

.rw_count_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jmp .rw_count_loop

.rw_count_done:
        cmp ebx, 0
        je .ren_not_found

        ; If multiple matches, destination must contain '*'
        cmp ebx, 1
        jle .rw_do
        mov esi, filename_buf2
        call str_has_asterisk
        jc .rw_do
        call vga_set_error
        mov esi, msg_wild_needs_star
        call vga_print
        call vga_reset_color
        popad
        ret

.rw_do:
        call hbfs_load_root_dir
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        xor ebx, ebx                    ; renamed count

.rw_loop:
        cmp ecx, 0
        je .rw_done
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .rw_next
        cmp byte [edi + DIRENT_TYPE], FTYPE_STREAM
        je .rw_next

        push ecx
        push edi
        mov esi, filename_buf
        call wildcard_match
        pop edi
        pop ecx
        jnc .rw_next

        ; A wildcard rename renames entries in place while it scans, so a
        ; stream could not be moved without invalidating the scan. Refuse the
        ; whole set rather than orphan the streams.
        push ecx
        push edi
        mov esi, edi
        mov edi, wildcard_src_buf
        call str_copy
        pop edi
        pop ecx
        mov esi, wildcard_src_buf
        call stream_namespace_taken
        jc .rw_streams

        ; source entry name -> wildcard_src_buf
        push ecx
        push edi
        mov esi, edi
        mov edi, wildcard_src_buf
        call str_copy
        pop edi
        pop ecx

        ; build destination name
        mov esi, filename_buf2
        call str_has_asterisk
        jc .rw_expand
        mov esi, filename_buf2
        mov edi, wildcard_dst_buf
        call str_copy
        jmp .rw_write

.rw_expand:
        mov esi, filename_buf2
        mov edi, wildcard_dst_buf
        mov edx, wildcard_src_buf
        call wildcard_expand_star

.rw_write:
        ; Copy new name into matched entry
        push ecx
        push edi
        mov esi, wildcard_dst_buf
        xor edx, edx
.rw_copy_name:
        cmp edx, HBFS_MAX_FILENAME
        jge .rw_name_trunc
        lodsb
        mov [edi + edx], al
        inc edx
        test al, al
        jnz .rw_copy_name
        jmp .rw_name_done
.rw_name_trunc:
        mov byte [edi + HBFS_MAX_FILENAME], 0
.rw_name_done:
        call rtc_get_timestamp
        mov [edi + DIRENT_MODIFIED], eax
        pop edi
        pop ecx
        inc ebx

.rw_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jmp .rw_loop

.rw_done:
        call hbfs_save_root_dir
        mov esi, msg_renamed
        call vga_print
        popad
        ret

.rw_streams:
        call vga_set_error
        mov esi, msg_ren_streams
        call vga_print
        call vga_reset_color
        popad
        ret

.ren_not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; Command: stat <filename>
; Show detailed file information
;---------------------------------------
cmd_stat:
        pushad
        ; Skip leading spaces
.stat_skip:
        cmp byte [esi], ' '
        jne .stat_go
        inc esi
        jmp .stat_skip
.stat_go:
        cmp byte [esi], 0
        je .stat_usage

        ; Find file in current directory
        call hbfs_load_root_dir
        call hbfs_find_file
        jc .stat_not_found
        ; EDI = pointer to directory entry

        ; Print "  File: <name>"
        mov esi, .stat_lbl_file
        call vga_print
        push edi
        mov esi, edi            ; filename at start of entry
        call vga_print
        pop edi
        mov al, 0x0A
        call vga_putchar

        ; Print "  Type: <type>"
        mov esi, .stat_lbl_type
        call vga_print
        movzx eax, byte [edi + 253]
        cmp eax, FTYPE_FILE
        je .stat_t_file
        cmp eax, FTYPE_DIR
        je .stat_t_dir
        cmp eax, FTYPE_EXEC
        je .stat_t_exec
        cmp eax, FTYPE_BATCH
        je .stat_t_batch
        cmp eax, FTYPE_LINK
        je .stat_t_link
        mov esi, .stat_t_unk
        jmp .stat_t_done
.stat_t_file:
        mov esi, .stat_t_file_s
        jmp .stat_t_done
.stat_t_dir:
        mov esi, .stat_t_dir_s
        jmp .stat_t_done
.stat_t_exec:
        mov esi, .stat_t_exec_s
        jmp .stat_t_done
.stat_t_batch:
        mov esi, .stat_t_batch_s
        jmp .stat_t_done
.stat_t_link:
        mov esi, .stat_t_link_s
        jmp .stat_t_done
.stat_t_done:
        call vga_print
        mov al, 0x0A
        call vga_putchar

        ; Print "  Size: <bytes> bytes"
        mov esi, .stat_lbl_size
        call vga_print
        mov eax, [edi + DIRENT_SIZE]
        call vga_print_dec
        mov esi, .stat_bytes
        call vga_print

        ; Print " (<N> blocks)"
        mov esi, .stat_lbl_paren
        call vga_print
        mov eax, [edi + DIRENT_BLOCK_COUNT]
        call vga_print_dec
        mov esi, .stat_blocks
        call vga_print

        ; Print "  Block: <start_block>"
        mov esi, .stat_lbl_block
        call vga_print
        mov eax, [edi + DIRENT_START_BLOCK]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar

        ; Print "  Created:  YYYY-MM-DD HH:MM:SS"
        mov esi, .stat_lbl_created
        call vga_print
        mov ebx, [edi + DIRENT_CREATED]
        call .stat_print_ts
        mov al, 0x0A
        call vga_putchar

        ; Print "  Modified: YYYY-MM-DD HH:MM:SS"
        mov esi, .stat_lbl_modified
        call vga_print
        mov ebx, [edi + DIRENT_MODIFIED]
        call .stat_print_ts
        mov al, 0x0A
        call vga_putchar

        ; Print "  Permissions: rwxrwxrwx (octal)"
        mov esi, .stat_lbl_perms
        call vga_print
        movzx eax, word [edi + DIRENT_PERMS]
        push edi
        push eax
        ; Print symbolic rwxrwxrwx
        mov edi, .stat_rwx_buf
        mov ecx, 9
        mov ebx, eax
.stat_rwx_loop:
        mov eax, 9
        sub eax, ecx            ; bit index 8..0
        bt ebx, eax
        jnc .stat_rwx_dash
        ; map bit position to r/w/x char: mod 3: 0=r,1=w,2=x
        mov eax, 9
        sub eax, ecx
        mov edx, eax
        mov eax, edx
        xor edx, edx
        push ecx
        mov ecx, 3
        div ecx
        pop ecx
        ; EDX = remainder: 0=r,1=w,2=x
        cmp edx, 0
        je .stat_rwx_r
        cmp edx, 1
        je .stat_rwx_w
        mov byte [edi], 'x'
        inc edi
        dec ecx
        jnz .stat_rwx_loop
        jmp .stat_rwx_done
.stat_rwx_r:
        mov byte [edi], 'r'
        inc edi
        dec ecx
        jnz .stat_rwx_loop
        jmp .stat_rwx_done
.stat_rwx_w:
        mov byte [edi], 'w'
        inc edi
        dec ecx
        jnz .stat_rwx_loop
        jmp .stat_rwx_done
.stat_rwx_dash:
        mov byte [edi], '-'
        inc edi
        dec ecx
        jnz .stat_rwx_loop
.stat_rwx_done:
        mov byte [edi], 0
        pop eax
        pop edi
        mov esi, .stat_rwx_buf
        call vga_print
        mov al, ' '
        call vga_putchar
        mov al, '('
        call vga_putchar
        movzx eax, word [edi + DIRENT_PERMS]
        ; Print octal: 3 digits (each 3 bits)
        push eax
        shr eax, 6
        and eax, 7
        add al, '0'
        call vga_putchar
        pop eax
        push eax
        shr eax, 3
        and eax, 7
        add al, '0'
        call vga_putchar
        pop eax
        and eax, 7
        add al, '0'
        call vga_putchar
        mov al, ')'
        call vga_putchar
        mov al, 0x0A
        call vga_putchar

        ; Print "  Owner:  <uid>"
        mov esi, .stat_lbl_owner
        call vga_print
        movzx eax, word [edi + DIRENT_OWNER]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar

        ; If symlink, show target
        cmp byte [edi + 253], FTYPE_LINK
        jne .stat_done
        mov esi, .stat_lbl_target
        call vga_print
        ; Read symlink target from disk
        mov eax, [edi + DIRENT_START_BLOCK]
        shl eax, 3
        add eax, HBFS_DATA_START
        mov ecx, HBFS_SECTORS_PER_BLK  ; a whole block: one sector of it would
                                       ; be ciphertext on an encrypted volume
        push edi
        mov edi, .ln_read_buf
        call blk_cache_read
        pop edi
        jc .stat_done
        mov esi, .ln_read_buf
        call vga_print
        mov al, 0x0A
        call vga_putchar

.stat_done:
        popad
        ret

.stat_usage:
        mov esi, .stat_usage_s
        call vga_print
        popad
        ret

.stat_not_found:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

; Print packed RTC timestamp in EBX as YYYY-MM-DD HH:MM:SS
.stat_print_ts:
        push ebx
        ; Year
        mov eax, ebx
        shr eax, 25
        and eax, 0x7F
        add eax, 2000
        call vga_print_dec
        mov al, '-'
        call vga_putchar
        ; Month
        mov eax, ebx
        shr eax, 21
        and eax, 0x0F
        cmp eax, 10
        jge .spt_mon
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.spt_mon:
        call vga_print_dec
        mov al, '-'
        call vga_putchar
        ; Day
        mov eax, ebx
        shr eax, 16
        and eax, 0x1F
        cmp eax, 10
        jge .spt_day
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.spt_day:
        call vga_print_dec
        mov al, ' '
        call vga_putchar
        ; Hour
        mov eax, ebx
        shr eax, 11
        and eax, 0x1F
        cmp eax, 10
        jge .spt_hr
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.spt_hr:
        call vga_print_dec
        mov al, ':'
        call vga_putchar
        ; Minute
        mov eax, ebx
        shr eax, 5
        and eax, 0x3F
        cmp eax, 10
        jge .spt_min
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.spt_min:
        call vga_print_dec
        mov al, ':'
        call vga_putchar
        ; Second (*2)
        mov eax, ebx
        and eax, 0x1F
        shl eax, 1
        cmp eax, 10
        jge .spt_sec
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.spt_sec:
        call vga_print_dec
        pop ebx
        ret

.stat_lbl_file:     db "  File: ", 0
.stat_lbl_type:     db "  Type: ", 0
.stat_lbl_size:     db "  Size: ", 0
.stat_bytes:        db " bytes ", 0
.stat_lbl_paren:    db "(", 0
.stat_blocks:       db " blocks)", 0x0A, 0
.stat_lbl_block:    db " Block: ", 0
.stat_lbl_created:  db "  Created:  ", 0
.stat_lbl_modified: db "  Modified: ", 0
.stat_lbl_perms:    db "  Perms:    ", 0
.stat_lbl_owner:    db "  Owner:    ", 0
.stat_t_file_s:     db "regular file", 0
.stat_t_dir_s:      db "directory", 0
.stat_t_exec_s:     db "executable", 0
.stat_t_batch_s:    db "batch script", 0
.stat_t_link_s:     db "symbolic link", 0
.stat_t_unk:        db "unknown", 0
.stat_usage_s:      db "Usage: stat <filename>", 0x0A, 0
.stat_lbl_target:   db "  Target: ", 0
.stat_rwx_buf:      times 10 db 0
.ln_read_buf:       times HBFS_BLOCK_SIZE db 0

;---------------------------------------
; Command: fsck
; Filesystem consistency check
;---------------------------------------

;---------------------------------------
; Command: ln -s <target> <linkname>
; Create a symbolic link
;---------------------------------------
cmd_ln:
        pushad
        ; Expect "-s" flag
        cmp byte [esi], '-'
        jne .ln_usage
        cmp byte [esi + 1], 's'
        jne .ln_usage
        add esi, 2
        ; Skip spaces
.ln_skip1:
        cmp byte [esi], ' '
        jne .ln_get_target
        inc esi
        jmp .ln_skip1
.ln_get_target:
        cmp byte [esi], 0
        je .ln_usage
        ; ESI points to target path
        mov [.ln_target], esi
        ; Find end of target (next space)
.ln_scan_target:
        cmp byte [esi], 0
        je .ln_usage           ; no link name
        cmp byte [esi], ' '
        je .ln_got_target
        inc esi
        jmp .ln_scan_target
.ln_got_target:
        mov byte [esi], 0     ; null-terminate target
        inc esi
        ; Skip spaces before linkname
.ln_skip2:
        cmp byte [esi], ' '
        jne .ln_get_name
        inc esi
        jmp .ln_skip2
.ln_get_name:
        cmp byte [esi], 0
        je .ln_usage
        ; ESI = linkname, [.ln_target] = target path
        ; Compute target path length
        push esi               ; save linkname
        mov esi, [.ln_target]
        xor ecx, ecx
.ln_len:
        cmp byte [esi + ecx], 0
        je .ln_len_done
        inc ecx
        jmp .ln_len
.ln_len_done:
        inc ecx                ; include null terminator
        mov [.ln_tgt_len], ecx

        ; Copy target path to a temp buffer for hbfs_create_file
        mov esi, [.ln_target]
        mov edi, .ln_buf
        rep movsb

        pop esi                ; ESI = linkname
        ; Create symlink entry: name=linkname, data=target path, type=FTYPE_LINK
        mov ecx, [.ln_tgt_len]
        mov edi, .ln_buf       ; data = target path
        mov edx, FTYPE_LINK
        call hbfs_create_file
        jc .ln_fail
        ; Invalidate dir cache
        mov dword [dir_cache_lba], 0

        mov esi, .ln_done
        call vga_print
        popad
        ret

.ln_fail:
        call vga_set_error
        mov esi, .ln_err
        call vga_print
        call vga_reset_color
        popad
        ret

.ln_usage:
        mov esi, .ln_usage_s
        call vga_print
        popad
        ret

.ln_target:    dd 0
.ln_tgt_len:   dd 0
.ln_done:      db "Link created.", 0x0A, 0
.ln_err:       db "Failed to create link.", 0x0A, 0
.ln_usage_s:   db "Usage: ln -s <target> <linkname>", 0x0A, 0
.ln_buf:       times 256 db 0

;---------------------------------------
; Command: props <filename>
; Open the graphical property sheet for a file, where the permission bits
; can be edited with single keys. The sheet is a standalone screen, so it
; works with or without the desktop running.
;---------------------------------------
cmd_props:
        pushad
        call skip_spaces
        cmp byte [esi], 0
        je .props_usage

        mov edi, props_name_buf
        xor ecx, ecx
.props_copy:
        mov al, [esi]
        cmp al, ' '
        je .props_copied
        cmp al, 0
        je .props_copied
        mov [edi], al
        inc edi
        inc esi
        inc ecx
        cmp ecx, 127
        jb .props_copy
.props_copied:
        mov byte [edi], 0
        cmp byte [props_name_buf], 0
        je .props_usage

        cmp byte [vbe_available], 0
        je .props_no_vbe

        ; Enter graphics, show the sheet, then return to the text console.
        mov eax, GUI_SCREEN_W
        mov ebx, GUI_SCREEN_H
        mov ecx, GUI_BPP
        call vbe_set_mode
        mov dword [mouse_max_x], GUI_SCREEN_W - 1
        mov dword [mouse_max_y], GUI_SCREEN_H - 1
        mov dword [mouse_scale], 1
        call gui_props_screen
        call vbe_restore_text
        call vga_init
        mov byte [vbe_restore_pending], 0
        popad
        ret
.props_no_vbe:
        mov esi, msg_props_no_vbe
        call vga_print
        popad
        ret
.props_usage:
        mov esi, msg_props_usage
        call vga_print
        popad
        ret

;---------------------------------------
; Command: chmod <octal> <filename>
; Change file permission bits
; Example: chmod 755 myprog
;---------------------------------------
cmd_chmod:
        pushad
        call skip_spaces
        cmp byte [esi], 0
        je .chmod_usage

        ; Parse octal permission value (e.g. 755 -> 0x1ED)
        xor ecx, ecx
.chmod_parse_oct:
        movzx eax, byte [esi]
        cmp al, '0'
        jb .chmod_got_perms
        cmp al, '7'
        ja .chmod_got_perms
        imul ecx, 8
        sub al, '0'
        add ecx, eax
        inc esi
        jmp .chmod_parse_oct
.chmod_got_perms:
        ; ECX = permission bits; skip space to filename
        call skip_spaces
        cmp byte [esi], 0
        je .chmod_usage

        ; Make syscall: EBX = filename, ECX = perms
        mov ebx, esi
        mov eax, SYS_CHMOD
        int 0x80
        test eax, eax
        jnz .chmod_fail

        call vga_set_success
        mov esi, .chmod_done
        call vga_print
        call vga_reset_color
        popad
        ret
.chmod_fail:
        call vga_set_error
        mov esi, .chmod_err
        call vga_print
        call vga_reset_color
        popad
        ret
.chmod_usage:
        mov esi, .chmod_usage_s
        call vga_print
        popad
        ret
.chmod_done:   db "Permissions updated.", 0x0A, 0
.chmod_err:    db "chmod: file not found.", 0x0A, 0
.chmod_usage_s: db "Usage: chmod <octal> <filename>", 0x0A
                db "  e.g. chmod 755 myprog", 0x0A, 0

;---------------------------------------
; Command: chown <uid> <filename>
; Change file owner UID
; Example: chown 1000 myfile
;---------------------------------------
cmd_chown:
        pushad
        call skip_spaces
        cmp byte [esi], 0
        je .chown_usage

        ; Parse decimal uid
        xor ecx, ecx
.chown_parse_uid:
        movzx eax, byte [esi]
        cmp al, '0'
        jb .chown_got_uid
        cmp al, '9'
        ja .chown_got_uid
        imul ecx, 10
        sub al, '0'
        add ecx, eax
        inc esi
        jmp .chown_parse_uid
.chown_got_uid:
        call skip_spaces
        cmp byte [esi], 0
        je .chown_usage

        mov ebx, esi
        mov eax, SYS_CHOWN
        int 0x80
        test eax, eax
        jnz .chown_fail

        call vga_set_success
        mov esi, .chown_done
        call vga_print
        call vga_reset_color
        popad
        ret
.chown_fail:
        call vga_set_error
        mov esi, .chown_err
        call vga_print
        call vga_reset_color
        popad
        ret
.chown_usage:
        mov esi, .chown_usage_s
        call vga_print
        popad
        ret
.chown_done:   db "Owner updated.", 0x0A, 0
.chown_err:    db "chown: file not found.", 0x0A, 0
.chown_usage_s: db "Usage: chown <uid> <filename>", 0x0A, 0

;=======================================================================
; v4.0: cmd_ps_impl - List all tasks (ps / jobs command)
;=======================================================================
cmd_ps_impl:
        pushad
        mov esi, msg_job_hdr
        call vga_print

        xor ebp, ebp            ; slot index
.ps_loop:
        cmp ebp, MAX_TASKS
        jge .ps_done

        ; Calculate TCB address
        mov eax, ebp
        imul eax, TCB_SIZE
        lea edi, [task_table + eax]

        ; Skip free slots
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .ps_next

        ; Print "  " indent
        mov al, ' '
        call vga_putchar
        call vga_putchar

        ; Print PID (decimal, right-padded to 5)
        mov eax, [edi + TCB_PID]
        call vga_print_dec
        mov al, ' '
        call vga_putchar
        call vga_putchar

        ; Print state
        push edi
        mov eax, [edi + TCB_STATE]
        cmp eax, TASK_RUNNING
        je .ps_st_running
        cmp eax, TASK_READY
        je .ps_st_ready
        cmp eax, TASK_BLOCKED
        je .ps_st_blocked
        cmp eax, TASK_STOPPED
        je .ps_st_stopped
        mov esi, msg_free
        jmp .ps_st_print
.ps_st_running:
        mov esi, msg_running
        jmp .ps_st_print
.ps_st_ready:
        mov esi, msg_ready
        jmp .ps_st_print
.ps_st_blocked:
        mov esi, msg_blocked
        jmp .ps_st_print
.ps_st_stopped:
        mov esi, msg_stopped
.ps_st_print:
        call vga_print
        pop edi

        ; Print priority
        push edi
        mov eax, [edi + TCB_PRIORITY]
        cmp eax, PRIO_HIGH
        je .ps_pr_high
        cmp eax, PRIO_NORMAL
        je .ps_pr_norm
        cmp eax, PRIO_LOW
        je .ps_pr_low
        mov esi, msg_prio_idle
        jmp .ps_pr_print
.ps_pr_high:
        mov esi, msg_prio_high
        jmp .ps_pr_print
.ps_pr_norm:
        mov esi, msg_prio_norm
        jmp .ps_pr_print
.ps_pr_low:
        mov esi, msg_prio_low
.ps_pr_print:
        call vga_print
        pop edi

        ; Print task name
        push edi
        lea esi, [edi + TCB_NAME]
        cmp byte [esi], 0
        je .ps_no_name
        call vga_print
        jmp .ps_name_done
.ps_no_name:
        mov al, '-'
        call vga_putchar
.ps_name_done:
        pop edi

        call vga_newline
.ps_next:
        inc ebp
        jmp .ps_loop
.ps_done:
        ; If no tasks, print message
        cmp dword [task_count], 0
        jne .ps_ret
        mov esi, msg_no_jobs
        call vga_print
.ps_ret:
        popad
        ret

;---------------------------------------
; parse_decimal - Parse decimal number from string at ESI
;   ESI = pointer to string (advanced past digits)
;   Returns: EAX = parsed value
;---------------------------------------
parse_decimal:
        xor eax, eax
.pd_loop:
        movzx edx, byte [esi]
        cmp dl, '0'
        jb .pd_done
        cmp dl, '9'
        ja .pd_done
        imul eax, 10
        sub dl, '0'
        movzx edx, dl
        add eax, edx
        inc esi
        jmp .pd_loop
.pd_done:
        ret


;=======================================================================
; PHASE 1 SCRIPTING BUILTIN IMPLEMENTATIONS
;=======================================================================

; Flow-control flags
SH_FLOW_NONE     equ 0
SH_FLOW_BREAK    equ 1
SH_FLOW_CONTINUE equ 2
SH_FLOW_RETURN   equ 3

;-----------------------------------------------------------------------
; cmd_test_builtin — evaluate POSIX test expression
; ESI = arguments (after 'test' or '[')
; Sets shell_last_status: 0=true, 1=false
;-----------------------------------------------------------------------
cmd_test_builtin:
        pushad
        ; Operands may be variables or positional parameters: expand them.
        mov edi, expand_buf
        call env_expand
        mov esi, expand_buf
        call skip_spaces
        cmp byte [esi], 0
        je .test_false

        cmp byte [esi], '-'
        jne .test_binary

        movzx eax, byte [esi + 1]
        cmp al, 'n'
        je .test_n
        cmp al, 'z'
        je .test_z
        cmp al, 'f'
        je .test_f
        cmp al, 'd'
        je .test_d
        cmp al, 'e'
        je .test_e
        jmp .test_false

.test_n:
        add esi, 2
        call skip_spaces
        cmp byte [esi], 0
        jne .test_true
        jmp .test_false

.test_z:
        add esi, 2
        call skip_spaces
        cmp byte [esi], 0
        je .test_true
        jmp .test_false

.test_f:
        add esi, 2
        call skip_spaces
        call .test_file_exists
        jnc .test_true
        jmp .test_false

.test_d:
        add esi, 2
        call skip_spaces
        call .test_file_exists
        jnc .test_true
        jmp .test_false

.test_e:
        add esi, 2
        call skip_spaces
        call .test_file_exists
        jnc .test_true
        jmp .test_false

.test_binary:
        mov edi, test_lhs_buf
        call .test_read_token
        call skip_spaces
        cmp byte [esi], 0
        je .test_false
        mov edi, test_op_buf
        call .test_read_token
        call skip_spaces
        mov edi, test_rhs_buf
        call .test_read_token

        ; Dispatch on operator
        push esi
        mov esi, test_op_buf
        mov edi, .op_eq
        call str_compare
        jz .test_str_eq
        mov edi, .op_ne
        call str_compare
        jz .test_str_ne
        mov edi, .op_ieq
        call str_compare
        jz .test_int_op
        mov edi, .op_ine
        call str_compare
        jz .test_int_op
        mov edi, .op_ilt
        call str_compare
        jz .test_int_op
        mov edi, .op_ile
        call str_compare
        jz .test_int_op
        mov edi, .op_igt
        call str_compare
        jz .test_int_op
        mov edi, .op_ige
        call str_compare
        jz .test_int_op
        pop esi
        jmp .test_false

.test_str_eq:
        pop esi
        mov esi, test_lhs_buf
        mov edi, test_rhs_buf
        call str_compare
        jz .test_true
        jmp .test_false

.test_str_ne:
        pop esi
        mov esi, test_lhs_buf
        mov edi, test_rhs_buf
        call str_compare
        jnz .test_true
        jmp .test_false

.test_int_op:
        pop esi
        push esi
        mov esi, test_lhs_buf
        call parse_decimal
        mov ecx, eax
        mov esi, test_rhs_buf
        call parse_decimal
        mov edx, eax
        pop esi
        ; Re-check operator
        push esi
        mov esi, test_op_buf
        mov edi, .op_ieq
        call str_compare
        jz .ti_eq
        mov edi, .op_ine
        call str_compare
        jz .ti_ne
        mov edi, .op_ilt
        call str_compare
        jz .ti_lt
        mov edi, .op_ile
        call str_compare
        jz .ti_le
        mov edi, .op_igt
        call str_compare
        jz .ti_gt
        ; -ge
        pop esi
        cmp ecx, edx
        jge .test_true
        jmp .test_false
.ti_eq:
        pop esi
        cmp ecx, edx
        je .test_true
        jmp .test_false
.ti_ne:
        pop esi
        cmp ecx, edx
        jne .test_true
        jmp .test_false
.ti_lt:
        pop esi
        cmp ecx, edx
        jl .test_true
        jmp .test_false
.ti_le:
        pop esi
        cmp ecx, edx
        jle .test_true
        jmp .test_false
.ti_gt:
        pop esi
        cmp ecx, edx
        jg .test_true
        jmp .test_false

.test_true:
        popad
        mov dword [shell_last_status], 0
        ret
.test_false:
        popad
        mov dword [shell_last_status], 1
        ret

; Read a whitespace-delimited token from ESI into EDI (null-term)
.test_read_token:
.trt_lp:
        mov al, [esi]
        cmp al, 0
        je .trt_done
        cmp al, ' '
        je .trt_done
        cmp al, 9
        je .trt_done
        cmp al, ']'
        je .trt_done
        stosb
        inc esi
        jmp .trt_lp
.trt_done:
        mov byte [edi], 0
        ret

; Check if filename at ESI exists in filesystem; CF=1 not found, CF=0 found
.test_file_exists:
        push esi
        push edi
        mov edi, test_lhs_buf
.tfe_copy:
        mov al, [esi]
        cmp al, 0
        je .tfe_end
        cmp al, ' '
        je .tfe_end
        stosb
        inc esi
        jmp .tfe_copy
.tfe_end:
        mov byte [edi], 0
        mov esi, test_lhs_buf
        call hbfs_find_file
        pop edi
        pop esi
        ret

.op_eq:  db "=",   0
.op_ne:  db "!=",  0
.op_ieq: db "-eq", 0
.op_ine: db "-ne", 0
.op_ilt: db "-lt", 0
.op_ile: db "-le", 0
.op_igt: db "-gt", 0
.op_ige: db "-ge", 0

;-----------------------------------------------------------------------
; cmd_if_builtin — if cmd; then body [elif cmd; then body] [else body] fi
; Single-line form only (interactive):
;   if test $x -eq 1; then echo yes; else echo no; fi
;-----------------------------------------------------------------------
cmd_if_builtin:
        pushad
        mov edi, if_work_buf
        call str_copy
        mov esi, if_work_buf

.if_parse_cond:
        mov edi, if_cond_buf
        call .if_extract_to_keyword
        ; EDX: 0=then 1=else 2=fi 3=elif
        cmp edx, 0
        jne .if_done

        ; Evaluate condition
        push esi
        mov esi, if_cond_buf
        mov edi, line_buffer
        call str_copy
        mov esi, line_buffer
        call shell_parse_cmd
        pop esi

        mov eax, [shell_last_status]
        push eax

.if_parse_body:
        mov edi, if_body_buf
        call .if_extract_to_keyword
        ; EDX: 0=then 1=else 2=fi 3=elif
        pop eax
        push eax

        cmp edx, 2
        je .if_exec_then_fi
        cmp edx, 1
        je .if_exec_then_else
        cmp edx, 3
        je .if_exec_then_elif
        jmp .if_done

.if_exec_then_fi:
        pop eax
        test eax, eax
        jnz .if_done
        mov esi, if_body_buf
        call .if_run_segment
        jmp .if_done

.if_exec_then_else:
        pop eax
        push eax
        test eax, eax
        jnz .if_try_else
        push esi
        mov esi, if_body_buf
        call .if_run_segment
        pop esi
.if_skip_to_fi:
        mov edi, if_body_buf
        call .if_extract_to_keyword
        cmp edx, 2
        jne .if_skip_to_fi
        pop eax
        jmp .if_done

.if_try_else:
        pop eax
        mov edi, if_body_buf
        call .if_extract_to_keyword
        ; The extracted text is the else body whether it ended at 'fi' or not.
        mov esi, if_body_buf
        call .if_run_segment
        jmp .if_done

.if_exec_then_elif:
        pop eax
        test eax, eax
        jnz .if_elif_false
        push esi
        mov esi, if_body_buf
        call .if_run_segment
        pop esi
        jmp .if_skip_to_fi
.if_elif_false:
        xor eax, eax
        push eax
        jmp .if_parse_cond

.if_done:
        popad
        ret

; Extract from ESI to keyword into EDI buffer. EDX = 0/1/2/3 (then/else/fi/elif)
.if_extract_to_keyword:
        push eax
        push ecx
.iek_loop:
        mov al, [esi]
        test al, al
        jz .iek_eof
        cmp al, ';'
        je .iek_semi
        cmp al, 0x0A
        je .iek_semi
        ; Check keyword match
        push esi
        push edi
        mov edi, .kw_then
        call str_starts_with
        jc .iek_kw_then
        pop edi
        pop esi
        push esi
        push edi
        mov edi, .kw_else
        call str_starts_with
        jc .iek_kw_else
        pop edi
        pop esi
        push esi
        push edi
        mov edi, .kw_fi
        call str_starts_with
        jc .iek_kw_fi
        pop edi
        pop esi
        push esi
        push edi
        mov edi, .kw_elif
        call str_starts_with
        jc .iek_kw_elif
        pop edi
        pop esi
        mov al, [esi]           ; the keyword probes clobber AL
        stosb
        inc esi
        jmp .iek_loop
.iek_semi:
        inc esi
        call skip_spaces
        push esi
        push edi
        mov edi, .kw_then
        call str_starts_with
        jc .iek_kw_then
        pop edi
        pop esi
        push esi
        push edi
        mov edi, .kw_else
        call str_starts_with
        jc .iek_kw_else
        pop edi
        pop esi
        push esi
        push edi
        mov edi, .kw_fi
        call str_starts_with
        jc .iek_kw_fi
        pop edi
        pop esi
        push esi
        push edi
        mov edi, .kw_elif
        call str_starts_with
        jc .iek_kw_elif
        pop edi
        pop esi
        mov al, ';'
        stosb
        jmp .iek_loop

.iek_kw_then:
        pop edi
        pop esi
        mov byte [edi], 0
        add esi, 4
        call skip_spaces
        mov edx, 0
        pop ecx
        pop eax
        ret

.iek_kw_else:
        pop edi
        pop esi
        mov byte [edi], 0
        add esi, 4
        call skip_spaces
        mov edx, 1
        pop ecx
        pop eax
        ret

.iek_kw_fi:
        pop edi
        pop esi
        mov byte [edi], 0
        add esi, 2
        call skip_spaces
        mov edx, 2
        pop ecx
        pop eax
        ret

.iek_kw_elif:
        pop edi
        pop esi
        mov byte [edi], 0
        add esi, 4
        call skip_spaces
        mov edx, 3
        pop ecx
        pop eax
        ret

.iek_eof:
        mov byte [edi], 0
        mov edx, 2
        pop ecx
        pop eax
        ret

; Run semicolon-separated commands in body string at ESI
.if_run_segment:
        push eax
        push esi
        push edi
.irs_loop:
        call skip_spaces
        cmp byte [esi], 0
        je .irs_done
        mov edi, if_cmd_buf
.irs_cmd:
        mov al, [esi]
        cmp al, 0
        je .irs_exec
        cmp al, ';'
        je .irs_exec_semi
        stosb
        inc esi
        jmp .irs_cmd
.irs_exec_semi:
        inc esi
.irs_exec:
        mov byte [edi], 0
        push esi
        mov esi, if_cmd_buf
        call skip_spaces
        cmp byte [esi], 0
        pop esi
        je .irs_loop
        push esi
        mov esi, if_cmd_buf
        mov edi, line_buffer
        call str_copy
        mov esi, line_buffer
        call shell_parse_cmd
        pop esi
        cmp byte [shell_exit_flag], 0
        jne .irs_done
        cmp byte [sh_flow_flag], SH_FLOW_NONE
        jne .irs_done
        jmp .irs_loop
.irs_done:
        pop edi
        pop esi
        pop eax
        ret

.kw_then: db "then", 0
.kw_else: db "else", 0
.kw_fi:   db "fi",   0
.kw_elif: db "elif", 0

;-----------------------------------------------------------------------
; cmd_while_builtin — while cond; do body; done
;-----------------------------------------------------------------------
cmd_while_builtin:
        pushad
        mov edi, while_work_buf
        call str_copy
        mov esi, while_work_buf

.wh_top:
        push esi
        mov edi, while_cond_buf
        call .wh_extract_to_do
        mov eax, esi
        pop esi
        mov esi, eax

        push esi
        mov esi, while_cond_buf
        mov edi, line_buffer
        call str_copy
        mov esi, line_buffer
        call shell_parse_cmd
        pop esi
        cmp dword [shell_last_status], 0
        jne .wh_done

        push esi
        mov edi, while_body_buf
        call .wh_extract_to_done
        pop esi

        push esi
        mov esi, while_body_buf
        call cmd_if_builtin.if_run_segment
        pop esi

        cmp byte [sh_flow_flag], SH_FLOW_BREAK
        je .wh_break
        cmp byte [sh_flow_flag], SH_FLOW_CONTINUE
        je .wh_continue
        cmp byte [sh_flow_flag], SH_FLOW_RETURN
        je .wh_done

        ; Reset cond pointer and re-check
        mov esi, while_work_buf
        jmp .wh_top

.wh_continue:
        mov byte [sh_flow_flag], SH_FLOW_NONE
        mov esi, while_work_buf
        jmp .wh_top

.wh_break:
        mov byte [sh_flow_flag], SH_FLOW_NONE

.wh_done:
        popad
        ret

.wh_extract_to_do:
        push eax
.wetd_lp:
        mov al, [esi]
        test al, al
        jz .wetd_done
        cmp al, ';'
        je .wetd_semi
        stosb
        inc esi
        jmp .wetd_lp
.wetd_semi:
        inc esi
        call skip_spaces
        push esi
        push edi
        mov edi, .wh_kw_do
        call str_starts_with
        jnc .wetd_no_do
        ; Keep the ESI that str_starts_with advanced past "do".
        pop edi
        add esp, 4
        call skip_spaces
        jmp .wetd_done
.wetd_no_do:
        pop edi
        pop esi
        mov al, ';'
        stosb
        jmp .wetd_lp
.wetd_done:
        mov byte [edi], 0
        pop eax
        ret

.wh_extract_to_done:
        push eax
.wetdn_lp:
        mov al, [esi]
        test al, al
        jz .wetdn_done
        push esi
        push edi
        mov edi, .wh_kw_done
        call str_starts_with
        jnc .wetdn_no_done
        pop edi
        pop esi
        add esi, 4
        call skip_spaces
        jmp .wetdn_done
.wetdn_no_done:
        pop edi
        pop esi
        mov al, [esi]           ; the keyword probe clobbers AL
        stosb
        inc esi
        jmp .wetdn_lp
.wetdn_done:
        mov byte [edi], 0
        pop eax
        ret

.wh_kw_do:   db "do",   0
.wh_kw_done: db "done", 0

;-----------------------------------------------------------------------
; cmd_for_builtin — for VAR in word ...; do body; done
;-----------------------------------------------------------------------
cmd_for_builtin:
        pushad
        mov edi, for_work_buf
        call str_copy
        mov esi, for_work_buf

        call skip_spaces
        mov edi, for_var_buf
.for_var:
        mov al, [esi]
        cmp al, ' '
        je .for_var_done
        cmp al, 0
        je .for_var_done
        stosb
        inc esi
        jmp .for_var
.for_var_done:
        mov byte [edi], 0
        call skip_spaces

        mov edi, .for_kw_in
        call str_starts_with
        jnc .for_done

        call skip_spaces
        mov edi, for_list_buf
.for_list:
        mov al, [esi]
        cmp al, 0
        je .for_list_done
        cmp al, ';'
        je .for_list_done
        stosb
        inc esi
        jmp .for_list
.for_list_done:
        mov byte [edi], 0
        push eax
        push esi
        mov esi, for_list_buf
        mov edi, expand_buf
        call env_expand
        mov esi, expand_buf
        mov edi, for_list_buf
        call str_copy
        pop esi
        pop eax
        cmp al, ';'
        jne .for_find_do
        inc esi
.for_find_do:
        call skip_spaces
        mov edi, .for_kw_do
        call str_starts_with
        jnc .for_done
        call skip_spaces

        mov edi, for_body_buf
        call cmd_while_builtin.wh_extract_to_done

        mov ebp, for_list_buf

.for_next_word:
        ; Skip spaces in word list
.for_skip_sp:
        cmp byte [ebp], ' '
        jne .for_skip_sp_done
        inc ebp
        jmp .for_skip_sp
.for_skip_sp_done:
        cmp byte [ebp], 0
        je .for_done

        mov edi, for_iter_buf
.for_word:
        mov al, [ebp]
        cmp al, 0
        je .for_word_done
        cmp al, ' '
        je .for_word_done
        stosb
        inc ebp
        jmp .for_word
.for_word_done:
        mov byte [edi], 0

        push ebp
        mov esi, for_var_buf
        mov edi, for_iter_buf
        call env_set_kv

        mov esi, for_body_buf
        call cmd_if_builtin.if_run_segment
        pop ebp

        cmp byte [sh_flow_flag], SH_FLOW_BREAK
        je .for_break
        cmp byte [sh_flow_flag], SH_FLOW_CONTINUE
        je .for_continue
        cmp byte [sh_flow_flag], SH_FLOW_RETURN
        je .for_done
        jmp .for_next_word

.for_continue:
        mov byte [sh_flow_flag], SH_FLOW_NONE
        jmp .for_next_word

.for_break:
        mov byte [sh_flow_flag], SH_FLOW_NONE

.for_done:
        popad
        ret

.for_kw_in: db "in", 0
.for_kw_do: db "do", 0

;-----------------------------------------------------------------------
; cmd_case_builtin — case WORD in pat) body;; ... esac
;-----------------------------------------------------------------------
cmd_case_builtin:
        pushad
        call skip_spaces
        mov edi, case_word_buf
.ccase_word:
        mov al, [esi]
        cmp al, ' '
        je .ccase_word_done
        cmp al, 0
        je .ccase_word_done
        stosb
        inc esi
        jmp .ccase_word
.ccase_word_done:
        mov byte [edi], 0
        ; Expand the matched word only: the arms run later.
        push esi
        mov esi, case_word_buf
        mov edi, expand_buf
        call env_expand
        mov esi, expand_buf
        mov edi, case_word_buf
        call str_copy
        pop esi
        call skip_spaces

        mov edi, .case_kw_in
        call str_starts_with
        jnc .ccase_done
        call skip_spaces

.ccase_next_pat:
        call skip_spaces
        cmp byte [esi], 0
        je .ccase_done
        push esi
        push edi
        mov edi, .case_kw_esac
        call str_starts_with
        jnc .ccase_not_esac
        pop edi
        pop esi
        add esi, 4
        jmp .ccase_done
.ccase_not_esac:
        pop edi
        pop esi

        mov edi, case_pat_buf
.ccase_pat:
        mov al, [esi]
        cmp al, 0
        je .ccase_done
        cmp al, ')'
        je .ccase_pat_done
        stosb
        inc esi
        jmp .ccase_pat
.ccase_pat_done:
        mov byte [edi], 0
        inc esi
        call skip_spaces

        mov edi, case_body_buf
.ccase_body:
        cmp byte [esi], 0
        je .ccase_match
        cmp byte [esi], ';'
        jne .ccase_body_char
        cmp byte [esi + 1], ';'
        je .ccase_body_end
.ccase_body_char:
        mov al, [esi]
        stosb
        inc esi
        jmp .ccase_body
.ccase_body_end:
        add esi, 2
        call skip_spaces
.ccase_match:
        mov byte [edi], 0

        push esi
        mov esi, case_pat_buf
        mov edi, case_word_buf
        call wildcard_match
        pop esi
        jnc .ccase_next_pat

        mov esi, case_body_buf
        call cmd_if_builtin.if_run_segment
        jmp .ccase_done

.ccase_done:
        popad
        ret

.case_kw_in:   db "in",   0
.case_kw_esac: db "esac", 0

;-----------------------------------------------------------------------
; cmd_func_define — define a shell function
; 'function NAME() { body }' or 'function NAME { body }'
; ESI points to rest of line after 'function '
;-----------------------------------------------------------------------
cmd_func_define:
        pushad
        call skip_spaces

        mov edi, func_def_name
.cfd_name:
        mov al, [esi]
        cmp al, '('
        je .cfd_got_name
        cmp al, ' '
        je .cfd_got_name
        cmp al, 0
        je .cfd_done
        stosb
        inc esi
        jmp .cfd_name
.cfd_got_name:
        mov byte [edi], 0

.cfd_to_brace:
        mov al, [esi]
        cmp al, '{'
        je .cfd_got_brace
        cmp al, 0
        je .cfd_done
        inc esi
        jmp .cfd_to_brace
.cfd_got_brace:
        inc esi
        call skip_spaces

        mov edi, func_def_body
.cfd_body:
        mov al, [esi]
        cmp al, '}'
        je .cfd_body_done
        cmp al, 0
        je .cfd_body_done
        stosb
        inc esi
        jmp .cfd_body
.cfd_body_done:
        mov byte [edi], 0

        ; Find free/matching slot in function table
        mov ecx, SHELL_FUNC_MAX
        mov edi, shell_func_table
.cfd_find_slot:
        cmp byte [edi], 0
        je .cfd_store
        push esi
        push edi
        mov esi, func_def_name
        call str_compare
        pop edi
        pop esi
        jz .cfd_store
        add edi, SHELL_FUNC_ENTRY_SIZE
        dec ecx
        jnz .cfd_find_slot
        jmp .cfd_done

.cfd_store:
        push edi
        mov esi, func_def_name
        mov ecx, SHELL_FUNC_NAME_LEN - 1
.cfd_cpname:
        lodsb
        stosb
        test al, al
        jz .cfd_cpname_done
        dec ecx
        jnz .cfd_cpname
.cfd_cpname_done:
        mov byte [edi], 0
        pop edi
        add edi, SHELL_FUNC_NAME_LEN

        mov esi, func_def_body
        mov ecx, SHELL_FUNC_BODY_LEN - 1
.cfd_cpbody:
        lodsb
        stosb
        test al, al
        jz .cfd_done
        dec ecx
        jnz .cfd_cpbody
        mov byte [edi], 0

.cfd_done:
        popad
        ret

;-----------------------------------------------------------------------
; shell_func_call — look up first word of line_buffer as a function name
; CF=0 if found and executed, CF=1 if not found
;-----------------------------------------------------------------------
ARG_FRAME_SIZE equ (256 + 64 + 4)

;-----------------------------------------------------------------------
; shell_save_args - remember the current positional state (four levels)
;-----------------------------------------------------------------------
shell_save_args:
        pushad
        mov eax, [arg_save_depth]
        cmp eax, 4
        jge .ssa_full
        imul eax, ARG_FRAME_SIZE
        lea edi, [arg_save_buf + eax]
        mov esi, func_arg_buf
        mov ecx, 256
        rep movsb
        mov esi, func_name_buf
        mov ecx, 64
        rep movsb
        mov esi, func_argc
        mov ecx, 4
        rep movsb
        inc dword [arg_save_depth]
.ssa_full:
        popad
        ret

;-----------------------------------------------------------------------
; shell_restore_args - undo shell_save_args
;-----------------------------------------------------------------------
shell_restore_args:
        pushad
        mov eax, [arg_save_depth]
        test eax, eax
        jz .sra_none
        dec eax
        mov [arg_save_depth], eax
        imul eax, ARG_FRAME_SIZE
        lea esi, [arg_save_buf + eax]
        mov edi, func_arg_buf
        mov ecx, 256
        rep movsb
        mov edi, func_name_buf
        mov ecx, 64
        rep movsb
        mov edi, func_argc
        mov ecx, 4
        rep movsb
.sra_none:
        popad
        ret

;-----------------------------------------------------------------------
; shell_count_args - recount func_argc from func_arg_buf
;-----------------------------------------------------------------------
shell_count_args:
        push eax
        push esi
        mov dword [func_argc], 0
        mov esi, func_arg_buf
.sca_loop:
        mov al, [esi]
        test al, al
        jz .sca_done
        cmp al, ' '
        je .sca_skip
        inc dword [func_argc]
.sca_word:
        mov al, [esi]
        test al, al
        jz .sca_done
        cmp al, ' '
        je .sca_skip
        inc esi
        jmp .sca_word
.sca_skip:
        inc esi
        jmp .sca_loop
.sca_done:
        pop esi
        pop eax
        ret

;-----------------------------------------------------------------------
; shell_bind_args - bind $0..$9, $# and $* for a function call
;   ESI = argument text after the function name (spaces allowed)
;       func_call_name holds the name being called
;-----------------------------------------------------------------------
shell_bind_args:
        push eax
        push ecx
        push esi
        push edi
        ; $0
        mov esi, func_call_name
        mov edi, func_name_buf
        mov ecx, 63
.sba_name:
        mov al, [esi]
        test al, al
        jz .sba_name_done
        stosb
        inc esi
        dec ecx
        jnz .sba_name
.sba_name_done:
        mov byte [edi], 0

        ; $1..$n
        pop edi
        pop esi
        push esi
        push edi
        call skip_spaces
        mov edi, func_arg_buf
        mov ecx, 255
.sba_copy:
        lodsb
        stosb
        test al, al
        jz .sba_copied
        dec ecx
        jnz .sba_copy
        mov byte [edi], 0
.sba_copied:
        call shell_count_args
.sba_done:
        pop edi
        pop esi
        pop ecx
        pop eax
        ret

shell_func_call:
        pushad
        mov esi, line_buffer
        call skip_spaces
        mov edi, func_call_name
.sfc_name:
        mov al, [esi]
        cmp al, 0
        je .sfc_name_done
        cmp al, ' '
        je .sfc_name_done
        stosb
        inc esi
        jmp .sfc_name
.sfc_name_done:
        mov byte [edi], 0
        cmp byte [func_call_name], 0
        je .sfc_notfound

        mov ecx, SHELL_FUNC_MAX
        mov edi, shell_func_table
.sfc_search:
        cmp byte [edi], 0
        je .sfc_next
        push esi
        push edi
        push ecx
        mov esi, func_call_name
        call str_compare
        pop ecx
        pop edi
        pop esi
        jz .sfc_found
.sfc_next:
        add edi, SHELL_FUNC_ENTRY_SIZE
        dec ecx
        jnz .sfc_search

.sfc_notfound:
        popad
        stc
        ret

.sfc_found:
        add edi, SHELL_FUNC_NAME_LEN
        push edi
        call shell_save_args
        call shell_bind_args
        mov esi, edi
        call cmd_if_builtin.if_run_segment
        call shell_restore_args
        pop edi
        popad
        clc
        ret

;-----------------------------------------------------------------------
; env_set_kv — set environment variable NAME=VALUE
; ESI = name, EDI = value
;-----------------------------------------------------------------------
env_set_kv:
        pushad
        mov ebx, env_kv_buf
        push edi
.eskv_name:
        mov al, [esi]
        test al, al
        jz .eskv_eq
        mov [ebx], al
        inc esi
        inc ebx
        jmp .eskv_name
.eskv_eq:
        mov byte [ebx], '='
        inc ebx
        pop esi
.eskv_val:
        mov al, [esi]
        mov [ebx], al
        inc esi
        inc ebx
        test al, al
        jnz .eskv_val
        mov esi, env_kv_buf
        call env_set_str
        popad
        ret

;=======================================================================
; COMMAND DISCOVERY
;
; cmd_table (kernel/cmdtable.inc) is the single list of built-ins: `help`,
; tab completion and `which` all read it, so they cannot drift apart.
;=======================================================================

HELP_NAME_COL equ 14

;-----------------------------------------------------------------------
; cmd_lookup_exact - ESI = command name. Out: EAX = table entry, or 0.
;-----------------------------------------------------------------------
cmd_lookup_exact:
        push ebx
        push esi
        push edi
        mov ebx, cmd_table
.cle_loop:
        mov eax, [ebx]
        test eax, eax
        jz .cle_none
        mov edi, eax
        call str_compare
        jz .cle_found
        add ebx, CMD_ENTRY_SIZE
        jmp .cle_loop
.cle_none:
        xor eax, eax
        jmp .cle_ret
.cle_found:
        mov eax, ebx
.cle_ret:
        pop edi
        pop esi
        pop ebx
        ret

;-----------------------------------------------------------------------
; help_command - ESI = argument after "help"
;   (empty)        grouped listing, one line per command
;   -a | all       every name on its own line
;   NAME           usage for NAME, else where NAME lives on PATH
;-----------------------------------------------------------------------
help_command:
        pushad
        mov edi, help_arg_buf
        mov ecx, 63
        call copy_word_n
        cmp byte [help_arg_buf], 0
        je .hc_all

        mov esi, help_arg_buf
        mov edi, help_all_word
        call str_compare
        jz .hc_flat
        cmp byte [help_arg_buf], '-'
        jne .hc_one
        cmp byte [help_arg_buf + 1], 'a'
        je .hc_flat
.hc_one:
        mov esi, help_arg_buf
        call cmd_lookup_exact
        test eax, eax
        jz .hc_unknown
        call help_print_one
        popad
        ret
.hc_all:
        call help_print_all
        popad
        ret
.hc_flat:
        call help_print_flat
        popad
        ret
.hc_unknown:
        mov esi, help_arg_buf
        call help_print_unknown
        popad
        ret

help_command_usage:
        pushad
        mov esi, msg_help_usage
        call vga_print
        popad
        ret

;-----------------------------------------------------------------------
; help_print_one - EAX = table entry. Prints the name and its detail block.
;-----------------------------------------------------------------------
help_print_one:
        pushad
        mov ebx, eax
        call vga_set_info
        mov esi, [ebx]
        call vga_print
        call vga_reset_color
        mov al, 0x0A
        call vga_putchar
        mov esi, [ebx + 8]
        call vga_print
        mov al, 0x0A
        call vga_putchar
        popad
        ret

;-----------------------------------------------------------------------
; help_print_all - grouped listing: category header, then name + summary.
;-----------------------------------------------------------------------
help_print_all:
        pushad
        call vga_set_info
        mov esi, help_title
        call vga_print
        call vga_reset_color
        mov ebx, cmd_table
        mov ebp, -1
.hpa_loop:
        mov eax, [ebx]
        test eax, eax
        jz .hpa_done
        movzx edx, byte [ebx + 12]
        cmp edx, ebp
        je .hpa_entry
        mov ebp, edx
        mov al, 0x0A
        call vga_putchar
        call vga_set_info
        mov esi, [cmd_category_names + edx*4]
        call vga_print
        call vga_reset_color
        mov al, 0x0A
        call vga_putchar
.hpa_entry:
        mov al, ' '
        call vga_putchar
        call vga_putchar
        mov esi, [ebx]
        call help_print_name
        mov esi, [ebx + 4]
        call vga_print
        mov al, 0x0A
        call vga_putchar
        add ebx, CMD_ENTRY_SIZE
        jmp .hpa_loop
.hpa_done:
        mov al, 0x0A
        call vga_putchar
        call vga_set_dim
        mov esi, msg_help_hint
        call vga_print
        call vga_reset_color
        popad
        ret

;-----------------------------------------------------------------------
; help_print_flat - every built-in name, one per line.
;-----------------------------------------------------------------------
help_print_flat:
        pushad
        mov ebx, cmd_table
.hpf_loop:
        mov eax, [ebx]
        test eax, eax
        jz .hpf_done
        mov esi, eax
        call vga_print
        mov al, 0x0A
        call vga_putchar
        add ebx, CMD_ENTRY_SIZE
        jmp .hpf_loop
.hpf_done:
        popad
        ret

;-----------------------------------------------------------------------
; help_print_name - print ESI padded to HELP_NAME_COL columns.
;-----------------------------------------------------------------------
help_print_name:
        pushad
        xor ebx, ebx
.hpn_loop:
        mov al, [esi]
        test al, al
        jz .hpn_pad
        call vga_putchar
        inc esi
        inc ebx
        jmp .hpn_loop
.hpn_pad:
        cmp ebx, HELP_NAME_COL
        jge .hpn_done
        mov al, ' '
        call vga_putchar
        inc ebx
        jmp .hpn_pad
.hpn_done:
        popad
        ret

;-----------------------------------------------------------------------
; help_print_unknown - ESI = name that is not a built-in. Says so, suggests
; a near match, then reports where the name lives on PATH (if anywhere).
;-----------------------------------------------------------------------
help_print_unknown:
        pushad
        call vga_set_warn
        mov esi, msg_help_unknown_pre
        call vga_print
        mov esi, help_arg_buf
        call vga_print
        mov esi, msg_help_unknown_post
        call vga_print
        call vga_reset_color
        mov esi, help_arg_buf
        call shell_suggest
        mov esi, help_arg_buf
        call cmd_which
        popad
        ret

;-----------------------------------------------------------------------
; shell_suggest - ESI = a word the shell did not recognise.
;
; Prints "  Did you mean 'X'?" when a close built-in exists, and prints
; nothing otherwise. Two cheap passes rather than a full edit distance:
;   1. the longest built-in name that prefixes the word (dirr -> dir);
;   2. a name with the same first letter and the same length (grpe -> grep).
;-----------------------------------------------------------------------
shell_suggest:
        pushad
        mov [.ss_word], esi
        xor ebp, ebp                    ; best prefix length
        xor ecx, ecx                    ; best entry
        mov ebx, cmd_table
.ss_p1:
        mov eax, [ebx]
        test eax, eax
        jz .ss_p1_done
        mov esi, [.ss_word]
        mov edi, eax
.ss_p1_cmp:
        mov dl, [edi]
        test dl, dl
        jz .ss_p1_match
        cmp dl, [esi]
        jne .ss_p1_next
        inc esi
        inc edi
        jmp .ss_p1_cmp
.ss_p1_match:
        mov esi, [ebx]
        xor edx, edx
.ss_p1_len:
        cmp byte [esi + edx], 0
        je .ss_p1_len_done
        inc edx
        jmp .ss_p1_len
.ss_p1_len_done:
        cmp edx, 2
        jb .ss_p1_next
        cmp edx, ebp
        jbe .ss_p1_next
        mov ebp, edx
        mov ecx, ebx
.ss_p1_next:
        add ebx, CMD_ENTRY_SIZE
        jmp .ss_p1
.ss_p1_done:
        test ecx, ecx
        jnz .ss_print

        ; Pass 2: same first letter, same length.
        mov esi, [.ss_word]
        xor ebp, ebp
.ss_wlen:
        cmp byte [esi + ebp], 0
        je .ss_wlen_done
        inc ebp
        jmp .ss_wlen
.ss_wlen_done:
        cmp ebp, 2
        jb .ss_none
        mov ebx, cmd_table
.ss_p2:
        mov eax, [ebx]
        test eax, eax
        jz .ss_none
        mov esi, [.ss_word]
        mov dl, [esi]
        cmp dl, [eax]
        jne .ss_p2_next
        xor edx, edx
.ss_p2_len:
        cmp byte [eax + edx], 0
        je .ss_p2_len_done
        inc edx
        jmp .ss_p2_len
.ss_p2_len_done:
        cmp edx, ebp
        jne .ss_p2_next
        mov ecx, ebx
        jmp .ss_print
.ss_p2_next:
        add ebx, CMD_ENTRY_SIZE
        jmp .ss_p2

.ss_print:
        call vga_set_info
        mov esi, msg_did_you_mean
        call vga_print
        mov esi, [ecx]
        call vga_print
        mov esi, msg_quote_end
        call vga_print
        call vga_reset_color
.ss_none:
        popad
        ret
.ss_word: dd 0

;=======================================================================
; printf, read, exit, shift
;=======================================================================

;-----------------------------------------------------------------------
; printf - print a formatted string
;   printf FORMAT [ARG...]      or      printf "FORMAT WITH SPACES" [ARG...]
;   Conversions: %s %d %u %x %c %%    Escapes: \n \t \\ \r
;
; The argument text is variable-expanded first, so printf "%s\n" "$1"
; works in a function and $? is available too. A leading double quote
; delimits a format that contains spaces; the shell has no general quote
; handling, so this is the one place it matters.
;-----------------------------------------------------------------------
cmd_printf:
        pushad
        mov edi, printf_buf
        call env_expand
        mov esi, printf_buf

        cmp byte [esi], '"'
        jne .pf_word_fmt
        ; Quoted format: everything up to the closing quote.
        inc esi
        mov edi, printf_fmt
.pf_qcopy:
        mov al, [esi]
        test al, al
        jz .pf_qdone
        cmp al, '"'
        je .pf_qend
        stosb
        inc esi
        jmp .pf_qcopy
.pf_qend:
        inc esi
.pf_qdone:
        mov byte [edi], 0
        jmp .pf_have_fmt
.pf_word_fmt:
        ; One word is the format; the rest are arguments.
        mov edi, printf_fmt
.pf_wcopy:
        mov al, [esi]
        test al, al
        jz .pf_wdone
        cmp al, ' '
        je .pf_wend
        stosb
        inc esi
        jmp .pf_wcopy
.pf_wend:
        mov byte [edi], 0
        inc esi
        jmp .pf_have_fmt
.pf_wdone:
        mov byte [edi], 0

.pf_have_fmt:
        mov edi, printf_args
.pf_acopy:
        mov al, [esi]
        mov [edi], al
        test al, al
        jz .pf_args_done
        inc esi
        inc edi
        jmp .pf_acopy
.pf_args_done:
        mov dword [printf_argp], printf_args
        mov ebx, printf_fmt             ; EBX walks the format, ESI the args
.pf_loop:
        mov al, [ebx]
        test al, al
        jz .pf_done
        inc ebx
        cmp al, 0x5C
        je .pf_escape
        cmp al, '%'
        jne .pf_literal
        mov al, [ebx]
        test al, al
        jz .pf_done
        inc ebx
        cmp al, '%'
        je .pf_literal
        cmp al, 's'
        je .pf_string
        cmp al, 'd'
        je .pf_decimal
        cmp al, 'u'
        je .pf_decimal
        cmp al, 'x'
        je .pf_hex
        cmp al, 'c'
        je .pf_char
        push eax
        mov al, '%'
        call vga_putchar
        pop eax
        call vga_putchar
        jmp .pf_loop
.pf_literal:
        call vga_putchar
        jmp .pf_loop
.pf_escape:
        mov al, [ebx]
        test al, al
        jz .pf_done
        inc ebx
        cmp al, 'n'
        jne .pf_esc_t
        mov al, 0x0A
        jmp .pf_literal
.pf_esc_t:
        cmp al, 't'
        jne .pf_esc_r
        mov al, 9
        jmp .pf_literal
.pf_esc_r:
        cmp al, 'r'
        jne .pf_literal
        mov al, 0x0D
        jmp .pf_literal

.pf_string:
        call printf_next_arg
        jz .pf_loop
.pf_str_cp:
        mov al, [esi]
        test al, al
        jz .pf_str_end
        cmp al, ' '
        je .pf_str_end
        call vga_putchar
        inc esi
        jmp .pf_str_cp
.pf_str_end:
        mov [printf_argp], esi
        jmp .pf_loop

.pf_decimal:
        call printf_next_arg
        jz .pf_loop
        call parse_decimal
        mov [printf_argp], esi
        call vga_print_dec
        jmp .pf_loop

.pf_hex:
        call printf_next_arg
        jz .pf_loop
        call parse_decimal
        mov [printf_argp], esi
        call printf_hex
        jmp .pf_loop

.pf_char:
        call printf_next_arg
        jz .pf_loop
        mov al, [esi]
        test al, al
        jz .pf_loop
        cmp al, ' '
        je .pf_char_adv
        call vga_putchar
.pf_char_adv:
        inc esi
        mov [printf_argp], esi
        jmp .pf_loop
.pf_done:
        popad
        ret

; Move to the next argument. Out: ESI = argument start, ZF set when there is
; none (the cursor then points at the terminating NUL).
printf_next_arg:
        mov esi, [printf_argp]
.pna_skip:
        cmp byte [esi], ' '
        jne .pna_check
        inc esi
        jmp .pna_skip
.pna_check:
        mov [printf_argp], esi
        cmp byte [esi], 0
        ret

;-----------------------------------------------------------------------
; printf_hex - print EAX in hex without leading zeros
;-----------------------------------------------------------------------
printf_hex:
        pushad
        mov ebx, eax
        test ebx, ebx
        jnz .ph_find
        mov al, '0'
        call vga_putchar
        jmp .ph_done
.ph_find:
        mov ecx, 8
.ph_skip:
        mov eax, ebx
        push ecx
        dec ecx
        shl ecx, 2
        shr eax, cl
        pop ecx
        and eax, 0x0F
        jnz .ph_print
        dec ecx
        jnz .ph_skip
.ph_print:
        mov eax, ebx
        push ecx
        dec ecx
        shl ecx, 2
        shr eax, cl
        pop ecx
        and eax, 0x0F
        cmp al, 10
        jb .ph_digit
        add al, 'A' - 10
        jmp .ph_put
.ph_digit:
        add al, '0'
.ph_put:
        call vga_putchar
        loop .ph_print
.ph_done:
        popad
        ret

;-----------------------------------------------------------------------
; read - read one line from the keyboard into an environment variable
;   read [VAR]        (VAR defaults to REPLY)
;
; Keyboard input only: piped standard input remains the business of
; programs, which receive it through SYS_STDIN_READ.
;-----------------------------------------------------------------------
cmd_read:
        pushad
        call skip_spaces
        mov edi, read_name_buf
        mov ecx, 63
        call copy_word_n
        cmp byte [read_name_buf], 0
        jne .rd_have_name
        mov esi, read_default_name
        mov edi, read_name_buf
.rd_name_cp:
        mov al, [esi]
        mov [edi], al
        test al, al
        jz .rd_have_name
        inc esi
        inc edi
        jmp .rd_name_cp
.rd_have_name:
        ; Read with a small line editor (backspace and Ctrl+C).
        mov edi, read_buf
        xor ecx, ecx
.rd_key:
        call kb_getchar
        cmp al, 0x0D
        je .rd_end
        cmp al, 0x0A
        je .rd_end
        cmp al, 0x08
        je .rd_back
        cmp al, 0x7F
        je .rd_back
        cmp al, CTRL_C_CODE
        je .rd_abort
        cmp ecx, 254
        jge .rd_key
        stosb
        inc ecx
        call vga_putchar
        jmp .rd_key
.rd_back:
        test ecx, ecx
        jz .rd_key
        dec ecx
        dec edi
        mov al, 0x08
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov al, 0x08
        call vga_putchar
        jmp .rd_key
.rd_end:
        mov byte [edi], 0
        mov al, 0x0A
        call vga_putchar
        mov esi, read_name_buf
        mov edi, read_buf
        call env_set_kv
        mov dword [shell_last_status], 0
        popad
        ret
.rd_abort:
        mov al, 0x0A
        call vga_putchar
        mov dword [shell_last_status], 1
        popad
        ret

;-----------------------------------------------------------------------
; exit - leave the current script or function
;   exit [STATUS]
; At the prompt there is nothing to leave, so the shell just reports how
; to shut the system down.
;-----------------------------------------------------------------------
cmd_exit:
        pushad
        call skip_spaces
        mov eax, [shell_last_status]
        cmp byte [esi], 0
        je .ex_store
        call parse_decimal
.ex_store:
        mov [shell_last_status], eax
        mov byte [shell_exit_flag], 1
        popad
        ret

;-----------------------------------------------------------------------
; shift - drop the first N positional parameters (default 1)
;   shift [N]
;-----------------------------------------------------------------------
cmd_shift:
        pushad
        call skip_spaces
        mov eax, 1
        cmp byte [esi], 0
        je .sh_have
        call parse_decimal
        cmp eax, 0
        jne .sh_have
        mov eax, 1
.sh_have:
        mov ecx, eax
        mov esi, func_arg_buf
.sh_one:
        test ecx, ecx
        jz .sh_trim
.sh_sp:
        cmp byte [esi], ' '
        jne .sh_word
        inc esi
        jmp .sh_sp
.sh_word:
        cmp byte [esi], 0
        je .sh_trim
        inc esi
        cmp byte [esi], ' '
        jne .sh_word
        dec ecx
        jmp .sh_one
.sh_trim:
        cmp byte [esi], ' '
        jne .sh_store
        inc esi
        jmp .sh_trim
.sh_store:
        mov edi, func_arg_buf
.sh_cp:
        mov al, [esi]
        mov [edi], al
        test al, al
        jz .sh_fin
        inc esi
        inc edi
        jmp .sh_cp
.sh_fin:
        call shell_count_args
        popad
        ret

;---------------------------------------
; Command: smpstress - mixed load on every processor
;
; The wave's exit test in compressed form: queue allocator work for every
; application processor, run a user program beside it on this one, and report
; what each processor actually did. A machine that survives this for a minute
; is the same machine that has to survive a day.
;---------------------------------------
cmd_smpstress:
        pushad
        ; Parse the argument first: every print below clobbers ESI, which is
        ; where the rest of the command line lives.
        call parse_decimal
        test eax, eax
        jz .sst_default
        jmp .sst_have
.sst_default:
        mov eax, 32
.sst_have:
        mov [.sst_jobs], eax

        mov esi, msg_smpstress_head
        call vga_print

        mov esi, msg_smpstress_aps
        call vga_print
        mov eax, [smp_ap_online]
        call vga_print_dec
        mov esi, msg_smpstress_jobs
        call vga_print
        mov eax, [.sst_jobs]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar

        ; Mixed load: a user program on this processor while the others are
        ; inside the allocator. The child is waited for, so the load is
        ; genuinely concurrent rather than sequential.
        mov eax, [.sst_jobs]
        mov [smp_stress_want], eax
        call smp_spread_stress
        mov [.sst_queued], eax

        mov esi, msg_smpstress_result
        call vga_print
        mov eax, [.sst_queued]
        call vga_print_dec
        mov esi, msg_smpstress_done
        call vga_print
        mov eax, [smp_jobs_run]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar

        ; Per-processor counters: proof that every processor took part, not
        ; just that the queue drained.
        xor ecx, ecx
.sst_cpu_loop:
        cmp ecx, SMP_MAX_CPUS
        jae .sst_cpu_done
        mov eax, ecx
        shl eax, 6
        lea edi, [cpu_blocks + eax]
        cmp dword [edi + CPU_ONLINE], 0
        je .sst_cpu_next
        mov esi, msg_smpstress_cpu
        call vga_print
        mov eax, ecx
        call vga_print_dec
        mov esi, msg_smpstress_ran
        call vga_print
        mov eax, [edi + CPU_JOBS]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar
.sst_cpu_next:
        inc ecx
        jmp .sst_cpu_loop
.sst_cpu_done:

        mov esi, msg_smpstress_errors
        call vga_print
        mov eax, [smp_stress_errors]
        call vga_print_dec
        mov esi, msg_smpstress_frames
        call vga_print
        mov eax, [smp_stress_frames]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar

        mov esi, msg_smp_stress_ok
        cmp dword [smp_stress_errors], 0
        je .sst_verdict
        mov esi, msg_smp_stress_bad
.sst_verdict:
        call vga_print

        ; The same verdict on COM1. A soak harness watches the serial console
        ; from outside the guest and cannot read the screen, so a test whose
        ; only verdict is on the screen cannot be run unattended.
        mov esi, msg_smp_serial
        call serial_print
        mov eax, [.sst_queued]
        call serial_print_dec
        mov esi, msg_smp_serial_errors
        call serial_print
        mov eax, [smp_stress_errors]
        call serial_print_dec
        mov esi, msg_smp_serial_jobs
        call serial_print
        mov eax, [smp_jobs_run]
        call serial_print_dec
        mov esi, msg_smp_serial_ok
        cmp dword [smp_stress_errors], 0
        je .sst_serial_verdict
        mov esi, msg_smp_serial_bad
.sst_serial_verdict:
        call serial_print
        popad
        ret
.sst_jobs:   dd 0
.sst_queued: dd 0
