;=======================================================================
; sshd.inc - a native SSH-2 server (Phase 04, transport + auth + exec)
;
; One listener on TCP 22, disabled until `ssh start` and behind the normal
; inbound-deny firewall. It speaks enough of RFC 4253/4252/4254 to satisfy a
; current OpenSSH client:
;
;   kex:      curve25519-sha256        (RFC 8731)
;   host key: ssh-ed25519              (RFC 8709)
;   cipher:   chacha20-poly1305@openssh.com
;   auth:     publickey, ssh-ed25519 only
;   channel:  one "session", one "exec" request, stdout + exit status
;
; The transport is a single pass over a small session table polled from the
; shell's idle loop, exactly like the share server, so no interrupt context or
; second task is involved. Packet sizes, session count and step deadlines are
; all bounded; malformed input closes the session.
;=======================================================================

SSH_PORT        equ 22
SSH_MAX_SESS    equ 4
SSH_RX_BUF      equ 2048
SSH_DEADLINE    equ 600                 ; ticks per handshake step
SSH_MAX_PACKET  equ 0x8000              ; 32 KB
SSH_CVER_MAX    equ 64                  ; client identification line
SSH_CKEX_MAX    equ 4096                ; bounded client KEXINIT payload
SSH_SKEX_MAX    equ 512                 ; our own KEXINIT payload
SSH_EXEC_OUT_MAX equ 256                ; exec reply output buffer

; Session states.
SSH_S_FREE      equ 0
SSH_S_VERSION   equ 1
SSH_S_KEXINIT   equ 2
SSH_S_ECDH      equ 3
SSH_S_NEWKEYS   equ 4
SSH_S_SERVICE   equ 5
SSH_S_AUTH      equ 6
SSH_S_EXEC      equ 7

; Session record offsets. The record holds the rx buffer inline so a packet
; split across polls is not lost, and the exchange-hash inputs (client
; version, client KEXINIT, our KEXINIT) inline so concurrent handshakes cannot
; cross-contaminate each other.
SSH_S_STATE     equ 0
SSH_S_SOCK      equ 4
SSH_S_DEADLINE  equ 8
SSH_S_RXLEN     equ 12
SSH_S_TX_SEQ_HI equ 16
SSH_S_TX_SEQ_LO equ 20
SSH_S_RX_SEQ_HI equ 24
SSH_S_RX_SEQ_LO equ 28
SSH_S_EPH_SK    equ 32
SSH_S_EPH_PK    equ 64
SSH_S_K         equ 96
SSH_S_H         equ 128
; chacha20-poly1305@openssh.com takes 64 bytes of key material per direction:
; the first 32 are the ChaCha20 main key (body + Poly1305 key derivation) and
; the second 32 are the separate length-field (header) key.
SSH_S_MAIN_C2S  equ 160
SSH_S_HDR_C2S   equ 192
SSH_S_MAIN_S2C  equ 224
SSH_S_HDR_S2C   equ 256
SSH_S_CVER      equ 288                ; SSH_CVER_MAX bytes
SSH_S_CVERLEN   equ 288 + SSH_CVER_MAX
SSH_S_CKEX      equ 356                ; SSH_CKEX_MAX bytes
SSH_S_CKEXLEN   equ 356 + SSH_CKEX_MAX
SSH_S_SKEX      equ 4456               ; SSH_SKEX_MAX bytes
SSH_S_SKEXLEN   equ 4456 + SSH_SKEX_MAX
SSH_S_RXBUF     equ 4972
SSH_S_SIZE      equ 4972 + SSH_RX_BUF

; SSH message numbers.
SSH_MSG_DISCONNECT       equ 1
SSH_MSG_IGNORE           equ 2
SSH_MSG_SERVICE_REQUEST  equ 5
SSH_MSG_SERVICE_ACCEPT   equ 6
SSH_MSG_KEXINIT          equ 20
SSH_MSG_NEWKEYS          equ 21
SSH_MSG_KEX_ECDH_INIT    equ 30
SSH_MSG_KEX_ECDH_REPLY   equ 31
SSH_MSG_USERAUTH_REQUEST equ 50
SSH_MSG_USERAUTH_FAILURE equ 51
SSH_MSG_USERAUTH_SUCCESS equ 52
SSH_MSG_USERAUTH_PK_OK   equ 60
SSH_MSG_CHANNEL_OPEN     equ 90
SSH_MSG_CHANNEL_OPEN_CONFIRMATION equ 91
SSH_MSG_CHANNEL_OPEN_FAILURE      equ 92
SSH_MSG_CHANNEL_DATA     equ 94
SSH_MSG_CHANNEL_EXTENDED_DATA equ 95
SSH_MSG_CHANNEL_EOF      equ 96
SSH_MSG_CHANNEL_CLOSE    equ 97
SSH_MSG_CHANNEL_REQUEST  equ 98
SSH_MSG_CHANNEL_SUCCESS  equ 99
SSH_MSG_CHANNEL_FAILURE  equ 100

; Server identification string (hashed without the trailing CRLF).
ssh_version_string: db "SSH-2.0-Mellivora_1.0", 13, 10
ssh_version_len:   equ ($ - ssh_version_string) - 2

; Algorithm name-lists.
ssh_kex_list:   db "curve25519-sha256,curve25519-sha256@libssh.org", 0
ssh_hk_list:    db "ssh-ed25519", 0
ssh_enc_list:   db "chacha20-poly1305@openssh.com", 0
ssh_comp_list:  db "none", 0
ssh_key_type_str: db "ssh-ed25519"
ssh_key_type_len: equ ($ - ssh_key_type_str)

; Host key material (derived from the Sett seed at KEX time; the seed itself
; lives in sshhost.inc).
ssh_host_pk: times 32 db 0
ssh_host_sk: times 64 db 0

; Buffers shared by the one-at-a-time session step.
ssh_tx_buf:    times SSH_MAX_PACKET db 0
ssh_hash_buf:  times SSH_MAX_PACKET db 0
ssh_my_kexinit_cookie: times 16 db 0

ssh_session_table: times SSH_MAX_SESS * SSH_S_SIZE db 0
ssh_listen_idx: dd -1
ssh_enabled:    db 0

;-----------------------------------------------------------------------
; cmd_ssh - the shell command: `ssh start | stop | status`
;
; The listener is off by default. `ssh start` refuses to run when the crypto
; module is absent, because the server cannot complete a handshake without it.
;-----------------------------------------------------------------------
cmd_ssh:
        pushad
        call skip_spaces
        cmp byte [esi], 0
        je .cs_usage
        mov edi, ssh_start_word
        call str_starts_with
        jc .cs_start
        mov edi, ssh_stop_word
        call str_starts_with
        jc .cs_stop
        mov edi, ssh_status_word
        call str_starts_with
        jc .cs_status
        mov edi, ssh_key_word
        call str_starts_with
        jc .cs_key
.cs_usage:
        mov esi, ssh_usage_str
        call vga_print
        popad
        ret
.cs_key:
        call skip_spaces
        cmp byte [esi], 0
        je .cs_key_usage
        mov edi, ssh_key_add_word
        call str_starts_with
        jc .cs_key_add
        mov edi, ssh_key_list_word
        call str_starts_with
        jc .cs_key_list
        mov edi, ssh_key_clear_word
        call str_starts_with
        jc .cs_key_clear
.cs_key_usage:
        mov esi, ssh_key_usage_str
        call vga_print
        popad
        ret
.cs_key_add:
        call ssh_parse_hex_key
        jc .cs_key_badhex
        call ssh_authkeys_add
        jc .cs_key_full
        mov esi, ssh_key_added_str
        call vga_print
        popad
        ret
.cs_key_list:
        call ssh_authkeys_list
        popad
        ret
.cs_key_clear:
        call ssh_authkeys_clear
        mov esi, ssh_key_cleared_str
        call vga_print
        popad
        ret
.cs_key_full:
        mov esi, ssh_key_full_str
        call vga_print
        popad
        ret
.cs_key_badhex:
        mov esi, ssh_key_badhex_str
        call vga_print
        popad
        ret
.cs_start:
        cmp byte [cmod_ready], 0
        je .cs_no_cmod
        mov byte [ssh_enabled], 1
        mov esi, ssh_started_str
        call vga_print
        popad
        ret
.cs_stop:
        mov byte [ssh_enabled], 0
        call ssh_shutdown
        mov esi, ssh_stopped_str
        call vga_print
        popad
        ret
.cs_status:
        cmp byte [ssh_enabled], 0
        je .cs_status_off
        mov esi, ssh_status_on_str
        call vga_print
        popad
        ret
.cs_status_off:
        mov esi, ssh_status_off_str
        call vga_print
        popad
        ret
.cs_no_cmod:
        mov esi, ssh_no_cmod_str
        call vga_print
        popad
        ret

ssh_start_word:  db "start", 0
ssh_stop_word:   db "stop", 0
ssh_status_word: db "status", 0
ssh_usage_str:   db "usage: ssh start | stop | status | key add|list|clear", 10, 0
ssh_started_str: db "ssh: listening on tcp/22", 10, 0
ssh_stopped_str: db "ssh: stopped", 10, 0
ssh_status_on_str:  db "ssh: running on tcp/22", 10, 0
ssh_status_off_str: db "ssh: off", 10, 0
ssh_no_cmod_str: db "ssh: crypto module absent; cannot start", 10, 0

; ssh_shutdown - close the listener and every active session
;-----------------------------------------------------------------------
ssh_shutdown:
        pushad
        mov eax, [ssh_listen_idx]
        cmp eax, -1
        je .sd_no_listen
        call sock_close
        mov dword [ssh_listen_idx], -1
.sd_no_listen:
        mov edi, ssh_session_table
        xor ecx, ecx
.sd_loop:
        cmp ecx, SSH_MAX_SESS
        jge .sd_done
        cmp dword [edi + SSH_S_STATE], SSH_S_FREE
        je .sd_next
        call ssh_session_free
.sd_next:
        add edi, SSH_S_SIZE
        inc ecx
        jmp .sd_loop
.sd_done:
        popad
        ret

;-----------------------------------------------------------------------
; Wire helpers. EDI is the output cursor; each helper advances it.
;-----------------------------------------------------------------------

; ssh_put_u32 - store EAX big-endian at [EDI], advance EDI by 4
ssh_put_u32:
        bswap eax
        stosd
        ret

; ssh_put_byte - store AL at [EDI], advance EDI by 1
ssh_put_byte:
        stosb
        ret

; ssh_put_bytes - append ECX bytes from ESI, advance EDI
ssh_put_bytes:
        cld
        rep movsb
        ret

; ssh_put_string - append uint32 length + ECX bytes from ESI, advance EDI
ssh_put_string:
        mov eax, ecx
        call ssh_put_u32
        call ssh_put_bytes
        ret

;-----------------------------------------------------------------------
; ssh_server_poll - accept and advance every session, one pass
;-----------------------------------------------------------------------
ssh_server_poll:
        pushad
        cmp byte [ssh_enabled], 0
        je .ssp_done
        call tcp_flush_all_pending
        call ssh_listener
        cmp eax, -1
        je .ssp_serve

        call ssh_accept
        cmp eax, -1
        je .ssp_serve
        mov [.ssp_new], eax
        mov edi, ssh_session_table
        xor ecx, ecx
.ssp_slot:
        cmp ecx, SSH_MAX_SESS
        jge .ssp_reject
        cmp dword [edi + SSH_S_STATE], SSH_S_FREE
        je .ssp_slot_ok
        add edi, SSH_S_SIZE
        inc ecx
        jmp .ssp_slot
.ssp_slot_ok:
        mov dword [edi + SSH_S_STATE], SSH_S_VERSION
        mov eax, [.ssp_new]
        mov [edi + SSH_S_SOCK], eax
        mov dword [edi + SSH_S_RXLEN], 0
        mov dword [edi + SSH_S_TX_SEQ_HI], 0
        mov dword [edi + SSH_S_TX_SEQ_LO], 0
        mov dword [edi + SSH_S_RX_SEQ_HI], 0
        mov dword [edi + SSH_S_RX_SEQ_LO], 0
        mov eax, [tick_count]
        add eax, SSH_DEADLINE
        mov [edi + SSH_S_DEADLINE], eax
        push edi
        mov eax, [edi + SSH_S_SOCK]
        imul eax, SOCK_SIZE
        lea ebp, [net_sock_table + eax]
        mov esi, ssh_version_string
        mov ecx, ssh_version_len + 2
        call tcp_send_data
        pop edi
        jmp .ssp_serve

.ssp_reject:
        mov eax, [.ssp_new]
        call sock_close

.ssp_serve:
        mov edi, ssh_session_table
        xor ecx, ecx
.ssp_loop:
        cmp ecx, SSH_MAX_SESS
        jge .ssp_done
        cmp dword [edi + SSH_S_STATE], SSH_S_FREE
        je .ssp_next
        mov eax, [tick_count]
        cmp eax, [edi + SSH_S_DEADLINE]
        ja .ssp_timeout
        call ssh_session_step
        jmp .ssp_next
.ssp_timeout:
        call ssh_session_free
.ssp_next:
        add edi, SSH_S_SIZE
        inc ecx
        jmp .ssp_loop
.ssp_done:
        popad
        ret
.ssp_new: dd 0

;-----------------------------------------------------------------------
; ssh_listener / ssh_accept - the listening socket, as in share.inc
;-----------------------------------------------------------------------
ssh_listener:
        pushad
        mov eax, [ssh_listen_idx]
        cmp eax, -1
        jne .sl_have
        mov eax, SOCK_TCP
        call sock_alloc
        cmp eax, -1
        je .sl_fail
        mov [ssh_listen_idx], eax
        imul eax, SOCK_SIZE
        lea ebp, [net_sock_table + eax]
        mov word [ebp + SOCK_LOCAL_PORT], SSH_PORT
        mov dword [ebp + SOCK_STATE], TCP_LISTEN
.sl_have:
        mov eax, [ssh_listen_idx]
        popad
        ret
.sl_fail:
        popad
        mov eax, -1
        ret

ssh_accept:
        pushad
        mov eax, [ssh_listen_idx]
        cmp eax, -1
        je .sa_none
        mov [.sa_parent], eax
        mov edi, net_sock_table
        xor ecx, ecx
.sa_scan:
        cmp ecx, MAX_SOCKETS
        jge .sa_none
        cmp dword [edi + SOCK_TYPE], SOCK_TCP
        jne .sa_next
        mov eax, [edi + SOCK_PARENT]
        cmp eax, [.sa_parent]
        jne .sa_next
        cmp dword [edi + SOCK_STATE], TCP_ESTABLISHED
        je .sa_found
.sa_next:
        add edi, SOCK_SIZE
        inc ecx
        jmp .sa_scan
.sa_found:
        mov dword [edi + SOCK_PARENT], -1
        mov [esp + 28], ecx
        popad
        ret
.sa_none:
        popad
        mov eax, -1
        ret
.sa_parent: dd 0

;-----------------------------------------------------------------------
; ssh_session_free - close the socket and release the slot
;-----------------------------------------------------------------------
ssh_session_free:
        pushad
        mov eax, [edi + SSH_S_SOCK]
        cmp eax, -1
        je .sf_no_sock
        call sock_close
.sf_no_sock:
        mov dword [edi + SSH_S_STATE], SSH_S_FREE
        mov dword [edi + SSH_S_SOCK], -1
        popad
        ret

;-----------------------------------------------------------------------
; ssh_session_step - advance one session by one state transition
;   In : EDI = session record
;-----------------------------------------------------------------------
ssh_session_step:
        pushad
        ; A peer that disconnects mid-handshake (e.g. a refused key or host
        ; key) leaves the session parked in a state that never advances. The
        ; only thing that reclaimed those slots was the handshake deadline,
        ; which exhausts all SSH_MAX_SESS slots under rapid connects and makes
        ; the next client get "connection closed". Drop such sessions as soon
        ; as the socket is no longer established. The exec phase is excluded
        ; because the client legitimately half-closes after its last packet
        ; and the server still has the exit-status/close exchange to finish.
        mov eax, [edi + SSH_S_STATE]
        cmp eax, SSH_S_EXEC
        je .step_alive
        mov eax, [edi + SSH_S_SOCK]
        cmp eax, -1
        je .step_free
        imul eax, SOCK_SIZE
        lea ebp, [net_sock_table + eax]
        cmp dword [ebp + SOCK_STATE], TCP_ESTABLISHED
        jne .step_free
.step_alive:
        mov eax, [edi + SSH_S_STATE]
        cmp eax, SSH_S_VERSION
        je .step_version
        cmp eax, SSH_S_KEXINIT
        je .step_kexinit
        cmp eax, SSH_S_ECDH
        je .step_ecdh
        cmp eax, SSH_S_NEWKEYS
        je .step_newkeys
        cmp eax, SSH_S_SERVICE
        je .step_service
        cmp eax, SSH_S_AUTH
        je .step_auth
        cmp eax, SSH_S_EXEC
        je .step_exec
        jmp .step_done

.step_version:
        call ssh_fill
        call ssh_read_version
        jc .step_done
        call ssh_send_kexinit
        mov dword [edi + SSH_S_STATE], SSH_S_KEXINIT
        mov eax, [tick_count]
        add eax, SSH_DEADLINE
        mov [edi + SSH_S_DEADLINE], eax
        jmp .step_done

.step_kexinit:
        call ssh_fill
        call ssh_read_kexinit
        jc .step_done
        mov dword [edi + SSH_S_STATE], SSH_S_ECDH
        mov eax, [tick_count]
        add eax, SSH_DEADLINE
        mov [edi + SSH_S_DEADLINE], eax
        jmp .step_done

.step_ecdh:
        call ssh_fill
        call ssh_do_kex
        jc .step_done
        mov dword [edi + SSH_S_STATE], SSH_S_NEWKEYS
        mov eax, [tick_count]
        add eax, SSH_DEADLINE
        mov [edi + SSH_S_DEADLINE], eax
        jmp .step_done

.step_newkeys:
        call ssh_fill
        call ssh_read_newkeys
        jc .step_done
        mov dword [edi + SSH_S_STATE], SSH_S_SERVICE
        mov eax, [tick_count]
        add eax, SSH_DEADLINE
        mov [edi + SSH_S_DEADLINE], eax
        jmp .step_done

.step_service:
        call ssh_fill
        call ssh_read_service
        jc .step_done
        mov dword [edi + SSH_S_STATE], SSH_S_AUTH
        mov eax, [tick_count]
        add eax, SSH_DEADLINE
        mov [edi + SSH_S_DEADLINE], eax
        jmp .step_done

.step_auth:
        call ssh_fill
        call ssh_do_auth
        jc .step_done

.step_exec:
        call ssh_fill
        call ssh_do_exec
        jc .step_done

.step_done:
        popad
        ret

.step_free:
        call ssh_session_free
        popad
        ret

;-----------------------------------------------------------------------
; ssh_fill - drain the socket into the session rx buffer
;   In : EDI = session record
;   Out: EAX = bytes added
;-----------------------------------------------------------------------
ssh_fill:
        pushad
        mov [.sf_sess], edi
        mov eax, [edi + SSH_S_SOCK]
        imul eax, SOCK_SIZE
        lea ebp, [net_sock_table + eax]
        mov edx, [edi + SSH_S_RXLEN]
        cmp edx, SSH_RX_BUF
        jae .sf_full
        lea edi, [edi + SSH_S_RXBUF]
        add edi, edx
        mov ecx, SSH_RX_BUF
        sub ecx, edx
        mov edx, ecx
        call share_drain                 ; EAX = bytes moved
        mov edi, [.sf_sess]
        add [edi + SSH_S_RXLEN], eax
        mov [esp + 28], eax
        popad
        ret
.sf_full:
        popad
        xor eax, eax
        ret
.sf_sess: dd 0

;-----------------------------------------------------------------------
; ssh_rx_consume - drop ECX bytes from the front of the rx buffer
;   In : EDI = session record, ECX = count
;-----------------------------------------------------------------------
ssh_rx_consume:
        pushad
        mov eax, [edi + SSH_S_RXLEN]
        sub eax, ecx
        jc .src_bad                     ; more than we have: drop everything
        jz .src_empty
        push eax                        ; new length
        lea esi, [edi + SSH_S_RXBUF]
        add esi, ecx
        push edi
        lea edi, [edi + SSH_S_RXBUF]
        mov ecx, eax
        cld
        rep movsb
        pop edi
        pop eax
        mov [edi + SSH_S_RXLEN], eax
        popad
        ret
.src_empty:
.src_bad:
        mov dword [edi + SSH_S_RXLEN], 0
        popad
        ret

;-----------------------------------------------------------------------
; Packet helpers. Payloads include the type byte and land in ssh_tx_buf;
; ssh_payload_len records their size.
;-----------------------------------------------------------------------
ssh_payload_len: dd 0

; ssh_send_plain - send a plaintext binary packet
;   In : EDI = session record, AL = type, ESI = payload AFTER type, ECX = payload length (excluding type)
;-----------------------------------------------------------------------
ssh_send_plain:
        pushad
        mov [.sp_sess], edi
        mov [.sp_type], al
        mov [.sp_pay], esi
        mov [.sp_plen], ecx

        ; padding: total (4 + 1 + plen + 1 + pad) is multiple of 8.
        ; The +1 is the type byte, folded into the payload below.
        mov eax, ecx
        add eax, 1                       ; include type byte in payload length
        mov ecx, eax
        mov eax, 3
        sub eax, ecx
        and eax, 7
        cmp eax, 4
        jae .sp_pad_ok
        add eax, 8
.sp_pad_ok:
        mov [.sp_pad], eax

        ; packet_length = padding_len(1) + type(1) + plen + pad
        mov eax, [.sp_plen]
        add eax, 2
        add eax, [.sp_pad]
        mov [.sp_pktlen], eax

        mov edi, ssh_tx_buf
        mov eax, [.sp_pktlen]
        call ssh_put_u32                  ; packet_length
        mov eax, [.sp_pad]
        call ssh_put_byte                 ; padding_length
        mov al, [.sp_type]
        call ssh_put_byte                 ; type byte
        mov esi, [.sp_pay]
        mov ecx, [.sp_plen]
        call ssh_put_bytes                ; payload
        ; cursor is now ssh_tx_buf + 6 + plen; fill random padding
        mov ecx, [.sp_pad]
        call ssh_pad_random

        ; transmit
        mov edi, [.sp_sess]
        mov eax, [edi + SSH_S_SOCK]
        imul eax, SOCK_SIZE
        lea ebp, [net_sock_table + eax]
        mov ecx, [.sp_pktlen]
        add ecx, 4
        mov esi, ssh_tx_buf
        call tcp_send_data

        ; The sequence number counts every packet and is NOT reset after
        ; NEWKEYS (that only happens with the strict-KEX extension, which we
        ; do not offer), so bump it here for the plaintext phase.
        mov edi, [.sp_sess]
        lea edi, [edi + SSH_S_TX_SEQ_HI]
        call ssh_seq_bump
        popad
        ret
.sp_sess:  dd 0
.sp_type:  db 0
.sp_pay:   dd 0
.sp_plen:  dd 0
.sp_pad:   dd 0
.sp_pktlen: dd 0

; ssh_pad_random - fill EDI with ECX random bytes
ssh_pad_random:
        pushad
        call rng_bytes
        popad
        ret

; ssh_read_plain_packet - read one plaintext packet if complete
;   In : EDI = session record
;   Out: CF=0 and ssh_payload_len set when a packet was read; CF=1 if more
;        data is needed or the peer closed.
;-----------------------------------------------------------------------
ssh_read_plain_packet:
        pushad
        mov [.rpp_sess], edi
        mov eax, [edi + SSH_S_RXLEN]
        cmp eax, 4
        jb .rpp_more
        lea esi, [edi + SSH_S_RXBUF]
        movzx eax, byte [esi]
        shl eax, 24
        movzx ecx, byte [esi + 1]
        shl ecx, 16
        or eax, ecx
        movzx ecx, byte [esi + 2]
        shl ecx, 8
        or eax, ecx
        movzx ecx, byte [esi + 3]
        or eax, ecx
        mov [.rpp_pktlen], eax
        cmp eax, SSH_MAX_PACKET
        ja .rpp_bad
        cmp eax, 5
        jb .rpp_bad
        mov ecx, [edi + SSH_S_RXLEN]
        sub ecx, 4
        cmp ecx, eax
        jb .rpp_more
        ; have a full packet
        movzx eax, byte [esi + 4]        ; padding_length
        cmp eax, 4
        jb .rpp_bad
        mov [.rpp_pad], eax
        ; payload_len = packet_length - padding_length - 1
        mov ecx, [.rpp_pktlen]
        sub ecx, eax
        sub ecx, 1
        jc .rpp_bad
        ; copy payload to ssh_tx_buf
        mov [ssh_payload_len], ecx
        push esi
        lea esi, [esi + 5]               ; skip length(4) + padding_length(1)
        mov edi, ssh_tx_buf
        cld
        rep movsb
        pop esi
        ; consume 4 + packet_length
        mov edi, [.rpp_sess]
        mov ecx, [.rpp_pktlen]
        add ecx, 4
        call ssh_rx_consume
        ; bump the rx sequence number (see ssh_send_plain: it is not reset
        ; after NEWKEYS without the strict-KEX extension).
        mov edi, [.rpp_sess]
        lea edi, [edi + SSH_S_RX_SEQ_HI]
        call ssh_seq_bump
        xor eax, eax
        mov [esp + 28], eax              ; return 0 (CF clear)
        popad
        clc
        ret
.rpp_bad:
        mov edi, [.rpp_sess]
        call ssh_session_free
        jmp .rpp_more
.rpp_more:
        mov dword [esp + 28], 1          ; return 1 (CF set)
        popad
        stc
        ret
.rpp_sess: dd 0
.rpp_pktlen: dd 0
.rpp_pad: dd 0

; ssh_seq_bump - increment the 64-bit sequence at EDI (HI then LO)
;   In : EDI = pointer to TX or RX seq (HI dword followed by LO dword)
ssh_seq_bump:
        inc dword [edi + 4]
        jnz .sb_done
        inc dword [edi + 0]
.sb_done:
        ret

; ssh_send_enc - send an encrypted (chacha20-poly1305@openssh.com) packet
;
; OpenSSH's chacha20-poly1305@openssh.com is NOT the IETF AEAD: the nonce is
; the 64-bit sequence number, the 4-byte length is encrypted with a separate
; header key (counter 0), the body is encrypted with the main key (counter 1),
; and the Poly1305 tag (keyed from the main key's counter-0 keystream) covers
; the encrypted length plus the encrypted body.
;   In : EDI = session record, AL = type, ESI = payload, ECX = payload length
;-----------------------------------------------------------------------
ssh_send_enc:
        pushad
        mov [.se_sess], edi
        mov [.se_type], al
        mov [.se_pay], esi
        mov [.se_plen], ecx

        ; padding: the AEAD packet_length excludes the 4-byte header and the
        ; 16-byte tag. OpenSSH computes len = (4+1+1+plen) - 4 = 2 + plen and
        ; padlen = 8 - (len % 8) with a 4-byte minimum, which is (6 - plen) & 7.
        mov eax, 6
        sub eax, ecx
        and eax, 7
        cmp eax, 4
        jae .se_pad_ok
        add eax, 8
.se_pad_ok:
        mov [.se_pad], eax

        ; encrypted body length = 1(padlen) + 1(type) + plen + pad.
        ; The packet_length field carries this body length: the 16-byte tag is
        ; not counted in it (RFC 4253 + OpenSSH's send2_wrapped).
        mov eax, [.se_plen]
        add eax, 2
        add eax, [.se_pad]
        mov [.se_enc_len], eax
        mov [.se_pktlen], eax

        ; Build plaintext body: padding_len(1) + type(1) + payload + padding.
        ; Built directly at ssh_tx_buf+4 so the payload (which callers place in
        ; ssh_hash_buf) is never overwritten by an overlapping copy.
        mov edi, ssh_tx_buf + 4
        mov eax, [.se_pad]
        call ssh_put_byte
        mov al, [.se_type]
        call ssh_put_byte
        mov esi, [.se_pay]
        mov ecx, [.se_plen]
        call ssh_put_bytes
        mov ecx, [.se_pad]
        call ssh_pad_random

        ; seq8 = tx seq, big-endian.
        mov edi, [.se_sess]
        mov eax, [edi + SSH_S_TX_SEQ_HI]
        bswap eax
        mov [ssh_seq8 + 0], eax
        mov eax, [edi + SSH_S_TX_SEQ_LO]
        bswap eax
        mov [ssh_seq8 + 4], eax

        ; poly_key = ChaCha20 main-key keystream (counter 0), first 32 bytes.
        mov dword [ssh_xor_blk + 0], ssh_poly_key     ; out
        mov dword [ssh_xor_blk + 4], ssh_zero32       ; in (all zero)
        mov dword [ssh_xor_blk + 8], 32
        mov dword [ssh_xor_blk + 12], ssh_seq8
        mov dword [ssh_xor_blk + 16], 0               ; ic = 0
        lea eax, [edi + SSH_S_MAIN_S2C]
        mov dword [ssh_xor_blk + 20], eax
        mov edi, ssh_xor_blk
        call cmod_chacha20_xor_ic
        test eax, eax
        jnz .se_fail

        ; header_enc = packet_length (big-endian) XOR header-key keystream
        ; (counter 0). The header key is the second 32 bytes of key material,
        ; distinct from the main key used for the body and Poly1305 key.
        mov eax, [.se_pktlen]
        bswap eax
        mov [ssh_len_field], eax
        mov dword [ssh_xor_blk + 0], ssh_tx_buf + 0    ; out = header_enc
        mov dword [ssh_xor_blk + 4], ssh_len_field     ; in  = length, big-endian
        mov dword [ssh_xor_blk + 8], 4
        mov dword [ssh_xor_blk + 12], ssh_seq8
        mov dword [ssh_xor_blk + 16], 0                ; ic = 0
        mov edi, [.se_sess]
        lea eax, [edi + SSH_S_HDR_S2C]
        mov dword [ssh_xor_blk + 20], eax
        mov edi, ssh_xor_blk
        call cmod_chacha20_xor_ic
        test eax, eax
        jnz .se_fail

        ; body_enc = plaintext body XOR ChaCha20 main-key keystream (counter 1),
        ; encrypted in place at ssh_tx_buf+4.
        mov dword [ssh_xor_blk + 0], ssh_tx_buf + 4    ; out (in place)
        mov dword [ssh_xor_blk + 4], ssh_tx_buf + 4    ; in  (same buffer)
        mov eax, [.se_enc_len]
        mov dword [ssh_xor_blk + 8], eax
        mov dword [ssh_xor_blk + 12], ssh_seq8
        mov dword [ssh_xor_blk + 16], 1                ; ic = 1
        mov edi, [.se_sess]
        lea eax, [edi + SSH_S_MAIN_S2C]
        mov dword [ssh_xor_blk + 20], eax
        mov edi, ssh_xor_blk
        call cmod_chacha20_xor_ic
        test eax, eax
        jnz .se_fail

        ; tag = Poly1305(header_enc || body_enc, poly_key), written just past
        ; the encrypted body in ssh_tx_buf.
        mov edi, ssh_tx_buf
        add edi, 4
        add edi, [.se_enc_len]
        mov esi, ssh_tx_buf
        mov ecx, [.se_enc_len]
        add ecx, 4
        mov edx, ssh_poly_key
        call cmod_poly1305
        test eax, eax
        jnz .se_fail

        ; Transmit header_enc(4) + body_enc(enc_len) + tag(16).
        mov eax, [.se_enc_len]
        add eax, 4
        add eax, 16
        mov ecx, eax
        mov esi, ssh_tx_buf
        mov edi, [.se_sess]
        mov eax, [edi + SSH_S_SOCK]
        imul eax, SOCK_SIZE
        lea ebp, [net_sock_table + eax]
        call tcp_send_data

        ; bump tx seq
        mov edi, [.se_sess]
        lea edi, [edi + SSH_S_TX_SEQ_HI]
        call ssh_seq_bump
        popad
        ret
.se_fail:
        mov edi, [.se_sess]
        call ssh_session_free
        popad
        ret
.se_sess: dd 0
.se_type: db 0
.se_pay:  dd 0
.se_plen: dd 0
.se_pad:  dd 0
.se_enc_len: dd 0
.se_pktlen: dd 0

; Shared crypto scratch for the one-at-a-time session step.
ssh_seq8:      times 8 db 0      ; 8-byte big-endian sequence number (nonce)
ssh_poly_key:  times 32 db 0     ; counter-0 keystream -> Poly1305 key
ssh_zero32:    times 32 db 0     ; constant-zero input for keystream derivation
ssh_xor_blk:   times 6 dd 0      ; cmod_chacha20_xor_ic argument block
ssh_tag:       times 16 db 0     ; computed Poly1305 tag scratch
ssh_len_field: times 4 db 0

; ssh_read_enc_packet - read and decrypt one packet if complete
;   In : EDI = session record
;   Out: CF=0 and ssh_payload_len set; CF=1 if more data needed
;-----------------------------------------------------------------------
ssh_read_enc_packet:
        pushad
        mov [.rep_sess], edi
        mov eax, [edi + SSH_S_RXLEN]
        cmp eax, 4
        jb .rep_more
        lea esi, [edi + SSH_S_RXBUF]     ; ESI = encrypted length field

        ; seq8 = rx seq, big-endian.
        mov eax, [edi + SSH_S_RX_SEQ_HI]
        bswap eax
        mov [ssh_seq8 + 0], eax
        mov eax, [edi + SSH_S_RX_SEQ_LO]
        bswap eax
        mov [ssh_seq8 + 4], eax

        ; poly_key = ChaCha20 main-key keystream (counter 0), first 32 bytes.
        mov dword [ssh_xor_blk + 0], ssh_poly_key
        mov dword [ssh_xor_blk + 4], ssh_zero32
        mov dword [ssh_xor_blk + 8], 32
        mov dword [ssh_xor_blk + 12], ssh_seq8
        mov dword [ssh_xor_blk + 16], 0               ; ic = 0
        lea eax, [edi + SSH_S_MAIN_C2S]
        mov dword [ssh_xor_blk + 20], eax
        mov edi, ssh_xor_blk
        call cmod_chacha20_xor_ic
        test eax, eax
        jnz .rep_bad

        ; packet_length = header_enc XOR header-key keystream (counter 0).
        ; The length field uses the second 32 bytes of key material, not the
        ; main key used for the body and Poly1305 key.
        mov dword [ssh_xor_blk + 0], ssh_len_field
        mov dword [ssh_xor_blk + 4], esi               ; in  = header_enc
        mov dword [ssh_xor_blk + 8], 4
        mov dword [ssh_xor_blk + 12], ssh_seq8
        mov dword [ssh_xor_blk + 16], 0                ; ic = 0
        mov edi, [.rep_sess]
        lea eax, [edi + SSH_S_HDR_C2S]
        mov dword [ssh_xor_blk + 20], eax
        mov edi, ssh_xor_blk
        call cmod_chacha20_xor_ic
        test eax, eax
        jnz .rep_bad

        mov eax, [ssh_len_field]
        bswap eax
        mov [.rep_pktlen], eax
        cmp eax, SSH_MAX_PACKET
        ja .rep_bad
        cmp eax, 6
        jb .rep_bad

        ; Need 4 + packet_length + 16 (tag) bytes total.
        mov edi, [.rep_sess]
        mov ecx, [edi + SSH_S_RXLEN]
        sub ecx, 4
        cmp ecx, eax
        jb .rep_more
        sub ecx, 16
        jb .rep_more

        ; Body ciphertext length = packet_length (the tag is not counted in
        ; the length field).
        mov eax, [.rep_pktlen]
        mov [.rep_bodylen], eax

        ; Verify Poly1305 over header_enc(4) || body_enc(bodylen). The
        ; received tag sits at rxbuf + 4 + bodylen.
        mov edi, ssh_tag
        mov esi, [.rep_sess]
        lea esi, [esi + SSH_S_RXBUF]
        mov ecx, [.rep_bodylen]
        add ecx, 4                       ; 4 + bodylen
        mov edx, ssh_poly_key
        call cmod_poly1305
        test eax, eax
        jnz .rep_bad

        ; Constant-time compare of computed vs received tag.
        mov eax, [.rep_sess]
        lea esi, [eax + SSH_S_RXBUF]
        add esi, 4
        add esi, [.rep_bodylen]          ; ESI = received tag
        mov edi, ssh_tag
        xor edx, edx
        mov ecx, 16
.rep_tag_cmp:
        mov al, [esi + ecx - 1]
        xor al, [edi + ecx - 1]
        or dl, al
        loop .rep_tag_cmp
        test dl, dl
        jnz .rep_bad

        ; Decrypt body: body = body_enc XOR ChaCha20 main-key keystream
        ; (counter 1).
        mov dword [ssh_xor_blk + 0], ssh_hash_buf
        mov esi, [.rep_sess]
        lea esi, [esi + SSH_S_RXBUF]
        add esi, 4
        mov dword [ssh_xor_blk + 4], esi
        mov eax, [.rep_bodylen]
        mov dword [ssh_xor_blk + 8], eax
        mov dword [ssh_xor_blk + 12], ssh_seq8
        mov dword [ssh_xor_blk + 16], 1               ; ic = 1
        mov esi, [.rep_sess]
        lea eax, [esi + SSH_S_MAIN_C2S]
        mov dword [ssh_xor_blk + 20], eax
        mov edi, ssh_xor_blk
        call cmod_chacha20_xor_ic
        test eax, eax
        jnz .rep_bad

        ; plaintext body = padding_len(1) + payload + padding
        movzx eax, byte [ssh_hash_buf + 0]
        cmp eax, 4
        jb .rep_bad
        mov [.rep_pad], eax
        mov ecx, [.rep_bodylen]
        sub ecx, 1                        ; drop padding_len byte
        sub ecx, eax                      ; drop padding
        jc .rep_bad
        mov [ssh_payload_len], ecx
        lea esi, [ssh_hash_buf + 1]
        mov edi, ssh_tx_buf
        cld
        rep movsb
        ; consume 4 + packet_length + 16 (tag) and bump rx seq
        mov edi, [.rep_sess]
        mov ecx, [.rep_pktlen]
        add ecx, 4
        add ecx, 16
        call ssh_rx_consume
        mov edi, [.rep_sess]
        lea edi, [edi + SSH_S_RX_SEQ_HI]
        call ssh_seq_bump
        xor eax, eax
        mov [esp + 28], eax
        popad
        clc
        ret
.rep_bad:
        mov edi, [.rep_sess]
        call ssh_session_free
        jmp .rep_more
.rep_more:
        mov dword [esp + 28], 1
        popad
        stc
        ret
.rep_sess: dd 0
.rep_pktlen: dd 0
.rep_pad: dd 0
.rep_bodylen: dd 0

;-----------------------------------------------------------------------
; ssh_mac_list - the empty MAC name-list (AEAD needs none)
;-----------------------------------------------------------------------
ssh_mac_list: db 0

; ssh_put_name_list - append a NUL-terminated comma list as a string
;   In : ESI = list
;-----------------------------------------------------------------------
ssh_put_name_list:
        push esi
        xor ecx, ecx
.pnl_len:
        cmp byte [esi + ecx], 0
        je .pnl_have
        inc ecx
        jmp .pnl_len
.pnl_have:
        mov eax, ecx
        call ssh_put_u32
        mov esi, [esp]
        call ssh_put_bytes
        pop esi
        ret

;-----------------------------------------------------------------------
; ssh_read_version - read the client identification line
;   Out: CF=0 when the line is complete (stored in the session's V_C slot)
;-----------------------------------------------------------------------
ssh_read_version:
        pushad
        mov [.rv_sess], edi
        mov ecx, [edi + SSH_S_RXLEN]
        lea esi, [edi + SSH_S_RXBUF]
        xor edx, edx
.rv_scan:
        cmp edx, ecx
        jge .rv_more
        cmp byte [esi + edx], 10
        je .rv_found
        inc edx
        jmp .rv_scan
.rv_found:
        mov eax, edx
        cmp eax, 0
        jle .rv_bad
        cmp byte [esi + eax - 1], 13
        jne .rv_no_cr
        dec eax
.rv_no_cr:
        cmp eax, 64
        jae .rv_bad
        mov edi, [.rv_sess]
        mov [edi + SSH_S_CVERLEN], eax
        mov ecx, eax
        lea edi, [edi + SSH_S_CVER]
        cld
        rep movsb
        mov edi, [.rv_sess]
        mov ecx, edx
        inc ecx                          ; drop the LF too
        call ssh_rx_consume
        xor eax, eax
        mov [esp + 28], eax
        popad
        clc
        ret
.rv_more:
        mov dword [esp + 28], 1
        popad
        stc
        ret
.rv_bad:
        mov edi, [.rv_sess]
        call ssh_session_free
        mov dword [esp + 28], 1
        popad
        stc
        ret
.rv_sess: dd 0

;-----------------------------------------------------------------------
; ssh_send_kexinit - build and send our KEXINIT
;-----------------------------------------------------------------------
ssh_send_kexinit:
        pushad
        mov [.sk_sess], edi
        mov edi, ssh_my_kexinit_cookie
        mov ecx, 16
        call rng_bytes

        ; Build our KEXINIT into the session's own I_S slot so concurrent
        ; handshakes do not cross-contaminate the exchange hash.
        mov edi, [.sk_sess]
        lea edi, [edi + SSH_S_SKEX]
        mov esi, ssh_my_kexinit_cookie
        mov ecx, 16
        call ssh_put_bytes
        mov esi, ssh_kex_list
        call ssh_put_name_list
        mov esi, ssh_hk_list
        call ssh_put_name_list
        mov esi, ssh_enc_list
        call ssh_put_name_list
        mov esi, ssh_enc_list
        call ssh_put_name_list
        mov esi, ssh_mac_list
        call ssh_put_name_list
        mov esi, ssh_mac_list
        call ssh_put_name_list
        mov esi, ssh_comp_list
        call ssh_put_name_list
        mov esi, ssh_comp_list
        call ssh_put_name_list
        mov esi, ssh_mac_list
        call ssh_put_name_list
        mov esi, ssh_mac_list
        call ssh_put_name_list
        xor eax, eax
        call ssh_put_byte                 ; first_kex_packet_follows = false
        call ssh_put_u32                  ; reserved = 0

        mov eax, edi
        mov ebx, [.sk_sess]
        sub eax, ebx
        sub eax, SSH_S_SKEX
        mov [ebx + SSH_S_SKEXLEN], eax

        mov edi, ebx
        mov al, SSH_MSG_KEXINIT
        lea esi, [ebx + SSH_S_SKEX]
        mov ecx, [ebx + SSH_S_SKEXLEN]
        call ssh_send_plain
        popad
        ret
.sk_sess: dd 0

;-----------------------------------------------------------------------
; ssh_read_kexinit - read the client KEXINIT and keep its payload (I_C)
;   Out: CF=0 when complete
;-----------------------------------------------------------------------
ssh_read_kexinit:
        pushad
        mov [.rk_sess], edi
        call ssh_read_plain_packet
        jc .rk_done
        cmp byte [ssh_tx_buf], SSH_MSG_KEXINIT
        jne .rk_bad
        mov ecx, [ssh_payload_len]
        cmp ecx, 1
        jb .rk_bad
        dec ecx
        cmp ecx, SSH_CKEX_MAX
        jae .rk_bad
        mov edi, [.rk_sess]
        mov [edi + SSH_S_CKEXLEN], ecx
        lea esi, [ssh_tx_buf + 1]
        lea edi, [edi + SSH_S_CKEX]
        cld
        rep movsb
        xor eax, eax
        mov [esp + 28], eax
        popad
        clc
        ret
.rk_bad:
        mov edi, [.rk_sess]
        call ssh_session_free
.rk_done:
        mov dword [esp + 28], 1
        popad
        stc
        ret
.rk_sess: dd 0

;-----------------------------------------------------------------------
; ssh_do_kex - the curve25519-sha256 exchange
;   Out: CF=0 on success (NEWKEYS sent, keys derived)
;-----------------------------------------------------------------------
ssh_do_kex:
        pushad
        mov [.kx_sess], edi
        mov [ssh_cur_sess], edi

        ; 1. Read ECDH_INIT and the client ephemeral key Q_C.
        call ssh_read_plain_packet
        jc .kx_more
        cmp byte [ssh_tx_buf], SSH_MSG_KEX_ECDH_INIT
        jne .kx_bad
        ; payload: type(1) + string Q_C.  Q_C must be 32 bytes.
        movzx eax, byte [ssh_tx_buf + 1]
        shl eax, 24
        movzx ecx, byte [ssh_tx_buf + 2]
        shl ecx, 16
        or eax, ecx
        movzx ecx, byte [ssh_tx_buf + 3]
        shl ecx, 8
        or eax, ecx
        movzx ecx, byte [ssh_tx_buf + 4]
        or eax, ecx
        cmp eax, 32
        jne .kx_bad
        ; store Q_C in a dedicated 32-byte area
        lea esi, [ssh_tx_buf + 5]
        mov edi, ssh_qc
        mov ecx, 32
        cld
        rep movsb

        ; 2. Server ephemeral X25519 keypair.
        mov edi, [.kx_sess]
        lea edi, [edi + SSH_S_EPH_SK]
        mov ecx, 32
        call rng_bytes
        mov edi, [.kx_sess]
        lea edi, [edi + SSH_S_EPH_PK]     ; pk out
        mov esi, [.kx_sess]
        add esi, SSH_S_EPH_SK             ; sk in
        call cmod_x25519_base
        test eax, eax
        jnz .kx_bad

        ; 3. K = X25519(sk, Q_C).
        mov edi, [.kx_sess]
        lea edi, [edi + SSH_S_K]
        mov esi, [.kx_sess]
        add esi, SSH_S_EPH_SK
        mov edx, ssh_qc
        call cmod_x25519
        test eax, eax
        jnz .kx_bad

        ; 4. Host keypair from the persisted seed.
        mov edi, ssh_host_pk
        mov esi, ssh_host_sk
        mov edx, ssh_hostkey_seed
        call cmod_ed25519_keypair
        test eax, eax
        jnz .kx_bad

        ; 5. Exchange hash H.
        call ssh_build_exchange_hash
        mov ecx, eax                      ; concatenation length
        mov edi, [.kx_sess]
        add edi, SSH_S_H                  ; hash out -> session H
        mov esi, ssh_hash_buf             ; data in
        call cmod_hash_sha256
        test eax, eax
        jnz .kx_bad

        ; 6. Sign H.
        mov edi, ssh_sig
        mov esi, ssh_siglen
        mov edx, [.kx_sess]
        add edx, SSH_S_H
        mov ecx, 32
        mov ebx, ssh_host_sk
        call cmod_ed25519_sign
        test eax, eax
        jnz .kx_bad

        ; 7. Send ECDH_REPLY: string K_S, string Q_S, string sig_blob.
        mov edi, [.kx_sess]
        call ssh_send_ecdh_reply

        ; 8. Send NEWKEYS.
        mov edi, [.kx_sess]
        mov al, SSH_MSG_NEWKEYS
        xor esi, esi
        xor ecx, ecx
        call ssh_send_plain

        ; 9. Derive keys.
        call ssh_derive_keys

        xor eax, eax
        mov [esp + 28], eax
        popad
        clc
        ret
.kx_more:
        mov dword [esp + 28], 1
        popad
        stc
        ret
.kx_bad:
        mov edi, [.kx_sess]
        call ssh_session_free
        mov dword [esp + 28], 1
        popad
        stc
        ret
.kx_sess: dd 0

ssh_qc:    times 32 db 0
ssh_siglen: dd 0

;-----------------------------------------------------------------------
; ssh_build_exchange_hash - build V_C||V_S||I_C||I_S||K_S||Q_C||Q_S||mpint(K)
;   Out: EAX = length, data in ssh_hash_buf
;-----------------------------------------------------------------------
ssh_build_exchange_hash:
        pushad
        mov edi, ssh_hash_buf
        ; string V_C
        mov esi, [ssh_cur_sess]
        mov ebx, esi
        lea esi, [esi + SSH_S_CVER]
        mov ecx, [ebx + SSH_S_CVERLEN]
        call ssh_put_string
        ; string V_S
        mov esi, ssh_version_string
        mov ecx, ssh_version_len
        call ssh_put_string
        ; string I_C = fake header: len+1, then SSH2_MSG_KEXINIT, then payload
        mov eax, [ebx + SSH_S_CKEXLEN]
        inc eax
        call ssh_put_u32
        mov al, SSH_MSG_KEXINIT
        call ssh_put_byte
        lea esi, [ebx + SSH_S_CKEX]
        mov ecx, [ebx + SSH_S_CKEXLEN]
        call ssh_put_bytes
        ; string I_S = same construction from our KEXINIT payload
        mov eax, [ebx + SSH_S_SKEXLEN]
        inc eax
        call ssh_put_u32
        mov al, SSH_MSG_KEXINIT
        call ssh_put_byte
        lea esi, [ebx + SSH_S_SKEX]
        mov ecx, [ebx + SSH_S_SKEXLEN]
        call ssh_put_bytes
        ; string K_S = host key blob = string("ssh-ed25519") + string(pk)
        ; blob length = 4 + 11 + 4 + 32 = 51
        mov eax, 51
        call ssh_put_u32
        mov eax, ssh_key_type_len
        call ssh_put_u32
        mov esi, ssh_key_type_str
        mov ecx, ssh_key_type_len
        call ssh_put_bytes
        mov eax, 32
        call ssh_put_u32
        mov esi, ssh_host_pk
        mov ecx, 32
        call ssh_put_bytes
        ; string Q_C
        mov esi, ssh_qc
        mov ecx, 32
        call ssh_put_string
        ; string Q_S (from the session record)
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_EPH_PK
        mov ecx, 32
        call ssh_put_string
        ; mpint(K)
        call ssh_put_mpint_k
        mov eax, edi
        sub eax, ssh_hash_buf
        mov [esp + 28], eax
        popad
        ret

; ssh_put_mpint_k - append mpint(K); K is in the session record, raw 32 bytes
ssh_put_mpint_k:
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_K
        mov al, [esi]
        test al, 0x80
        jnz .bmp_pad
        mov eax, 32
        call ssh_put_u32
        mov ecx, 32
        call ssh_put_bytes
        ret
.bmp_pad:
        mov eax, 33
        call ssh_put_u32
        xor eax, eax
        call ssh_put_byte
        mov ecx, 32
        call ssh_put_bytes
        ret

ssh_cur_sess: dd 0
ssh_sig:      times 64 db 0

;-----------------------------------------------------------------------
; ssh_send_ecdh_reply - send SSH_MSG_KEX_ECDH_REPLY
;-----------------------------------------------------------------------
ssh_send_ecdh_reply:
        pushad
        mov [.ser_sess], edi
        mov edi, ssh_hash_buf
        ; string K_S (host key blob)
        mov eax, 51
        call ssh_put_u32
        mov eax, ssh_key_type_len
        call ssh_put_u32
        mov esi, ssh_key_type_str
        mov ecx, ssh_key_type_len
        call ssh_put_bytes
        mov eax, 32
        call ssh_put_u32
        mov esi, ssh_host_pk
        mov ecx, 32
        call ssh_put_bytes
        ; string Q_S
        mov eax, 32
        call ssh_put_u32
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_EPH_PK
        mov ecx, 32
        call ssh_put_bytes
        ; string sig_blob
        mov eax, 83
        call ssh_put_u32
        mov eax, ssh_key_type_len
        call ssh_put_u32
        mov esi, ssh_key_type_str
        mov ecx, ssh_key_type_len
        call ssh_put_bytes
        mov eax, 64
        call ssh_put_u32
        mov esi, ssh_sig
        mov ecx, 64
        call ssh_put_bytes
        mov ecx, edi
        sub ecx, ssh_hash_buf

        mov edi, [.ser_sess]
        mov al, SSH_MSG_KEX_ECDH_REPLY
        mov esi, ssh_hash_buf
        call ssh_send_plain
        popad
        ret
.ser_sess: dd 0

;-----------------------------------------------------------------------
; ssh_derive_keys - chacha20-poly1305@openssh.com keys
;
; The cipher needs 64 bytes per direction: K1 is the ChaCha20 main key, K2 is
; the separate length-field (header) key. Per OpenSSH's derive_key():
;   K1 = SHA256(mpint(K) || H || letter || H)
;   K2 = SHA256(mpint(K) || H || K1)
;-----------------------------------------------------------------------
ssh_derive_keys:
        pushad
        ; ---- client-to-server (letter 'C') ----
        mov edi, ssh_hash_buf
        call ssh_put_mpint_k
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_H
        mov ecx, 32
        call ssh_put_bytes
        mov al, 'C'
        call ssh_put_byte
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_H
        mov ecx, 32
        call ssh_put_bytes
        mov ecx, edi
        sub ecx, ssh_hash_buf
        mov edi, [ssh_cur_sess]
        add edi, SSH_S_MAIN_C2S
        mov esi, ssh_hash_buf
        call cmod_hash_sha256

        ; K2 = SHA256(mpint(K) || H || K1)
        mov edi, ssh_hash_buf
        call ssh_put_mpint_k
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_H
        mov ecx, 32
        call ssh_put_bytes
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_MAIN_C2S
        mov ecx, 32
        call ssh_put_bytes
        mov ecx, edi
        sub ecx, ssh_hash_buf
        mov edi, [ssh_cur_sess]
        add edi, SSH_S_HDR_C2S
        mov esi, ssh_hash_buf
        call cmod_hash_sha256

        ; ---- server-to-client (letter 'D') ----
        mov edi, ssh_hash_buf
        call ssh_put_mpint_k
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_H
        mov ecx, 32
        call ssh_put_bytes
        mov al, 'D'
        call ssh_put_byte
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_H
        mov ecx, 32
        call ssh_put_bytes
        mov ecx, edi
        sub ecx, ssh_hash_buf
        mov edi, [ssh_cur_sess]
        add edi, SSH_S_MAIN_S2C
        mov esi, ssh_hash_buf
        call cmod_hash_sha256

        ; K2 = SHA256(mpint(K) || H || K1)
        mov edi, ssh_hash_buf
        call ssh_put_mpint_k
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_H
        mov ecx, 32
        call ssh_put_bytes
        mov esi, [ssh_cur_sess]
        add esi, SSH_S_MAIN_S2C
        mov ecx, 32
        call ssh_put_bytes
        mov ecx, edi
        sub ecx, ssh_hash_buf
        mov edi, [ssh_cur_sess]
        add edi, SSH_S_HDR_S2C
        mov esi, ssh_hash_buf
        call cmod_hash_sha256
        popad
        ret

;-----------------------------------------------------------------------
; ssh_read_newkeys - wait for the client's SSH_MSG_NEWKEYS (plaintext)
;-----------------------------------------------------------------------
ssh_read_newkeys:
        pushad
        mov [.rn_sess], edi
        call ssh_read_plain_packet
        jc .rn_done
        cmp byte [ssh_tx_buf], SSH_MSG_NEWKEYS
        jne .rn_bad
        xor eax, eax
        mov [esp + 28], eax
        popad
        clc
        ret
.rn_bad:
        mov edi, [.rn_sess]
        call ssh_session_free
.rn_done:
        mov dword [esp + 28], 1
        popad
        stc
        ret
.rn_sess: dd 0

;-----------------------------------------------------------------------
; ssh_read_service - accept the ssh-userauth service request (encrypted)
;-----------------------------------------------------------------------
ssh_read_service:
        pushad
        mov [.rs_sess], edi
        call ssh_read_enc_packet
        jc .rs_done
        cmp byte [ssh_tx_buf], SSH_MSG_SERVICE_REQUEST
        jne .rs_bad
        ; payload: type(1) + string name.  Name must be "ssh-userauth".
        movzx eax, byte [ssh_tx_buf + 1]
        shl eax, 24
        movzx ecx, byte [ssh_tx_buf + 2]
        shl ecx, 16
        or eax, ecx
        movzx ecx, byte [ssh_tx_buf + 3]
        shl ecx, 8
        or eax, ecx
        movzx ecx, byte [ssh_tx_buf + 4]
        or eax, ecx
        cmp eax, 12
        jne .rs_bad
        lea esi, [ssh_tx_buf + 5]
        mov edi, ssh_service_name
        mov ecx, 12
        cld
        rep movsb
        ; compare the requested name against "ssh-userauth"
        mov esi, ssh_service_name
        mov edi, ssh_service_want
        mov ecx, 12
        repe cmpsb
        jne .rs_bad
        ; send SERVICE_ACCEPT: type(6) + string "ssh-userauth"
        mov edi, ssh_hash_buf
        mov eax, 12
        call ssh_put_u32
        mov esi, ssh_service_want
        mov ecx, 12
        call ssh_put_bytes
        mov ecx, 16
        mov edi, [.rs_sess]
        mov al, SSH_MSG_SERVICE_ACCEPT
        mov esi, ssh_hash_buf
        call ssh_send_enc
        xor eax, eax
        mov [esp + 28], eax
        popad
        clc
        ret
.rs_bad:
        mov edi, [.rs_sess]
        call ssh_session_free
.rs_done:
        mov dword [esp + 28], 1
        popad
        stc
        ret
.rs_sess: dd 0

ssh_service_name: times 12 db 0
ssh_service_want: db "ssh-userauth", 0

;-----------------------------------------------------------------------
; Authorized keys
;
; Public-key-only authorization. Keys are 32-byte Ed25519 public keys stored
; concatenated in the Sett value \Registry\Machine\System\Ssh\AuthorizedKeys
; (BINARY), so they can be provisioned, listed and revoked from the console
; (`ssh key add|list|clear`). ssh_authkeys_load reads them at boot. Default
; deny: with no value present there are no authorized keys and logins are
; refused until `ssh key add` provisions one.
;-----------------------------------------------------------------------
SSH_AUTH_MAX_KEYS equ 8

ssh_auth_keys:      times SSH_AUTH_MAX_KEYS * 32 db 0
ssh_auth_key_count: dd 0
ssh_auth_path: db "\Registry\Machine\System\Ssh", 0
ssh_auth_name: db "AuthorizedKeys", 0

;-----------------------------------------------------------------------
; ssh_authkeys_load - load authorized keys from the Sett (empty when absent)
;-----------------------------------------------------------------------
ssh_authkeys_load:
        pushad
        mov dword [ssh_auth_key_count], 0
        mov edi, ssh_auth_path
        mov esi, ssh_auth_name
        call sett_kv_lookup
        jc .sal_done
        call sett_val_base
        cmp dword [ebx + 4], SETT_T_BINARY
        jne .sal_done
        mov ecx, [ebx + 12]             ; byte length
        test ecx, ecx
        jz .sal_done
        mov eax, ecx
        xor edx, edx
        mov esi, 32
        div esi
        test edx, edx
        jnz .sal_done                   ; not a whole number of keys
        cmp eax, SSH_AUTH_MAX_KEYS
        jbe .sal_copy
        mov eax, SSH_AUTH_MAX_KEYS      ; truncate a too-long list
.sal_copy:
        mov [ssh_auth_key_count], eax
        mov ecx, eax
        shl ecx, 5                      ; count * 32
        mov esi, sett_arena
        add esi, [ebx + 8]
        mov edi, ssh_auth_keys
        cld
        rep movsb
.sal_done:
        popad
        ret

;-----------------------------------------------------------------------
; ssh_hex_nibble - read one hex nibble at ESI (advancing it)
;   Out: AL = 0..15 and CF clear, or CF set if [ESI] is not a hex digit
;-----------------------------------------------------------------------
ssh_hex_nibble:
        mov al, [esi]
        inc esi
        cmp al, '0'
        jb .hn_bad
        cmp al, '9'
        jbe .hn_num
        cmp al, 'A'
        jb .hn_bad
        cmp al, 'F'
        jbe .hn_up
        cmp al, 'a'
        jb .hn_bad
        cmp al, 'f'
        ja .hn_bad
        sub al, 'a' - 10
        clc
        ret
.hn_up:
        sub al, 'A' - 10
        clc
        ret
.hn_num:
        sub al, '0'
        clc
        ret
.hn_bad:
        stc
        ret

;-----------------------------------------------------------------------
; ssh_parse_hex_key - parse exactly 64 hex chars at ESI into ssh_key_tmp
;   Out: CF clear on success (32 bytes in ssh_key_tmp); CF set on any error
;-----------------------------------------------------------------------
ssh_parse_hex_key:
        pushad
        mov edi, ssh_key_tmp
        mov ecx, 32
.pk_loop:
        call ssh_hex_nibble
        jc .pk_bad
        shl al, 4
        mov dl, al
        call ssh_hex_nibble
        jc .pk_bad
        or dl, al
        mov [edi], dl
        inc edi
        loop .pk_loop
        call skip_spaces
        cmp byte [esi], 0
        jne .pk_bad
        xor eax, eax
        mov [esp + 28], eax
        popad
        clc
        ret
.pk_bad:
        mov dword [esp + 28], 1
        popad
        stc
        ret

ssh_key_tmp: times 32 db 0

;-----------------------------------------------------------------------
; ssh_authkeys_add - append ssh_key_tmp (32 bytes) to the authorized keys
;   Out: CF clear on success; CF set when the list is full
;-----------------------------------------------------------------------
ssh_authkeys_add:
        pushad
        mov eax, [ssh_auth_key_count]
        cmp eax, SSH_AUTH_MAX_KEYS
        jae .ska_full
        shl eax, 5
        add eax, ssh_auth_keys
        mov edi, eax
        mov esi, ssh_key_tmp
        mov ecx, 32
        cld
        rep movsb
        inc dword [ssh_auth_key_count]
        mov edi, ssh_auth_path
        mov esi, ssh_auth_name
        mov edx, ssh_auth_keys
        mov ecx, [ssh_auth_key_count]
        shl ecx, 5
        call sett_kv_set_bin
        call sett_save
        popad
        clc
        ret
.ska_full:
        popad
        stc
        ret

;-----------------------------------------------------------------------
; ssh_authkeys_clear - remove every authorized key and reload
;-----------------------------------------------------------------------
ssh_authkeys_clear:
        pushad
        mov edi, ssh_auth_path
        mov esi, ssh_auth_name
        call sett_kv_del
        call sett_save
        call ssh_authkeys_load
        popad
        ret

;-----------------------------------------------------------------------
; ssh_authkeys_list - print the count and each key as 64 hex digits
;-----------------------------------------------------------------------
ssh_authkeys_list:
        pushad
        mov esi, ssh_key_count_str
        call vga_print
        mov eax, [ssh_auth_key_count]
        call vga_print_dec
        mov al, 10
        call vga_putchar
        mov dword [.skl_idx], 0
.skl_loop:
        mov eax, [.skl_idx]
        cmp eax, [ssh_auth_key_count]
        jae .skl_done
        mov esi, ssh_key_item_str
        call vga_print
        mov eax, [.skl_idx]
        shl eax, 5
        add eax, ssh_auth_keys
        mov ebx, eax
        mov dword [.skl_d], 0
.skl_dword:
        mov eax, [.skl_d]
        cmp eax, 8
        jae .skl_nl
        mov eax, [ebx]
        call vga_print_hex
        add ebx, 4
        inc dword [.skl_d]
        jmp .skl_dword
.skl_nl:
        mov al, 10
        call vga_putchar
        inc dword [.skl_idx]
        jmp .skl_loop
.skl_done:
        popad
        ret
.skl_idx: dd 0
.skl_d: dd 0

ssh_key_count_str: db "ssh keys: ", 0
ssh_key_item_str: db "  ", 0
ssh_key_added_str: db "ssh: key added", 10, 0
ssh_key_cleared_str: db "ssh: keys cleared", 10, 0
ssh_key_full_str: db "ssh: authorized key list is full", 10, 0
ssh_key_badhex_str: db "ssh: key must be 64 hex characters", 10, 0
ssh_key_usage_str: db "usage: ssh key add <64 hex> | list | clear", 10, 0
ssh_key_word:      db "key", 0
ssh_key_add_word:  db "add", 0
ssh_key_list_word: db "list", 0
ssh_key_clear_word: db "clear", 0

ssh_pk_method: db "publickey"
ssh_pk_method_len: equ 9

; ssh_auth_str - read a u32-prefixed string at ESI
;   In : ESI = ptr to the length field
;   Out: CF=0, ECX = byte length, EDX = ptr to bytes, ESI = past the string
;        CF=1 if the length exceeds the packet bound
;-----------------------------------------------------------------------
ssh_auth_str:
        push eax
        mov eax, [esi]
        bswap eax
        mov ecx, eax
        add esi, 4
        mov edx, esi
        cmp ecx, SSH_MAX_PACKET
        ja .as_bad
        ; The whole string must lie inside the current packet payload: a
        ; length field larger than the bytes that are actually there would
        ; otherwise let a hostile client read (and later copy) past the
        ; buffer. Payload parsing starts at ssh_tx_buf and spans
        ; ssh_payload_len bytes, type byte included.
        mov eax, ssh_tx_buf
        add eax, [ssh_payload_len]
        cmp esi, eax
        ja .as_bad
        sub eax, esi
        cmp ecx, eax
        ja .as_bad
        add esi, ecx
        pop eax
        clc
        ret
.as_bad:
        pop eax
        stc
        ret

;-----------------------------------------------------------------------
; ssh_do_auth - handle SSH_MSG_USERAUTH_REQUEST (publickey, ssh-ed25519)
;   Out: CF=0 on success (state advances to EXEC)
;-----------------------------------------------------------------------
ssh_do_auth:
        pushad
        mov [.au_sess], edi
        call ssh_read_enc_packet
        jc .au_wait
        cmp byte [ssh_tx_buf], SSH_MSG_USERAUTH_REQUEST
        jne .au_fail

        mov esi, ssh_tx_buf + 1
        call ssh_auth_str               ; user
        jc .au_fail
        mov [.au_user], edx
        mov [.au_ulen], ecx
        call ssh_auth_str               ; service
        jc .au_fail
        mov [.au_svc], edx
        mov [.au_svclen], ecx
        call ssh_auth_str               ; method
        jc .au_fail
        mov [.au_meth], edx
        mov [.au_methlen], ecx
        cmp ecx, 9
        jne .au_fail
        mov esi, edx
        mov edi, ssh_pk_method
        mov ecx, 9
        repe cmpsb
        jne .au_fail
        mov esi, [.au_meth]
        add esi, [.au_methlen]          ; past method
        movzx eax, byte [esi]           ; has_signature boolean
        mov [.au_hassig], eax
        inc esi
        call ssh_auth_str               ; algorithm name
        jc .au_fail
        mov [.au_algo], edx
        mov [.au_algolen], ecx
        cmp ecx, ssh_key_type_len
        jne .au_fail
        mov esi, edx
        mov edi, ssh_key_type_str
        mov ecx, ssh_key_type_len
        repe cmpsb
        jne .au_fail
        mov esi, [.au_algo]
        add esi, [.au_algolen]
        call ssh_auth_str               ; public key blob
        jc .au_fail
        mov [.au_pkblob], edx
        mov [.au_pkblen], ecx

        ; The pk_blob is string("ssh-ed25519") + string(pk32) = 51 bytes, so
        ; the key is 19 bytes in. A shorter blob is malformed.
        cmp ecx, 51
        jb .au_fail
        mov eax, [.au_pkblob]
        add eax, 19
        mov [.au_pk], eax

        ; Authorized-key check: the presented key must match one of the
        ; provisioned keys in ssh_auth_keys.
        mov dword [.au_keyidx], 0
.au_key_loop:
        mov eax, [.au_keyidx]
        cmp eax, [ssh_auth_key_count]
        jae .au_fail
        shl eax, 5                      ; index * 32
        add eax, ssh_auth_keys
        mov esi, [.au_pk]
        mov edi, eax
        mov ecx, 32
        repe cmpsb
        je .au_key_ok
        inc dword [.au_keyidx]
        jmp .au_key_loop
.au_key_ok:

        ; A probe (has_signature = false) only asks whether this key is
        ; acceptable: answer SSH_MSG_USERAUTH_PK_OK and await the signed
        ; request.
        cmp byte [.au_hassig], 0
        je .au_pkok

        ; Parse the signature blob (present only when has_signature is true).
        mov esi, [.au_pkblob]
        add esi, [.au_pkblen]
        call ssh_auth_str               ; signature blob
        jc .au_fail
        mov [.au_sigblob], edx
        mov [.au_sigblen], ecx
        ; sig_blob is string("ssh-ed25519") + string(sig64) = 83 bytes:
        ; sig64 at 19.
        cmp ecx, 83
        jb .au_fail
        mov eax, [.au_sigblob]
        add eax, 19
        mov [.au_sig], eax

        ; Build the signed data: string(session_id) || 50 || string(user) ||
        ; string(service) || string("publickey") || 1 || string(algo) ||
        ; string(pk_blob).
        mov edi, ssh_hash_buf
        mov esi, [.au_sess]
        add esi, SSH_S_H
        mov ecx, 32
        call ssh_put_string             ; session_id
        mov al, SSH_MSG_USERAUTH_REQUEST
        call ssh_put_byte
        mov esi, [.au_user]
        mov ecx, [.au_ulen]
        call ssh_put_string
        mov esi, [.au_svc]
        mov ecx, [.au_svclen]
        call ssh_put_string
        mov esi, ssh_pk_method
        mov ecx, ssh_pk_method_len
        call ssh_put_string
        mov al, 1
        call ssh_put_byte
        mov esi, [.au_algo]
        mov ecx, [.au_algolen]
        call ssh_put_string
        mov esi, [.au_pkblob]
        mov ecx, [.au_pkblen]
        call ssh_put_string
        mov ecx, edi
        sub ecx, ssh_hash_buf
        mov [.au_msg_len], ecx

        ; Verify the signature.
        mov edi, [.au_sig]
        mov esi, ssh_hash_buf
        mov ecx, [.au_msg_len]
        mov edx, [.au_pk]
        call cmod_ed25519_verify
        test eax, eax
        jnz .au_fail

        ; Success.
        mov edi, [.au_sess]
        mov al, SSH_MSG_USERAUTH_SUCCESS
        xor esi, esi
        xor ecx, ecx
        call ssh_send_enc
        mov edi, [.au_sess]
        mov dword [edi + SSH_S_STATE], SSH_S_EXEC
        mov eax, [tick_count]
        add eax, SSH_DEADLINE
        mov [edi + SSH_S_DEADLINE], eax
        xor eax, eax
        mov [esp + 28], eax
        popad
        clc
        ret

.au_pkok:
        ; SSH_MSG_USERAUTH_PK_OK: string(algo) + string(pk_blob).
        mov edi, ssh_hash_buf
        mov esi, [.au_algo]
        mov ecx, [.au_algolen]
        call ssh_put_string
        mov esi, [.au_pkblob]
        mov ecx, [.au_pkblen]
        call ssh_put_string
        mov ecx, edi
        sub ecx, ssh_hash_buf
        mov edi, [.au_sess]
        mov al, SSH_MSG_USERAUTH_PK_OK
        mov esi, ssh_hash_buf
        call ssh_send_enc
        jmp .au_wait

.au_fail:
        ; Send USERAUTH_FAILURE: string("publickey") + partial_success(false).
        mov edi, ssh_hash_buf
        mov esi, ssh_pk_method
        mov ecx, ssh_pk_method_len
        call ssh_put_string
        xor eax, eax
        call ssh_put_byte
        mov ecx, 14
        mov edi, [.au_sess]
        mov al, SSH_MSG_USERAUTH_FAILURE
        mov esi, ssh_hash_buf
        call ssh_send_enc
.au_wait:
        mov dword [esp + 28], 1
        popad
        stc
        ret
.au_sess: dd 0
.au_user: dd 0
.au_ulen: dd 0
.au_svc: dd 0
.au_svclen: dd 0
.au_meth: dd 0
.au_methlen: dd 0
.au_hassig: dd 0
.au_algo: dd 0
.au_algolen: dd 0
.au_pkblob: dd 0
.au_pkblen: dd 0
.au_sigblob: dd 0
.au_sigblen: dd 0
.au_pk: dd 0
.au_sig: dd 0
.au_msg_len: dd 0
.au_keyidx: dd 0

;-----------------------------------------------------------------------
; ssh_do_exec - channel open + a small, harmless exec allowlist
;-----------------------------------------------------------------------
ssh_do_exec:
        pushad
        mov [.ex_sess], edi
        call ssh_read_enc_packet
        jc .ex_wait
        cmp byte [ssh_tx_buf], SSH_MSG_CHANNEL_OPEN
        je .ex_open
        cmp byte [ssh_tx_buf], SSH_MSG_CHANNEL_REQUEST
        je .ex_request
        cmp byte [ssh_tx_buf], SSH_MSG_CHANNEL_EOF
        je .ex_close
        cmp byte [ssh_tx_buf], SSH_MSG_CHANNEL_CLOSE
        je .ex_close
        jmp .ex_wait

.ex_open:
        ; CHANNEL_OPEN: string "session" + sender channel + window + max pkt.
        mov esi, ssh_tx_buf + 1
        call ssh_auth_str               ; channel type
        jc .ex_bad
        cmp ecx, 7
        jne .ex_bad
        mov esi, edx
        mov edi, ssh_session_type
        mov ecx, 7
        repe cmpsb
        jne .ex_bad
        mov esi, edx
        add esi, 7
        mov eax, [esi]
        bswap eax
        mov [.ex_channel], eax          ; the client's sender channel
        ; CHANNEL_OPEN_CONFIRMATION: recipient, sender, window, max packet.
        mov edi, ssh_hash_buf
        mov eax, [.ex_channel]
        call ssh_put_u32
        mov eax, [.ex_channel]
        call ssh_put_u32
        mov eax, 0x100000
        call ssh_put_u32
        mov eax, 0x8000
        call ssh_put_u32
        mov ecx, 16
        mov edi, [.ex_sess]
        mov al, SSH_MSG_CHANNEL_OPEN_CONFIRMATION
        mov esi, ssh_hash_buf
        call ssh_send_enc
        jmp .ex_wait

.ex_request:
        ; CHANNEL_REQUEST: recipient channel + request string + want reply.
        mov esi, ssh_tx_buf + 1
        mov eax, [esi]
        bswap eax
        mov [.ex_channel], eax
        add esi, 4
        call ssh_auth_str               ; request type
        jc .ex_bad
        mov [.ex_reqtype], edx
        mov [.ex_reqlen], ecx
        ; The want-reply flag follows the request string.
        mov esi, edx
        add esi, ecx
        movzx eax, byte [esi]
        mov [.ex_wantreply], eax
        ; Only "exec" is supported. "pty-req", "shell", "env", "signal",
        ; "window-change", "break", ... are refused with CHANNEL_FAILURE when
        ; the client asked for a reply. Refusing the PTY is deliberate: there
        ; is no PTY/session abstraction in Mellivora, and this server will not
        ; fake one.
        cmp ecx, 4
        jne .ex_refuse
        mov esi, edx
        mov edi, ssh_exec_str
        mov ecx, 4
        repe cmpsb
        jne .ex_refuse
        ; "exec": skip the want-reply byte, then read the command string.
        mov esi, [.ex_reqtype]
        add esi, [.ex_reqlen]
        inc esi                         ; want reply
        call ssh_auth_str               ; command
        jc .ex_bad
        mov [ssh_exec_cmd], edx
        mov [ssh_exec_cmdlen], ecx

        ; Build the command output into ssh_exec_out (bounded).
        call ssh_exec_build_out
        mov eax, [ssh_exec_buf_len]
        mov [.ex_outlen], eax
        mov eax, [ssh_exec_buf_status]
        mov [.ex_status], eax

        ; CHANNEL_SUCCESS.
        mov edi, ssh_hash_buf
        mov eax, [.ex_channel]
        call ssh_put_u32
        mov edi, [.ex_sess]
        mov al, SSH_MSG_CHANNEL_SUCCESS
        mov esi, ssh_hash_buf
        mov ecx, 4
        call ssh_send_enc

        ; Output: stdout for an allowed command, stderr for the denial so the
        ; client's stdout/stderr and the exit status stay truthful.
        mov edi, ssh_hash_buf
        mov eax, [.ex_channel]
        call ssh_put_u32
        cmp dword [.ex_status], 0
        jne .ex_out_stderr
        ; CHANNEL_DATA: recipient + string(output).
        mov eax, [.ex_outlen]
        call ssh_put_u32
        mov esi, ssh_exec_out
        mov ecx, [.ex_outlen]
        call ssh_put_bytes
        mov ecx, [.ex_outlen]
        add ecx, 8
        mov edi, [.ex_sess]
        mov al, SSH_MSG_CHANNEL_DATA
        mov esi, ssh_hash_buf
        call ssh_send_enc
        jmp .ex_out_done
.ex_out_stderr:
        ; CHANNEL_EXTENDED_DATA: recipient + type(1=stderr) + string(output).
        mov eax, 1
        call ssh_put_u32
        mov eax, [.ex_outlen]
        call ssh_put_u32
        mov esi, ssh_exec_out
        mov ecx, [.ex_outlen]
        call ssh_put_bytes
        mov ecx, [.ex_outlen]
        add ecx, 12
        mov edi, [.ex_sess]
        mov al, SSH_MSG_CHANNEL_EXTENDED_DATA
        mov esi, ssh_hash_buf
        call ssh_send_enc
.ex_out_done:

        ; CHANNEL_EOF.
        mov edi, ssh_hash_buf
        mov eax, [.ex_channel]
        call ssh_put_u32
        mov edi, [.ex_sess]
        mov al, SSH_MSG_CHANNEL_EOF
        mov esi, ssh_hash_buf
        mov ecx, 4
        call ssh_send_enc

        ; CHANNEL_REQUEST "exit-status": recipient + string + bool + u32 code.
        mov edi, ssh_hash_buf
        mov eax, [.ex_channel]
        call ssh_put_u32
        mov eax, 11
        call ssh_put_u32
        mov esi, ssh_exitstat_str
        mov ecx, 11
        call ssh_put_bytes
        xor eax, eax
        call ssh_put_byte               ; want reply = false
        mov eax, [.ex_status]
        call ssh_put_u32                ; exit status
        mov ecx, 24
        mov edi, [.ex_sess]
        mov al, SSH_MSG_CHANNEL_REQUEST
        mov esi, ssh_hash_buf
        call ssh_send_enc

        ; CHANNEL_CLOSE.
        mov edi, ssh_hash_buf
        mov eax, [.ex_channel]
        call ssh_put_u32
        mov edi, [.ex_sess]
        mov al, SSH_MSG_CHANNEL_CLOSE
        mov esi, ssh_hash_buf
        mov ecx, 4
        call ssh_send_enc
        jmp .ex_wait

.ex_refuse:
        ; Refuse the request: send CHANNEL_FAILURE only when a reply was
        ; demanded. want_reply=false requests (OpenSSH's env, window-change,
        ; signal) are dropped and the client proceeds to the next request.
        cmp dword [.ex_wantreply], 0
        je .ex_wait
        mov edi, ssh_hash_buf
        mov eax, [.ex_channel]
        call ssh_put_u32
        mov edi, [.ex_sess]
        mov al, SSH_MSG_CHANNEL_FAILURE
        mov esi, ssh_hash_buf
        mov ecx, 4
        call ssh_send_enc
        jmp .ex_wait

.ex_close:
        mov edi, [.ex_sess]
        call ssh_session_free
        jmp .ex_wait

.ex_bad:
        mov edi, [.ex_sess]
        call ssh_session_free
.ex_wait:
        mov dword [esp + 28], 1
        popad
        stc
        ret
.ex_sess: dd 0
.ex_channel: dd 0
.ex_reqtype: dd 0
.ex_reqlen: dd 0
.ex_wantreply: dd 0
.ex_outlen: dd 0
.ex_status: dd 0

ssh_exec_cmd: dd 0
ssh_exec_cmdlen: dd 0

ssh_session_type: db "session"
ssh_exec_str:     db "exec"
ssh_exitstat_str: db "exit-status"

;-----------------------------------------------------------------------
; ssh_exec_build_out - build allowed command output into ssh_exec_out
;   In : [ssh_exec_cmd] = command text, [ssh_exec_cmdlen] = its length
;   Out: ssh_exec_buf_len / ssh_exec_buf_status set (0 ok, 127 denied)
;-----------------------------------------------------------------------
ssh_exec_build_out:
        pushad
        mov dword [.x_status], 0
        mov esi, [ssh_exec_cmd]
        mov edi, ssh_cmd_uname
        mov ecx, 5
        cmp [ssh_exec_cmdlen], ecx
        jne .x_try_ver
        repe cmpsb
        jne .x_try_ver
        mov esi, ssh_uname_out
        mov ecx, ssh_uname_out_len
        jmp .x_copy
.x_try_ver:
        mov esi, [ssh_exec_cmd]
        mov edi, ssh_cmd_ver
        mov ecx, 3
        cmp [ssh_exec_cmdlen], ecx
        jne .x_try_help
        repe cmpsb
        jne .x_try_help
        mov esi, ssh_ver_out
        mov ecx, ssh_ver_out_len
        jmp .x_copy
.x_try_help:
        mov esi, [ssh_exec_cmd]
        mov edi, ssh_cmd_help
        mov ecx, 4
        cmp [ssh_exec_cmdlen], ecx
        jne .x_try_echo
        repe cmpsb
        jne .x_try_echo
        mov esi, ssh_help_out
        mov ecx, ssh_help_out_len
        jmp .x_copy
.x_try_echo:
        ; "echo <text>": the first 5 bytes must be "echo ".
        mov esi, [ssh_exec_cmd]
        mov edi, ssh_cmd_echo
        mov ecx, 5
        cmp [ssh_exec_cmdlen], ecx
        jb .x_denied
        repe cmpsb
        jne .x_denied
        ; Copy the text after "echo " plus a newline into ssh_exec_out,
        ; capped so a hostile command cannot overflow the output buffer.
        mov esi, [ssh_exec_cmd]
        add esi, 5
        mov ecx, [ssh_exec_cmdlen]
        sub ecx, 5
        mov eax, SSH_EXEC_OUT_MAX - 1     ; leave room for the newline
        cmp ecx, eax
        jbe .x_echo_fits
        mov ecx, eax
.x_echo_fits:
        mov [.x_len], ecx
        mov edi, ssh_exec_out
        cld
        rep movsb
        mov al, 10
        stosb
        inc dword [.x_len]
        jmp .x_done
.x_copy:
        mov edi, ssh_exec_out
        mov [.x_len], ecx
        cld
        rep movsb
.x_done:
        mov ecx, [.x_len]
        mov [ssh_exec_buf_len], ecx
        mov eax, [.x_status]
        mov [ssh_exec_buf_status], eax
        popad
        ret
.x_denied:
        mov esi, ssh_denied_out
        mov ecx, ssh_denied_out_len
        mov edi, ssh_exec_out
        mov [.x_len], ecx
        cld
        rep movsb
        mov dword [.x_status], 127
        jmp .x_done
.x_len: dd 0
.x_status: dd 0

ssh_exec_out: times SSH_EXEC_OUT_MAX db 0

ssh_exec_buf_len: dd 0
ssh_exec_buf_status: dd 0

ssh_cmd_uname: db "uname"
ssh_cmd_ver:   db "ver"
ssh_cmd_help:  db "help"
ssh_cmd_echo:  db "echo "
ssh_uname_out: db "Mellivora OS v15.1.1 (x86)", 10
ssh_uname_out_len: equ ($ - ssh_uname_out)
ssh_ver_out:   db "Mellivora v15.1", 10
ssh_ver_out_len: equ ($ - ssh_ver_out)
ssh_help_out:  db "exec allowlist: uname, ver, help, echo <text>", 10
ssh_help_out_len: equ ($ - ssh_help_out)
ssh_denied_out: db "command not permitted", 10
ssh_denied_out_len: equ ($ - ssh_denied_out)

;-----------------------------------------------------------------------
; ssh_send_disconnect - plaintext DISCONNECT (reason 11, by application)
;-----------------------------------------------------------------------
ssh_send_disconnect:
        pushad
        mov [.sd_sess], edi
        mov edi, ssh_hash_buf
        mov eax, 11
        call ssh_put_u32
        xor eax, eax
        call ssh_put_u32                  ; empty description string
        call ssh_put_u32                  ; empty language string
        mov ecx, 12
        mov edi, [.sd_sess]
        mov al, SSH_MSG_DISCONNECT
        mov esi, ssh_hash_buf
        call ssh_send_plain
        popad
        ret
.sd_sess: dd 0
