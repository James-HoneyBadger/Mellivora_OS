; SPDX-License-Identifier: GPL-3.0-only
; Native restricted HB Lair console: real HBFS/PMM routines, no PC scheduler,
; installer, executable launcher, network, or physical storage commands.
atv1_shell:
        mov dword [ATV_PHASE], 5
.prompt:
        mov esi, atv1_prompt
        call vga_print
        mov edi, path_search_buf
        call build_cwd_path
        mov esi, path_search_buf
        call vga_print
        mov esi, atv1_prompt_tail
        call vga_print
        mov dword [atv1_line_len], 0
        mov byte [atv1_line], 0
.poll:
        call atv1_usb_poll
        test eax, eax
        jz .idle
        cmp eax, 13
        je .submit
        cmp eax, 8
        je .delete
        cmp eax, 27
        je .clear_line
        cmp eax, 0x100
        jae .remote
        cmp eax, 32
        jb .poll
        cmp eax, 126
        ja .poll
        mov ecx, [atv1_line_len]
        cmp ecx, 79
        jae .poll
        mov [atv1_line+ecx], al
        inc ecx
        mov [atv1_line_len], ecx
        mov byte [atv1_line+ecx], 0
        call vga_putchar
        jmp .poll
.delete:
        mov ecx, [atv1_line_len]
        test ecx, ecx
        jz .poll
        dec ecx
        mov [atv1_line_len], ecx
        mov byte [atv1_line+ecx], 0
        mov al, 8
        call vga_putchar
        jmp .poll
.clear_line:
        cmp dword [atv1_line_len], 0
        je .poll
        dec dword [atv1_line_len]
        mov al, 8
        call vga_putchar
        mov ecx, [atv1_line_len]
        mov byte [atv1_line+ecx], 0
        jmp .clear_line
.remote:
        ; Up/down cycle safe command presets; Play submits the shown command.
        cmp eax, 0x100
        je .previous
        cmp eax, 0x101
        je .next
        cmp eax, 0x106
        je .submit
        jmp .poll
.previous:
        add dword [atv1_preset], 3
        jmp .choose
.next:
        inc dword [atv1_preset]
.choose:
        and dword [atv1_preset], 3
        mov al, 10
        call vga_putchar
        mov eax, [atv1_preset]
        mov esi, [atv1_presets+eax*4]
        mov edi, atv1_line
        call str_copy
        xor ecx, ecx
.count:
        cmp byte [atv1_line+ecx], 0
        je .chosen
        inc ecx
        jmp .count
.chosen:
        mov [atv1_line_len], ecx
        mov esi, atv1_line
        call vga_print
        jmp .poll
.submit:
        mov al, 10
        call vga_putchar
        cmp dword [atv1_line_len], 0
        je .prompt
        mov esi, atv1_line
        ; Tokenize just the verb, lowercase it; preserve argument case.
        mov edi, esi
.verb:
        mov al, [edi]
        test al, al
        jz .arg
        cmp al, ' '
        je .split
        cmp al, 'A'
        jb .advance_verb
        cmp al, 'Z'
        ja .advance_verb
        add byte [edi], 32
.advance_verb:
        inc edi
        jmp .verb
.split:
        mov byte [edi], 0
        inc edi
.skip:
        cmp byte [edi], ' '
        jne .arg
        inc edi
        jmp .skip
.arg:
        mov [atv1_arg], edi
        mov ebx, atv1_commands
.loop:
        mov edi, [ebx]
        test edi, edi
        jz .unknown
        call str_compare
        je .dispatch
        add ebx, 8
        jmp .loop
.dispatch:
        mov esi, [atv1_arg]
        call dword [ebx+4]
        inc dword [ATV_CMD_COUNT]
        jmp .prompt
.unknown:
        mov esi, atv1_unknown
        call vga_print
        jmp .prompt
.idle:
        pause
        jmp .poll

atv1_help:
        mov esi, atv1_help_text
        call vga_print
        ret
atv1_mem:
        call pmm_count_free
        call vga_print_dec
        mov esi, atv1_mem_text
        call vga_print
        ret
atv1_ls:
        ; List current real volume directory without route/flag parsing.
        mov dword [cmd_flags], 0
%ifdef ATV1_RESIDENT_G3
        ; Variable-width listing: reserve room for each name before printing.
        pushad
        call hbfs_load_root_dir
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov ecx, eax
        xor ebx, ebx
.next_file:
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .skip_file
        cmp byte [edi + DIRENT_TYPE], FTYPE_STREAM
        je .skip_file
        inc ebx
        xor edx, edx
.name_len:
        cmp edx, DIRENT_TYPE
        jae .name_ready
        cmp byte [edi+edx], 0
        je .name_ready
        inc edx
        jmp .name_len
.name_ready:
        mov eax, [atv1_col]
        test eax, eax
        jz .print_name
        add eax, edx
        cmp eax, [atv1_cols]
        jbe .print_name
        mov al, 10
        call vga_putchar
.print_name:
        mov esi, edi
        push ecx
        mov ecx, edx
        JECXZ .name_done
.name_chars:
        lodsb
        call vga_putchar
        loop .name_chars
.name_done:
        pop ecx
        ; Align next name to a 24-column stop, with at least 2 spaces.
        mov eax, [atv1_col]
        add eax, 2
        xor edx, edx
        push ebx
        mov ebx, 24
        div ebx
        test edx, edx
        jz .aligned
        inc eax
.aligned:
        imul eax, 24
        pop ebx
        cmp eax, [atv1_cols]
        jae .line_end
        mov edx, eax
.pad_name:
        mov al, ' '
        call vga_putchar
        cmp [atv1_col], edx
        jb .pad_name
        jmp .skip_file
.line_end:
        mov al, 10
        call vga_putchar
.skip_file:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec ecx
        jnz .next_file
        cmp dword [atv1_col], 0
        je .summary
        mov al, 10
        call vga_putchar
.summary:
        mov esi, msg_dir_count
        call vga_print
        mov eax, ebx
        call vga_print_dec
        mov esi, msg_dir_files
        call vga_print
        popad
%else
        call cmd_list_dir_body
%endif
        ret
atv1_cd:
        call cmd_cd_internal
        test eax, eax
        jns .ok
        mov esi, atv1_cd_error
        call vga_print
.ok:
        ret
atv1_echo:
        call vga_print
        mov al, 10
        call vga_putchar
        ret
atv1_clear:
        call atv1_screen_reset
        ret
%ifdef ATV1_RESIDENT_G3
%include "Experiment/AppleTV1/boot/controlled/runtime_g3.inc"
%include "Experiment/AppleTV1/boot/controlled/process_g3.inc"
%endif
atv1_commands:
        dd atv1_help_name, atv1_help
        dd atv1_mem_name, atv1_mem
        dd atv1_ls_name, atv1_ls
        dd atv1_pwd_name, cmd_pwd
        dd atv1_cd_name, atv1_cd
        dd atv1_echo_name, atv1_echo
        dd atv1_clear_name, atv1_clear
%ifdef ATV1_RESIDENT_G3
        dd atv1_cat_name, atv1_cat
        dd atv1_type_name, atv1_cat
        dd atv1_mkdir_name, atv1_mkdir
        dd atv1_touch_name, atv1_touch
        dd atv1_write_name, atv1_write
        dd atv1_cp_name, atv1_copy
        dd atv1_copy_name, atv1_copy
        dd atv1_rm_name, atv1_rm
        dd atv1_del_name, atv1_rm
        dd atv1_stat_name, atv1_stat
        dd atv1_df_name, atv1_df
        dd atv1_sysinfo_name, atv1_sysinfo
        dd atv1_ver_name, atv1_sysinfo
        dd atv1_run_name, atv1_run
        dd atv1_ps_name, atv1_ps
        dd atv1_mouse_name, atv1_mouse
        dd atv1_pair_name, atv1_pair
        dd atv1_mkapps_name, atv1_mkapps
%endif
        dd 0,0
atv1_presets: dd atv1_help_name, atv1_mem_name, atv1_ls_name, atv1_pwd_name
atv1_help_name: db "help",0
atv1_mem_name: db "mem",0
atv1_ls_name: db "ls",0
atv1_pwd_name: db "pwd",0
atv1_cd_name: db "cd",0
atv1_echo_name: db "echo",0
atv1_clear_name: db "clear",0
atv1_prompt: db "Lair:",0
atv1_prompt_tail: db "> ",0
%ifdef ATV1_RESIDENT_G3
atv1_cat_name: db "cat",0
atv1_type_name: db "type",0
atv1_mkdir_name: db "mkdir",0
atv1_touch_name: db "touch",0
atv1_write_name: db "write",0
atv1_cp_name: db "cp",0
atv1_copy_name: db "copy",0
atv1_rm_name: db "rm",0
atv1_del_name: db "del",0
atv1_stat_name: db "stat",0
atv1_df_name: db "df",0
atv1_sysinfo_name: db "sysinfo",0
atv1_ver_name: db "ver",0
atv1_run_name: db "run",0
atv1_ps_name: db "ps",0
atv1_mouse_name: db "mouse",0
atv1_pair_name: db "pair",0
atv1_mkapps_name: db "mkapps",0
atv1_help_text: db "HELP MEM LS PWD CD ECHO CLEAR",10,"SYSINFO VER DF STAT name",10,"MKDIR name | TOUCH name | WRITE name text",10,"CAT name | CP source dest | RM name",10,"RUN hello | args TEXT | probe | fault",10,"MKAPPS | RUN name.hbx | PAIR a.hbx b.hbx",10,"PS MOUSE | RAM ONLY; NO INSTALL",10,0
%else
atv1_help_text: db "HELP MEM LS PWD CD ECHO CLEAR",10,"RAM ONLY; NO INSTALL OR RUN",10,0
%endif
atv1_unknown: db "COMMAND NOT AVAILABLE - HELP",10,0
atv1_cd_error: db "DIRECTORY NOT FOUND",10,0
atv1_mem_text: db " FREE PAGES",10,0
atv1_line_len: dd 0
atv1_arg: dd 0
atv1_preset: dd 0
atv1_line: times 80 db 0
