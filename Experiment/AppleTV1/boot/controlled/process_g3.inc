; SPDX-License-Identifier: GPL-3.0-only
; Two cooperative ring-3 foreground tasks in distinct 512 KiB segments.
; Trusted integer-only position-independent HBX applications; no paging.
ATV_USER_CS equ 0x1B
ATV_USER_DS equ 0x23
ATV_USER_SIZE equ 0x80000
ATV_TASK_FRAME equ 52
ATV_USER_STACK equ ATV_USER_SIZE-16
atv1_process_init:
        pushad
        ; TSS has an absent I/O bitmap (offset exceeds segment limit).
        mov edi, atv1_tss
        mov ecx, 104/4
        xor eax, eax
        rep stosd
        mov dword [atv1_tss+4], atv1_proc_stack_top
        mov word [atv1_tss+8], 0x10
        mov word [atv1_tss+102], 104
        mov eax, atv1_tss
        mov word [atv1_gdt+42], ax
        shr eax, 16
        mov byte [atv1_gdt+44], al
        mov byte [atv1_gdt+47], ah
        lgdt [atv1_gdtr]
        jmp 0x08:.flat
.flat:
        mov ax, 0x10
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        mov ax, 0x28
        ltr ax
        ; A DPL3 interrupt gate, not the PC syscall/IRQ table.
        mov edi, idt_table+0x80*8
        mov eax, atv1_int80
        mov word [edi], ax
        mov word [edi+2], 8
        mov word [edi+4], 0xEE00
        shr eax, 16
        mov word [edi+6], ax
        ; Recover from common user-mode exceptions. Kernel faults still halt.
        mov ecx, 32
        mov edi, idt_table
.fault_gates:
        mov eax, atv1_proc_fault
        ; IA-32 exceptions 8,10-14,17 push an error code.
        mov edx, 0x00027D00
        mov ebx, edi
        sub ebx, idt_table
        shr ebx, 3
        bt edx, ebx
        jnc .gate
        mov eax, atv1_proc_fault_err
.gate:
        mov word [edi], ax
        mov word [edi+2], 8
        mov word [edi+4], 0x8E00
        ror eax, 16
        mov word [edi+6], ax
        ror eax, 16
        add edi, 8
        loop .fault_gates
        popad
        ret

 ; RUN accepts a bundled demo or an HBFS HBX file. PAIR runs two files.
atv1_run:
        call atv1_runtime_gate
        jc atv1_file_error
        mov edi, atv1_file1
        call atv1_name
        jc atv1_usage_error
        pushad
        mov [atv1_proc_args],esi
        call atv1_tasks_reset
        mov esi,atv1_file1
        call atv1_load_task
        jc atv1_start_failed
        jmp atv1_start_tasks

atv1_pair:
        call atv1_runtime_gate
        jc atv1_file_error
        mov edi,atv1_file1
        call atv1_name
        jc atv1_usage_error
        mov edi,atv1_file2
        call atv1_name
        jc atv1_usage_error
        cmp byte [esi],0
        jne atv1_usage_error
        pushad
        mov [atv1_proc_args],esi
        call atv1_tasks_reset
        mov esi,atv1_file1
        call atv1_load_task
        jc atv1_start_failed
        mov dword [atv1_slot],1
        mov esi,atv1_file2
        call atv1_load_task
        jc atv1_start_failed
        jmp atv1_start_tasks

atv1_tasks_reset:
        mov dword [atv1_slot],0
        mov dword [atv1_task_ready],0
        mov edi,PROGRAM_BASE
        mov ecx,2*ATV_USER_SIZE/4
        xor eax,eax
        rep stosd
        ret

; Return base of current slot in EDX; no other register changed.
atv1_slot_base:
        mov edx,[atv1_slot]
        shl edx,19
        add edx,PROGRAM_BASE
        ret

atv1_load_task:
        ; Resolve file first. Fall back only for the original bundled demos.
        call atv1_find
        jc .builtin
        cmp byte [edi+DIRENT_TYPE],FTYPE_EXEC
        jne .bad
        cmp word [edi+DIRENT_FLAGS],0
        jne .bad
        mov ecx,[edi+DIRENT_SIZE]
        cmp ecx,9
        jb .bad
        cmp ecx,65536
        ja .bad
        mov eax,ecx
        add eax,4095
        shr eax,12
        cmp eax,[edi+DIRENT_BLOCK_COUNT]
        jne .bad
        call atv1_slot_base
        mov edi,edx
        call hbfs_read_file
        jc .bad
        cmp ecx,9
        jb .bad
        cmp ecx,65536
        ja .bad
        call atv1_slot_base
        cmp dword [edx],0x31584248  ; HBX1: IA-32, entry offset zero
        jne .bad
        sub ecx,8
        cmp [edx+4],ecx
        jne .bad
        lea esi,[edx+8]
        mov edi,edx
        rep movsb
        jmp .register
.builtin:
        mov ebx,atv1_apps
.find:
        mov edi,[ebx]
        test edi,edi
        jz .bad
        call str_compare
        je .copy
        add ebx,12
        jmp .find
.copy:
        call atv1_slot_base
        mov edi,edx
        mov esi,[ebx+4]
        mov ecx,[ebx+8]
        rep movsb
.register:
        ; Context: pushad layout followed by the five-word privilege frame.
        mov eax,[atv1_slot]
        imul eax,ATV_TASK_FRAME
        lea edi,[atv1_frames+eax]
        xor eax,eax
        mov ecx,ATV_TASK_FRAME/4
        rep stosd
        mov dword [edi-16],ATV_USER_CS
        mov dword [edi-12],2
        mov dword [edi-8],ATV_USER_STACK
        mov dword [edi-4],ATV_USER_DS
        mov eax,[atv1_slot]
        imul eax,80
        lea edi,[atv1_args_copy+eax]
        mov esi,[atv1_proc_args]
        mov ecx,80
.args:
        lodsb
        stosb
        test al,al
        jz .ready
        loop .args
        mov byte [edi-1],0
.ready:
        inc dword [atv1_pid]
        mov eax,[atv1_slot]
        bts dword [atv1_task_ready],eax
        clc
        ret
.bad:
        stc
        ret

atv1_start_failed:
        call atv1_tasks_reset
        popad
        mov esi,atv1_apps_text
        jmp vga_print

atv1_start_tasks:
        mov [atv1_shell_sp],esp
        mov dword [atv1_slot],0
        mov dword [atv1_proc_active],1
        mov esp,atv1_proc_stack_top
        sub esp,ATV_TASK_FRAME
        jmp atv1_resume

; Set user descriptor bases, leaving kernel selectors flat.
atv1_resume:
        call atv1_slot_base
        mov word [atv1_gdt+26],dx
        mov word [atv1_gdt+34],dx
        shr edx,16
        mov byte [atv1_gdt+28],dl
        mov byte [atv1_gdt+36],dl
        mov byte [atv1_gdt+31],dh
        mov byte [atv1_gdt+39],dh
        mov esi,[atv1_slot]
        imul esi,ATV_TASK_FRAME
        add esi,atv1_frames
        mov edi,esp
        mov ecx,ATV_TASK_FRAME/4
        rep movsd
        jmp atv1_return_user

; Gate entry frame: pushad then flat kernel DS/ES. User pointers are offsets.
atv1_int80:
        pushad
        mov ax,0x10
        mov ds,ax
        mov es,ax
        mov fs,ax
        mov gs,ax
        cld
        cmp dword [atv1_proc_active],1
        jne atv1_halt
        test byte [esp+36],3
        jz atv1_halt
        mov eax,[esp+28]
        mov ebx,[esp+16]
        cmp eax,SYS_EXIT
        je .exit
        cmp eax,SYS_PUTCHAR
        je .putchar
        cmp eax,SYS_PRINT
        je .print
        cmp eax,SYS_GETARGS
        je .args
        cmp eax,SYS_READ_KEY
        je .key
        cmp eax,SYS_YIELD
        je .yield
        cmp eax,SYS_CLEAR
        je .clear
        cmp eax,SYS_MOUSE
        je .mouse
.bad:
        mov eax,-1
        jmp .ret
.exit:
        mov [atv1_exit_code],ebx
        jmp atv1_process_end
.putchar:
        mov al,bl
        call vga_putchar
        jmp .ok
.print:
        cmp ebx,ATV_USER_SIZE
        jae .bad
        call atv1_slot_base
        lea esi,[edx+ebx]
        mov ecx,ATV_USER_SIZE
        sub ecx,ebx
        cmp ecx,1024
        jbe .scan
        mov ecx,1024
.scan:
        mov edi,esi
        xor eax,eax
        repne scasb
        jne .bad
        call vga_print
        jmp .ok
.args:
        cmp ebx,ATV_USER_SIZE-80
        ja .bad
        call atv1_slot_base
        lea edi,[edx+ebx]
        mov esi,[atv1_slot]
        imul esi,80
        add esi,atv1_args_copy
        xor ecx,ecx
.copy:
        lodsb
        stosb
        test al,al
        jz .copied
        inc ecx
        jmp .copy
.copied:
        mov eax,ecx
        jmp .ret
.key:
        call atv1_usb_poll
        jmp .ret
.yield:
        call atv1_usb_poll
        cmp dword [atv1_task_ready],3
        jne .ok
        mov dword [esp+28],0
        mov edi,[atv1_slot]
        imul edi,ATV_TASK_FRAME
        add edi,atv1_frames
        mov esi,esp
        mov ecx,ATV_TASK_FRAME/4
        rep movsd
        xor dword [atv1_slot],1
        inc dword [atv1_switches]
        jmp atv1_resume
.clear:
        call atv1_screen_reset
        jmp .ok
.mouse:
        call atv1_usb_poll
        mov eax,[atv1_mouse_x]
        mov ebx,[atv1_mouse_y]
        mov [esp+16],ebx
        mov ebx,[atv1_mouse_buttons]
        mov [esp+24],ebx
        jmp .ret
.ok:
        xor eax,eax
.ret:
        mov [esp+28],eax
atv1_return_user:
        mov ax,ATV_USER_DS
        mov ds,ax
        mov es,ax
        mov fs,ax
        mov gs,ax
        popad
        iretd

; Normalize exception frames; recover only from a genuine user CS.
atv1_proc_fault:
        push dword 0
atv1_proc_fault_err:
        push eax
        mov ax,0x10
        mov ds,ax
        mov es,ax
        mov fs,ax
        mov gs,ax
        cld
        cmp dword [atv1_proc_active],1
        jne .kernel
        cmp dword [esp+12],ATV_USER_CS
        jne .kernel
        mov dword [atv1_exit_code],-1
        mov esi,atv1_fault_text
        call vga_print
        jmp atv1_process_end
.kernel:
        pop eax
        jmp atv1_fault

atv1_process_end:
        call atv1_slot_base
        mov edi,edx
        mov ecx,ATV_USER_SIZE/4
        xor eax,eax
        rep stosd
        mov eax,[atv1_slot]
        btr dword [atv1_task_ready],eax
        mov esi,atv1_exit_text
        call vga_print
        mov eax,[atv1_exit_code]
        call vga_print_hex
        mov al,10
        call vga_putchar
        cmp dword [atv1_task_ready],0
        je .done
        xor dword [atv1_slot],1
        inc dword [atv1_switches]
        mov esp,atv1_proc_stack_top
        sub esp,ATV_TASK_FRAME
        jmp atv1_resume
.done:
        mov dword [atv1_proc_active],0
        mov esp,[atv1_shell_sp]
        popad
        ret

atv1_ps:
        mov esi,atv1_ps_text
        call vga_print
        mov eax,[atv1_pid]
        call vga_print_dec
        mov esi,atv1_switch_text
        call vga_print
        mov eax,[atv1_switches]
        call vga_print_dec
        mov al,10
        jmp vga_putchar

; Seed known native HBX demo files into the current RAM HBFS directory.
; No existing names are overwritten.
atv1_mkapps:
        call atv1_runtime_gate
        jc atv1_file_error
        mov ebx,atv1_hbx_files
.next:
        mov esi,[ebx]
        test esi,esi
        jz atv1_file_ok
        call hbfs_load_root_dir
        jc atv1_file_error
        call hbfs_find_file
        jnc .skip
        mov edi,PROGRAM_BASE
        mov dword [edi],0x31584248
        mov ecx,[ebx+8]
        mov [edi+4],ecx
        add edi,8
        mov esi,[ebx+4]
        rep movsb
        mov esi,[ebx]
        mov edi,PROGRAM_BASE
        mov ecx,[ebx+8]
        add ecx,8
        mov edx,FTYPE_EXEC
        call hbfs_create_file
        jc atv1_file_error
.skip:
        add ebx,12
        jmp .next

atv1_mouse:
        call atv1_usb_poll
        mov esi,atv1_mouse_text
        call vga_print
        mov eax,[atv1_mouse_x]
        call vga_print_dec
        mov al,','
        call vga_putchar
        mov eax,[atv1_mouse_y]
        call vga_print_dec
        mov esi,atv1_buttons_text
        call vga_print
        mov eax,[atv1_mouse_buttons]
        call vga_print_dec
        mov al,10
        jmp vga_putchar

; Packed mouse reports: high bit, signed dx/dy, three button bits.
atv1_poll_input:
        call dword [BOOTINFO_BASE+0x90]
        test eax,0x40000000
        jz .done
        push ebx
        push ecx
        movsx ebx,al
        add ebx,[atv1_mouse_x]
        jns .x_positive
        xor ebx,ebx
.x_positive:
        mov ecx,[BOOTINFO_BASE+0x38]
        dec ecx
        cmp ebx,ecx
        jbe .x_ok
        mov ebx,ecx
.x_ok:
        mov [atv1_mouse_x],ebx
        movsx ebx,ah
        add ebx,[atv1_mouse_y]
        jns .y_positive
        xor ebx,ebx
.y_positive:
        mov ecx,[BOOTINFO_BASE+0x3C]
        dec ecx
        cmp ebx,ecx
        jbe .y_ok
        mov ebx,ecx
.y_ok:
        mov [atv1_mouse_y],ebx
        shr eax,16
        and eax,7
        mov [atv1_mouse_buttons],eax
        pop ecx
        pop ebx
        xor eax,eax
.done:
        ret

align 8
atv1_gdt:
        dq 0,0x00CF9A000000FFFF,0x00CF92000000FFFF
        ; Base 0x04400000, limit 0x7FFFF bytes (128 pages); DPL3.
        dq 0x04C0FA400000007F,0x04C0F2400000007F
        dq 0x0000890000000067
atv1_gdt_end:
atv1_gdtr: dw atv1_gdt_end-atv1_gdt-1
           dd atv1_gdt
align 4
atv1_tss: times 104 db 0
atv1_shell_sp: dd 0
atv1_proc_active: dd 0
atv1_pid: dd 0
atv1_exit_code: dd 0
atv1_proc_args: dd 0
atv1_args_copy: times 160 db 0
atv1_slot: dd 0
atv1_task_ready: dd 0
atv1_switches: dd 0
atv1_frames: times 2*ATV_TASK_FRAME db 0
atv1_mouse_x: dd 0
atv1_mouse_y: dd 0
atv1_mouse_buttons: dd 0
; Dedicated interrupt stack; retained kernel memory, not user mapped.
align 16
atv1_proc_stack: times 8192 db 0
atv1_proc_stack_top:
atv1_apps: dd atv1_app_hello, atv1_hello_start, atv1_hello_end-atv1_hello_start
           dd atv1_app_args, atv1_args_start, atv1_args_end-atv1_args_start
           dd atv1_app_fault, atv1_fault_start, atv1_fault_end-atv1_fault_start
           dd atv1_app_probe, atv1_probe_start, atv1_probe_end-atv1_probe_start
           dd 0,0,0
atv1_app_hello: db "hello",0
atv1_app_args: db "args",0
atv1_app_fault: db "fault",0
atv1_app_probe: db "probe",0
atv1_apps_text: db "Invalid or missing HBX; run hello | args TEXT | probe | fault",10,0
atv1_fault_text: db "User process fault - recovered",10,0
atv1_exit_text: db "Process exit: 0x",0
atv1_ps_text: db "Lair: last PID ",0
atv1_switch_text: db " switches: ",0
atv1_mouse_text: db "Mouse x,y: ",0
atv1_buttons_text: db " buttons: ",0

; Native IA-32 instructions. Data pointers are segment-relative offsets.
atv1_hello_start:
        mov eax,SYS_PRINT
        mov ebx,.message-atv1_hello_start
        int 0x80
        xor ebx,ebx
        mov eax,SYS_EXIT
        int 0x80
        ud2
.message: db "Hello from a native ring-3 Mellivora application!",10,0
atv1_hello_end:
atv1_args_start:
        mov eax,SYS_GETARGS
        mov ebx,.buffer-atv1_args_start
        int 0x80
        mov eax,SYS_PRINT
        int 0x80
        mov eax,SYS_PUTCHAR
        mov ebx,10
        int 0x80
        mov eax,SYS_EXIT
        xor ebx,ebx
        int 0x80
        ud2
.buffer: times 80 db 0
atv1_args_end:
atv1_fault_start:
        cli                           ; must #GP at CPL3
        ud2
atv1_fault_end:
atv1_probe_start:
        mov eax,SYS_PRINT
        mov ebx,ATV_USER_SIZE
        int 0x80
        cmp eax,-1
        jne .fail
        mov eax,SYS_DISK_READ
        int 0x80
        cmp eax,-1
        jne .fail
        mov eax,SYS_PRINT
        mov ebx,.msg-atv1_probe_start
        int 0x80
        xor ebx,ebx
        jmp .exit
.fail: mov ebx,1
.exit: mov eax,SYS_EXIT
        int 0x80
        ud2
.msg: db "Pointer bounds and forbidden syscall verified",10,0
atv1_probe_end:

atv1_hbx_files:
        dd atv1_hbx_hello,atv1_hello_start,atv1_hello_end-atv1_hello_start
        dd atv1_hbx_args,atv1_args_start,atv1_args_end-atv1_args_start
        dd atv1_hbx_fault,atv1_fault_start,atv1_fault_end-atv1_fault_start
        dd atv1_hbx_a,atv1_task_a,atv1_task_a_end-atv1_task_a
        dd atv1_hbx_b,atv1_task_b,atv1_task_b_end-atv1_task_b
        dd 0,0,0
atv1_hbx_hello: db "hello.hbx",0
atv1_hbx_args: db "args.hbx",0
atv1_hbx_fault: db "fault.hbx",0
atv1_hbx_a: db "taska.hbx",0
atv1_hbx_b: db "taskb.hbx",0
; Both tasks mutate a private counter at the same segment offset, then yield.
%macro ATV_TASK 3
%1:
        mov dword [.counter-%1],3
.loop:
        mov eax,SYS_PRINT
        mov ebx,.msg-%1
        int 0x80
        mov eax,SYS_YIELD
        int 0x80
        dec dword [.counter-%1]
        jnz .loop
        mov eax,SYS_EXIT
        xor ebx,ebx
        int 0x80
        ud2
.counter: dd 0
.msg: db %2,10,0
%3:
%endmacro
ATV_TASK atv1_task_a,"Task A",atv1_task_a_end
ATV_TASK atv1_task_b,"Task B",atv1_task_b_end
