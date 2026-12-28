sys_sendto:
        pushad
        ; Validate the optional sockaddr_in and the payload buffer.
        test edi, edi
        jz  .sendto_buf_ok
        push ecx
        mov  eax, edi
        mov  ecx, 8
        call user_range_ok
        pop  ecx
        jc   .sendto_fail
.sendto_buf_ok:
        mov eax, [esp + 24]     ; original ECX (buffer)
        mov ecx, [esp + 20]     ; original EDX (length)
        call user_range_ok
        jc   .sendto_fail
        mov ecx, [esp + 24]
        mov edx, [esp + 20]
        ; Validate socket fd (VFD in the unified table)
        call vfd_to_sock
        jc .sendto_fail
        mov ebx, eax
        mov esi, net_sock_table
        imul eax, SOCK_SIZE
        add esi, eax
        cmp dword [esi + SOCK_TYPE], 0
        je  .sendto_fail
        ; For UDP with destination address: update remote IP and port
        cmp dword [esi + SOCK_TYPE], SOCK_UDP
        jne .sendto_send
        test edi, edi
        jz  .sendto_send
        ; sockaddr_in: [0]=sa_family(2), [2]=port(BE), [4]=addr
        movzx eax, word [edi + 2]  ; port (big-endian)
        xchg al, ah
        mov word [esi + SOCK_REMOTE_PORT], ax
        mov eax, [edi + 4]          ; IP address
        mov [esi + SOCK_REMOTE_IP], eax
.sendto_send:
        ; Delegate to sys_send core: same args EBX=fd ECX=buf EDX=len
        ; sys_send uses pushad/iretd so we jump there directly
        popad
        jmp sys_send
.sendto_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_recvfrom (171) — receive data with sender address
;   In : EBX=fd ECX=buf EDX=maxlen ESI=flags EDI=from* (may be 0)
;   Out: EAX = bytes read or -1
;-----------------------------------------------------------------------
sys_recvfrom:
        pushad
        ; Save from-addr pointer (original EDI, at [esp+0] after pushad)
        ; [esp+0]=EDI(from*), [esp+4]=ESI, [esp+8]=EBP, [esp+12]=ESP_orig,
        ; [esp+16]=EBX(fd), [esp+20]=EDX(maxlen), [esp+24]=ECX(buf), [esp+28]=EAX(ret)
        ; Validate the destination buffer and the optional from-address.
        mov eax, [esp + 24]     ; original ECX (buffer)
        mov ecx, [esp + 20]     ; original EDX (max length)
        call user_range_ok
        jc .srf_fail
        mov ecx, [esp + 24]
        mov edx, [esp + 20]
        mov edi, [esp + 0]
        test edi, edi
        jz  .srf_from_ok
        mov eax, edi
        mov ecx, 8
        call user_range_ok
        jc .srf_fail
        mov ecx, [esp + 24]
        mov edx, [esp + 20]
.srf_from_ok:
        call vfd_to_sock
        jc .srf_fail
        mov ebx, eax
        imul eax, SOCK_SIZE
        lea ebp, [net_sock_table + eax]

        cmp dword [ebp + SOCK_TYPE], 0
        je .srf_fail

        ; Check TCP state
        cmp dword [ebp + SOCK_TYPE], SOCK_TCP
        jne .srf_check_data
        mov eax, [ebp + SOCK_STATE]
        cmp eax, TCP_ESTABLISHED
        je .srf_check_data
        cmp eax, TCP_CLOSE_WAIT
        je .srf_check_data
        cmp dword [ebp + SOCK_RECV_LEN], 0
        je .srf_closed

.srf_check_data:
        call tcp_flush_pending

        mov eax, [ebp + SOCK_RECV_LEN]
        test eax, eax
        jz .srf_empty

        ; Copy min(available, requested)
        cmp eax, edx
        jle .srf_copy
        mov eax, edx
.srf_copy:
        push eax
        mov esi, [ebp + SOCK_RECV_BUF]
        mov edi, ecx           ; user buf
        mov ecx, eax
        cld
        rep movsb

        ; Shift remaining
        pop eax
        push eax
        mov ecx, [ebp + SOCK_RECV_LEN]
        sub ecx, eax
        mov esi, [ebp + SOCK_RECV_BUF]
        add esi, eax
        mov edi, [ebp + SOCK_RECV_BUF]
        cld
        rep movsb

        pop eax
        sub [ebp + SOCK_RECV_LEN], eax

        ; Fill from-address if caller provided a non-null sockaddr pointer
        ; from-addr is the original EDI arg, stored at [esp+0] by pushad
        mov edi, [esp + 0]     ; reload original EDI = from*
        test edi, edi
        jz .srf_done
        ; Validate user pointer
        push eax
        mov eax, edi
        call validate_user_ptr
        pop eax
        jc .srf_done           ; invalid ptr — skip silently
        ; sockaddr_in: [0]=sa_family(word), [2]=port(word, network order), [4]=IP(dword)
        mov word  [edi + 0], 2                              ; AF_INET
        mov cx, word [ebp + SOCK_REMOTE_PORT]
        mov word [edi + 2], cx
        mov ecx, [ebp + SOCK_REMOTE_IP]
        mov [edi + 4], ecx

.srf_done:
        mov [esp + 28], eax
        popad
        iretd

.srf_empty:
        mov dword [esp + 28], 0
        popad
        iretd

.srf_closed:
        mov dword [esp + 28], -1
        popad
        iretd

.srf_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_setsockopt (172) — set socket option (stub, accepts SO_REUSEADDR)
;   In : EBX=fd ECX=level EDX=optname ESI=optval_ptr EDI=optlen
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
SO_REUSEADDR    equ 2
SOL_SOCKET      equ 1

sys_setsockopt:
        pushad
        call vfd_to_sock
        jc .ssopt_fail
        mov ebx, eax
        mov edi, net_sock_table
        imul eax, SOCK_SIZE
        add edi, eax
        cmp dword [edi + SOCK_TYPE], 0
        je  .ssopt_fail
        ; Silently accept most options; set a flag for SO_REUSEADDR
        cmp ecx, SOL_SOCKET
        jne .ssopt_ok
        cmp edx, SO_REUSEADDR
        jne .ssopt_ok
        or  dword [edi + SOCK_FLAGS], 1     ; bit 0 = SO_REUSEADDR
.ssopt_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.ssopt_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_getsockopt (173) — get socket option
;   In : EBX=fd ECX=level EDX=optname ESI=optval_ptr EDI=optlen_ptr
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
SO_TYPE         equ 3

sys_getsockopt:
        pushad
        mov [.gsopt_len], edi           ; optlen_ptr, before EDI becomes the socket
        call vfd_to_sock
        jc .gsopt_fail
        mov ebx, eax
        mov edi, net_sock_table
        imul eax, SOCK_SIZE
        add edi, eax
        cmp dword [edi + SOCK_TYPE], 0
        je  .gsopt_fail
        cmp ecx, SOL_SOCKET
        jne .gsopt_fail
        cmp edx, SO_TYPE
        jne .gsopt_fail
        ; Return socket type (SOCK_STREAM=1 for TCP, SOCK_DGRAM=2 for UDP)
        test esi, esi
        jz  .gsopt_ok
        mov eax, esi
        mov ecx, 4
        call user_range_ok
        jc  .gsopt_fail
        mov eax, [edi + SOCK_TYPE]
        mov [esi], eax
        ; The length goes to the caller's optlen pointer. It used to be written
        ; through EDI, which by then pointed at the socket: the call set
        ; SOCK_TYPE to 4 and broke the socket it was asked about.
        mov edi, [.gsopt_len]
        test edi, edi
        jz  .gsopt_ok
        mov eax, edi
        mov ecx, 4
        call user_range_ok
        jc  .gsopt_fail
        mov dword [edi], 4      ; optlen = 4 bytes
.gsopt_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.gsopt_fail:
        mov dword [esp + 28], -1
        popad
        iretd
.gsopt_len: dd 0

;-----------------------------------------------------------------------
; sys_getsockname (174) — get local socket address
;   In : EBX=fd ECX=sockaddr_in* EDX=addrlen_ptr
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_getsockname:
        pushad
        call vfd_to_sock
        jc .gsname_fail
        mov ebx, eax
        mov esi, net_sock_table
        imul eax, SOCK_SIZE
        add esi, eax
        cmp dword [esi + SOCK_TYPE], 0
        je  .gsname_fail
        test ecx, ecx
        jz  .gsname_fail
        mov eax, ecx
        call validate_user_ptr
        jc  .gsname_fail
        ; Fill sockaddr_in: family=AF_INET=2, port, addr=0 (any)
        mov word  [ecx + 0], 2
        movzx eax, word [esi + SOCK_LOCAL_PORT]
        xchg al, ah
        mov word  [ecx + 2], ax
        mov dword [ecx + 4], 0  ; local IP = any
        test edx, edx
        jz  .gsname_ok
        mov eax, edx
        mov ecx, 4
        call user_range_ok
        jc  .gsname_fail
        mov dword [edx], 16     ; sizeof sockaddr_in
.gsname_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.gsname_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_getpeername (175) — get remote socket address
;   In : EBX=fd ECX=sockaddr_in* EDX=addrlen_ptr
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_getpeername:
        pushad
        call vfd_to_sock
        jc .gpname_fail
        mov ebx, eax
        mov esi, net_sock_table
        imul eax, SOCK_SIZE
        add esi, eax
        cmp dword [esi + SOCK_TYPE], 0
        je  .gpname_fail
        test ecx, ecx
        jz  .gpname_fail
        mov eax, ecx
        call validate_user_ptr
        jc  .gpname_fail
        mov word  [ecx + 0], 2
        movzx eax, word [esi + SOCK_REMOTE_PORT]
        xchg al, ah
        mov word  [ecx + 2], ax
        mov eax, [esi + SOCK_REMOTE_IP]
        mov [ecx + 4], eax
        test edx, edx
        jz  .gpname_ok
        mov dword [edx], 16
.gpname_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.gpname_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_shutdown (176) — close one or both ends of a socket
;   In : EBX=fd ECX=how (SHUT_RD=0 SHUT_WR=1 SHUT_RDWR=2)
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
SHUT_RD     equ 0
SHUT_WR     equ 1
SHUT_RDWR   equ 2

sys_shutdown:
        pushad
        call vfd_to_sock
        jc .shutdown_fail
        mov ebx, eax
        mov esi, net_sock_table
        imul eax, SOCK_SIZE
        add esi, eax
        cmp dword [esi + SOCK_TYPE], 0
        je  .shutdown_fail
        ; Mark both sides closed (inline; no FIN packet for now)
        cmp ecx, SHUT_RD
        je  .shutdown_rd
        ; SHUT_WR or SHUT_RDWR: mark socket closed
        mov dword [esi + SOCK_STATE], 0     ; TCP_CLOSED = 0
        jmp .shutdown_ok
.shutdown_rd:
        or  dword [esi + SOCK_FLAGS], 0x10  ; bit 4 = recv shut
.shutdown_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.shutdown_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; Terminal (termios) syscalls (177–180)
;-----------------------------------------------------------------------

; termios structure layout (simplified POSIX):
;   [0]  c_iflag  (input modes)
;   [4]  c_oflag  (output modes)
;   [8]  c_cflag  (control modes)
;   [12] c_lflag  (local modes)
;   [16] c_cc[20] (control characters, 20 bytes)
; Total = 36 bytes

; c_lflag bits
ICANON  equ 0x02
ECHO    equ 0x08
ECHOE   equ 0x10
ECHOK   equ 0x20
ISIG    equ 0x01
ICRNL   equ 0x100  ; c_iflag: map CR to NL

; Baud constants (B9600 etc.)
B9600   equ 15

;-----------------------------------------------------------------------
; sys_tcgetattr (177) — get terminal attributes
;   In : EBX = fd, ECX = termios*
;   Out: EAX = 0 / -1
; Returns a default "cooked mode" termios for fd 0-2; -1 for others.
;-----------------------------------------------------------------------
