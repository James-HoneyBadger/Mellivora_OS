;
; syscalls.inc - Shared system call definitions for Mellivora OS programs
;
; Include this at the top of every program:
;   %include "syscalls.inc"
;

; Program header
[BITS 32]

; A flat binary is assembled for the address it will be loaded at. The default
; is the program window; an HBX payload that is built for another base (so the
; loader has something to relocate) passes PROGRAM_ORG on the assembler command
; line - see programs/hbx/reloc.asm.
%ifndef PROGRAM_ORG
%define PROGRAM_ORG 0x00500000
%endif
[ORG PROGRAM_ORG]

; Jump past shared code to program entry point
jmp start

; System call numbers (INT 0x80)
SYS_EXIT        equ 0
SYS_PUTCHAR     equ 1
SYS_GETCHAR     equ 2
SYS_PRINT       equ 3
SYS_READ_KEY    equ 4
SYS_OPEN        equ 5
SYS_READ        equ 6
SYS_WRITE       equ 7
SYS_CLOSE       equ 8
SYS_DELETE      equ 9
SYS_SEEK        equ 10
SYS_STAT        equ 11
SYS_MKDIR       equ 12          ; Create directory: EBX=name -> EAX=0 success
SYS_READDIR     equ 13          ; Read directory entry: EBX=buf ECX=index -> EAX=type(-1=end) ECX=size
SYS_SETCURSOR   equ 14
SYS_GETTIME     equ 15
SYS_SLEEP       equ 16
SYS_CLEAR       equ 17
SYS_SETCOLOR    equ 18
; OR into EBX for SYS_SETCOLOR to keep the colour after the program exits.
SETCOLOR_PERSIST equ 0x100
SYS_MALLOC      equ 19          ; Allocate block: EBX=size -> EAX=ptr/0
SYS_FREE        equ 20          ; Free block: EBX=base -> EAX=0/-1
SYS_EXEC        equ 21
SYS_DISK_READ   equ 22          ; Raw disk read (kernel-only; returns -1 from user programs)
SYS_SBRK        equ 23          ; Adjust program break: EBX=increment -> EAX=old_brk/-1
SYS_BEEP        equ 24          ; PC speaker beep: EBX=frequency_hz ECX=duration_ticks (1 tick=10ms at 100Hz)
SYS_DATE        equ 25
SYS_CHDIR       equ 26
SYS_GETCWD      equ 27
SYS_SERIAL      equ 28
SYS_GETENV      equ 29
SYS_FREAD       equ 30          ; Read entire file: EBX=name ECX=buf -> EAX=bytes
SYS_FWRITE      equ 31          ; Write file: EBX=name ECX=buf EDX=size ESI=type(0=text)
SYS_GETARGS     equ 32          ; Get command-line args: EBX=buf -> EAX=length
SYS_SERIAL_IN   equ 33          ; Read serial port: -> EAX=char or -1
SYS_STDIN_READ  equ 34          ; Read piped stdin: EBX=buf -> EAX=bytes (-1 if none)
SYS_YIELD       equ 35          ; Cooperative yield: switch to next ready task
SYS_MOUSE       equ 36          ; Read mouse: -> EAX=x, EBX=y, ECX=buttons
SYS_FRAMEBUF    equ 37          ; Framebuffer: EBX=sub (0=info,1=set,2=restore,3=text,4=present,5=reserved)
SYS_GUI         equ 38 ; Reserved desktop ABI slot; returns -1
SYS_SOCKET      equ 39          ; Create socket: EBX=type(1=TCP,2=UDP) -> EAX=fd
SYS_CONNECT     equ 40          ; Connect: EBX=fd ECX=ip EDX=port -> EAX=0/-1
SYS_SEND        equ 41          ; Send: EBX=fd ECX=buf EDX=len -> EAX=bytes
SYS_RECV        equ 42          ; Recv: EBX=fd ECX=buf EDX=maxlen -> EAX=bytes
SYS_BIND        equ 43          ; Bind: EBX=fd ECX=port -> EAX=0/-1
SYS_LISTEN      equ 44          ; Listen: EBX=fd -> EAX=0/-1
SYS_ACCEPT      equ 45          ; Accept: EBX=fd -> EAX=new_fd
SYS_DNS         equ 46          ; DNS: EBX=hostname -> EAX=ip (0=fail)
SYS_SOCKCLOSE   equ 47          ; Close socket: EBX=fd -> EAX=0
SYS_PING        equ 48          ; Ping: EBX=ip -> EAX=rtt/-1
SYS_SETDATE     equ 49          ; Set RTC: EBX=buf[sec,min,hr,day,mon,yr] ECX=century
SYS_AUDIO_PLAY  equ 50          ; Play PCM: EBX=buf ECX=len EDX=fmt -> EAX=0/-1
SYS_AUDIO_STOP  equ 51          ; Stop playback -> EAX=0
SYS_AUDIO_STATUS equ 52         ; Query: -> EAX=state(0/1/2) EBX=present
SYS_KILL        equ 53          ; Send signal: EBX=pid|-pgid ECX=signum -> EAX=0/-1
SYS_GETPID      equ 54          ; Get PID: -> EAX=pid
SYS_CLIPBOARD_COPY  equ 55      ; Copy: EBX=buf ECX=len -> EAX=0
SYS_CLIPBOARD_PASTE equ 56      ; Paste: EBX=buf ECX=maxlen -> EAX=len
SYS_NOTIFY      equ 57 ; Reserved desktop ABI slot; returns -1
SYS_FILE_OPEN_DLG equ 58 ; Retired desktop dialog; returns cancelled (EAX=0, ECX=0)
SYS_FILE_SAVE_DLG equ 59 ; Retired desktop dialog; returns cancelled (EAX=0, ECX=0)
SYS_PIPE_CREATE equ 60          ; Create pipe: -> EAX=pipe_id
SYS_PIPE_WRITE  equ 61          ; Write pipe: EBX=id ECX=buf EDX=len -> EAX=written
SYS_PIPE_READ   equ 62          ; Read pipe: EBX=id ECX=buf EDX=max -> EAX=read
SYS_PIPE_CLOSE  equ 63          ; Close pipe: EBX=id -> EAX=0
SYS_SHMGET      equ 64          ; Get shared mem: EBX=key ECX=size -> EAX=shm_id
SYS_SHMADDR     equ 65          ; Get shm address: EBX=shm_id -> EAX=ptr
SYS_PROCLIST    equ 66          ; Get task info: EBX=slot ECX=buf(16B) -> EAX=0/-1
SYS_MEMINFO     equ 67          ; Get mem info: -> EAX=free_pages EBX=boot_free_pages
; v3.0 syscalls
SYS_CHMOD       equ 68          ; Change perms: EBX=filename ECX=perms -> EAX=0/-1
SYS_CHOWN       equ 69          ; Change owner: EBX=filename ECX=uid -> EAX=0/-1
SYS_SYMLINK     equ 70          ; Create link: EBX=linkname ECX=target -> EAX=0/-1
SYS_READLINK    equ 71          ; Read link: EBX=linkname ECX=buf -> EAX=len/-1

; v4.0 syscalls
SYS_SETPRIORITY equ 72          ; Set priority: EBX=pid(0=self) ECX=prio -> EAX=0/-1
SYS_GETPRIORITY equ 73          ; Get priority: EBX=pid(0=self) -> EAX=prio/-1
SYS_SIGNAL      equ 74          ; Send signal: EBX=pid ECX=signum -> EAX=0/-1
SYS_SETPGID     equ 75          ; Set PGID: EBX=pid(0=self) ECX=pgid -> EAX=0/-1
SYS_GETPGID     equ 76          ; Get PGID: EBX=pid(0=self) -> EAX=pgid/-1
SYS_SIGMASK     equ 77          ; Signal mask: EBX=op ECX=mask -> EAX=old/-1
SYS_TASKNAME    equ 78          ; Set task name: EBX=name_ptr -> EAX=0
SYS_REALLOC     equ 79          ; Realloc: EBX=ptr ECX=new_size EDX=old_size -> EAX=ptr/0
SYS_GETENV_SLOT equ 80          ; Get env slot: EBX=index ECX=dest_buf(128) -> EAX=0/-1
SYS_DMESG_WRITE equ 81          ; Write dmesg: EBX=msg_ptr -> EAX=0
SYS_DMESG_READ  equ 82          ; Read dmesg: EBX=index ECX=dest_buf(128) -> EAX=0/-1
SYS_RENAME      equ 83          ; Rename file/dir: EBX=old_name ECX=new_name -> EAX=0/-1
SYS_RMDIR       equ 84          ; Remove empty dir: EBX=name -> EAX=0/-1
SYS_TRUNCATE    equ 85          ; Truncate file: EBX=name ECX=new_size -> EAX=0/-1
SYS_CONNECT_NB  equ 86          ; Non-blocking connect: EBX=fd ECX=ip EDX=port -> EAX=0/-2/-1
SYS_POLL        equ 87          ; Poll socket: EBX=fd ECX=events(1=in,2=out) EDX=timeout_ms -> EAX=ready_mask
POLL_IN         equ 1           ; SYS_POLL event: data available to read
POLL_OUT        equ 2           ; SYS_POLL event: socket ready to write

; v5.0 syscalls
SYS_SEM_CREATE  equ 88          ; Create semaphore: EBX=initial_val -> EAX=sem_id/-1
SYS_SEM_WAIT    equ 89          ; Wait (P): EBX=sem_id -> EAX=0/-1
SYS_SEM_POST    equ 90          ; Post (V): EBX=sem_id -> EAX=0/-1
SYS_SEM_CLOSE   equ 91          ; Close semaphore: EBX=sem_id -> EAX=0/-1
SYS_WAITPID     equ 92          ; Wait for task: EBX=pid -> EAX=exit_code/-1
SYS_GETMTIME    equ 93          ; Get mtime: EBX=filename -> EAX=mtime ECX=ctime
SYS_SETMTIME    equ 94          ; Set mtime: EBX=filename ECX=timestamp(0=now) -> EAX=0/-1

; v8.5 syscalls — new graphics primitives, sprite blit, PSF2 fonts, PCI
SYS_DRAW_LINE     equ 95  ; EBX=x0 ECX=y0 EDX=x1 ESI=y1 EDI=color
SYS_DRAW_TRIANGLE equ 96  ; EBX=x0|(y0<<16) ECX=x1|(y1<<16) EDX=x2|(y2<<16) ESI=color
SYS_BLIT          equ 97  ; EBX=src ECX=dst_x EDX=dst_y ESI=w|(h<<16) EDI=colorkey
SYS_DIRTY_PRESENT equ 98  ; no args — flush dirty shadow rect to LFB
SYS_PSF_LOAD      equ 99  ; EBX=filename_ptr -> EAX=0 success / -1 fail
SYS_PSF_CHAR      equ 100 ; EBX=x ECX=y EDX=codepoint ESI=fg_color
SYS_PCI_FIND      equ 101 ; EBX=vendor_id ECX=device_id -> EAX=bdf or -1
SYS_GETPPID       equ 102 ; -> EAX=parent PID

; v9.0 syscalls
SYS_FORK            equ 103 ; -> EAX=child_pid (parent) / 0 (child) / -1 (error)
SYS_DEFRAG          equ 104 ; Defrag HBFS: -> EAX=0/-1
SYS_TLS_CONNECT     equ 105 ; TLS 1.2 stub: EBX=fd -> EAX=0/-1
SYS_AUDIO_REC_START equ 106 ; Start AC97 recording: EBX=buf ECX=max -> EAX=0/-1
SYS_AUDIO_REC_READ  equ 107 ; Read recorded PCM: EBX=buf ECX=max -> EAX=bytes/-1
SYS_AUDIO_REC_STOP  equ 108 ; Stop recording -> EAX=0
SYS_AUDIO_OPEN      equ 109 ; Open mixer channel: EBX=fmt ECX=rate -> EAX=ch/-1
SYS_AUDIO_WRITE     equ 110 ; Write to mixer: EBX=ch ECX=buf EDX=len -> EAX=bytes
SYS_AUDIO_CLOSE_CHAN equ 111 ; Close mixer channel: EBX=ch -> EAX=0
SYS_MSGQ_CREATE     equ 112 ; Create msg queue: EBX=key ECX=max_msgs -> EAX=qid/-1
SYS_MSGQ_SEND       equ 113 ; Send: EBX=qid ECX=buf EDX=len -> EAX=0/-1
SYS_MSGQ_RECV       equ 114 ; Recv: EBX=qid ECX=buf EDX=max -> EAX=bytes/-1
SYS_MSGQ_CLOSE      equ 115 ; Destroy queue: EBX=qid -> EAX=0/-1

; --- v10.0 POSIX compatibility extensions ---
SYS_DUP             equ 116 ; Dup fd:    EBX=fd -> EAX=new_fd/-1
SYS_DUP2            equ 117 ; Dup2 fd:   EBX=src ECX=dst -> EAX=dst/-1
SYS_FCNTL           equ 118 ; Fcntl:     EBX=fd ECX=cmd EDX=arg -> EAX=result/-1
SYS_IOCTL           equ 119 ; Ioctl:     EBX=fd ECX=req EDX=arg -> EAX=0/-1
SYS_MMAP            equ 120 ; Mmap:      EBX=addr ECX=len EDX=prot -> EAX=addr/-1
SYS_MUNMAP          equ 121 ; Munmap:    EBX=addr ECX=len -> EAX=0/-1
SYS_MPROTECT        equ 122 ; Mprotect:  EBX=addr ECX=len EDX=prot -> EAX=0/-1
SYS_SELECT          equ 123 ; Select:    EBX=nfds ECX=rfds EDX=wfds ESI=efds EDI=tv -> EAX=count
SYS_CLOCK_GETTIME   equ 124 ; ClkGetTime:EBX=clk ECX=timespec* -> EAX=0/-1
SYS_NANOSLEEP       equ 125 ; Nanosleep: EBX=rqtp ECX=rmtp -> EAX=0/-1
SYS_GETTIMEOFDAY    equ 126 ; Gtimeofday:EBX=timeval* ECX=tz* -> EAX=0
SYS_GETUID          equ 127 ; Getuid: -> EAX=uid
SYS_SETUID          equ 128 ; Setuid:    EBX=uid -> EAX=0/-1
SYS_GETGID          equ 129 ; Getgid: -> EAX=gid
SYS_SETGID          equ 130 ; Setgid:    EBX=gid -> EAX=0/-1
SYS_GETEUID         equ 131 ; Geteuid: -> EAX=euid
SYS_GETEGID         equ 132 ; Getegid: -> EAX=egid
SYS_ACCESS          equ 133 ; Access:    EBX=path ECX=mode -> EAX=0/-1
SYS_PIPE2           equ 134 ; Pipe2:     EBX=pipefd[2] ECX=flags -> EAX=0/-1

; --- v10.0 Burrows Desktop 2.0 compositor surfaces ---
SYS_SURFACE_CREATE  equ 135 ; Reserved desktop ABI slot; returns -1
SYS_SURFACE_COMMIT  equ 136 ; Reserved desktop ABI slot; returns -1
SYS_SURFACE_DESTROY equ 137 ; Reserved desktop ABI slot; returns -1
SYS_SURFACE_MOVE    equ 138 ; Reserved desktop ABI slot; returns -1
SYS_SURFACE_RESIZE  equ 139 ; Reserved desktop ABI slot; returns -1
SYS_ALARM           equ 140 ; alarm():        EBX=seconds (0=cancel) -> EAX=prev_secs
; --- v10.0 HBFS v3 extended attributes ---
SYS_GETXATTR        equ 141 ; Getxattr: EBX=file ECX=key EDX=val_buf ESI=max -> EAX=len/-1
SYS_SETXATTR        equ 142 ; Setxattr: EBX=file ECX=key EDX=val_ptr        -> EAX=0/-1
; --- v11.0 user-space signal delivery ---
SYS_SIGACTION       equ 143 ; sigaction(): EBX=signum ECX=handler EDX=old_ptr -> EAX=0/-1
SYS_SIGRETURN       equ 144 ; sigreturn(): (no args) — return from signal handler

; --- v12.0 POSIX compliance (145-180) ---
SYS_FSTAT           equ 145 ; fstat(fd, stat_buf) -> 0/-1
SYS_FTRUNCATE       equ 146 ; ftruncate(fd, size) -> 0/-1
SYS_FCHMOD          equ 147 ; fchmod(fd, mode) -> 0/-1
SYS_FCHOWN          equ 148 ; fchown(fd, uid, gid) -> 0/-1
SYS_FSYNC           equ 149 ; fsync(fd) -> 0/-1
SYS_LINK            equ 150 ; link(old, new) -> 0/-1
SYS_ISATTY          equ 151 ; isatty(fd) -> 1/0
SYS_SETSID          equ 152 ; setsid() -> sid/-1
SYS_GETSID          equ 153 ; getsid(pid) -> sid/-1
SYS_WAIT            equ 154 ; wait(status*) -> pid/-1
SYS_PAUSE           equ 155 ; pause() -> -1
SYS_UMASK           equ 156 ; umask(mask) -> old_mask
SYS_SIGPENDING      equ 157 ; sigpending(set*) -> 0
SYS_SIGSUSPEND      equ 158 ; sigsuspend(mask*) -> -1
SYS_SETITIMER       equ 159 ; setitimer(which, new*, old*) -> 0/-1
SYS_GETITIMER       equ 160 ; getitimer(which, cur*) -> 0/-1
SYS_SETENV          equ 161 ; setenv(name, val, over) -> 0/-1
SYS_UNSETENV        equ 162 ; unsetenv(name) -> 0
SYS_UNAME           equ 163 ; uname(utsname*) -> 0/-1
SYS_UTIME           equ 164 ; utime(path, utimbuf*) -> 0/-1
SYS_SYSCONF         equ 165 ; sysconf(name) -> value/-1
SYS_SETEUID         equ 166 ; seteuid(euid) -> 0/-1
SYS_SETEGID         equ 167 ; setegid(egid) -> 0/-1
SYS_SETREUID        equ 168 ; setreuid(ruid, euid) -> 0/-1
SYS_SETREGID        equ 169 ; setregid(rgid, egid) -> 0/-1
SYS_SENDTO          equ 170 ; sendto(fd,buf,len,fl,addr) -> bytes/-1
SYS_RECVFROM        equ 171 ; recvfrom(fd,buf,len,fl,from) -> bytes/-1
SYS_SETSOCKOPT      equ 172 ; setsockopt(fd,lvl,opt,val,len) -> 0/-1
SYS_GETSOCKOPT      equ 173 ; getsockopt(fd,lvl,opt,val*,len*) -> 0/-1
SYS_GETSOCKNAME     equ 174 ; getsockname(fd,addr,len*) -> 0/-1
SYS_GETPEERNAME     equ 175 ; getpeername(fd,addr,len*) -> 0/-1
SYS_SHUTDOWN        equ 176 ; shutdown(fd,how) -> 0/-1
SYS_TCGETATTR       equ 177 ; tcgetattr(fd,termios*) -> 0/-1
SYS_TCSETATTR       equ 178 ; tcsetattr(fd,act,termios*) -> 0/-1
SYS_TCDRAIN         equ 179 ; tcdrain(fd) -> 0/-1
SYS_TCFLUSH         equ 180 ; tcflush(fd,queue) -> 0/-1
SYS_GETERRNO        equ 181 ; geterrno() -> EAX=per-task errno
SYS_EXECVE          equ 182 ; execve(path,argv,envp) -> no return / -1
SYS_TCSETPGRP       equ 183 ; tcsetpgrp(pgid) -> 0/-1 (-1 = no foreground job)
SYS_TCGETPGRP       equ 184 ; tcgetpgrp() -> EAX=foreground pgid
SYS_MMAP_FILE       equ 185 ; mmap_file(path,len,prot,off) -> EAX=addr/-1 (prot may include MF_SHARED)
SYS_FAULTINJECT  equ 186        ; Fault injection: EBX=op ECX=count -> EAX=0/-1 (P10 tests)

; --- M1: the executive (objects, handles, waits, tokens) ------------------
; A handle is (generation << 18) | (index << 2), so it is never a small
; integer. A failure is -1 in EAX and an mv_status in EDX.
SYS_OBJECT_CREATE   equ 187     ; create(name, type, rights, disposition) -> handle
SYS_OBJECT_OPEN     equ 188     ; open(name, rights) -> handle
SYS_OBJECT_CLOSE    equ 189     ; close(handle) -> 0/-1
SYS_OBJECT_DUP      equ 190     ; dup(handle, narrower rights) -> handle
SYS_OBJECT_QUERY    equ 191     ; query(handle, buf, len) -> bytes/-1
SYS_WAIT_ONE        equ 192     ; wait_one(handle, ticks) -> 0/WAIT_TIMEOUT
SYS_WAIT_ANY        equ 193     ; wait_any(handles, count, ticks) -> index
SYS_WAIT_ALL        equ 194     ; wait_all(handles, count, ticks) -> 0
SYS_EVENT_SET       equ 195     ; event_set(handle) -> 0/-1
SYS_EVENT_RESET     equ 196     ; event_reset(handle) -> 0/-1
SYS_MUTANT_RELEASE  equ 197     ; mutant_release(handle) -> 0/-1
SYS_SEMAPHORE_RELEASE equ 198   ; semaphore_release(handle, count) -> 0/-1
SYS_OBJECT_STATS    equ 199     ; object_stats(buf, len) -> bytes/-1
SYS_TOKEN_QUERY     equ 200     ; token_query(buf) -> 0/-1
SYS_SVC_CONTROL     equ 201     ; svc_control(op) -> 0/1/2, -1 if not a service
SYS_LOG_WRITE     equ 202 ; Write to Chronicle: EBX=level(0..3) ECX=text -> EAX=0/-1
SYS_SETT          equ 203 ; Config store: EBX=op(0 get,1 set) ECX=path EDX=buf ESI=size
; Threads: a second task sharing the caller's address space (EXEC.md section 6)
SYS_CLONE         equ 204 ; clone(entry,stack,flags) -> tid in the caller, 0 in the thread
SYS_THREAD_EXIT   equ 205 ; thread_exit(status) -> ends this thread, not the process
SYS_THREAD_DETACH equ 206 ; thread_detach(tid) -> 0/-1, no status is kept for a joiner
SYS_THREAD_SETPRIO equ 207 ; thread_setprio(tid, prio) -> old prio/-1
SYS_THREAD_CANCEL equ 208 ; thread_cancel(tid) -> 0/-1, a request the thread observes
SYS_TESTCANCEL    equ 209 ; testcancel() -> 1 and the request is cleared, or 0
SYS_PRISM equ 210 ; HB Prism client ABI
SYS_READDIR_PATH equ 211 ; EBX=absolute path, ECX=ordinal, EDX=name, ESI=capacity, EDI=path bytes
; Object types
OBJ_TYPE_DIRECTORY  equ 0
OBJ_TYPE_EVENT      equ 1
OBJ_TYPE_MUTANT     equ 2
OBJ_TYPE_SEMAPHORE  equ 3
OBJ_TYPE_TIMER      equ 4
OBJ_TYPE_TOKEN      equ 5
OBJ_TYPE_PROCESS    equ 6
OBJ_TYPE_SYMLINK    equ 7
OBJ_TYPE_FILE       equ 8
OBJ_TYPE_COUNT      equ 9

; Generic rights. MV_RIGHTS_ALL is a flag on the desired-rights argument, not
; a mask: the type maps it to the rights it actually defines.
R_QUERY_STATE       equ 0x0001
R_SET_STATE         equ 0x0002
R_READ_DATA         equ 0x0004
R_WRITE_DATA        equ 0x0008
R_EXECUTE           equ 0x0010
R_DELETE            equ 0x0020
R_READ_ATTR         equ 0x0040
R_WRITE_ATTR        equ 0x0080
R_SYNCHRONIZE       equ 0x0100
R_ALL               equ 0x00010000

; Create flags, in EDI
OCF_EVENT_MANUAL    equ 0x0001
OCF_EVENT_SIGNALLED equ 0x0002

; Create dispositions
OD_OPEN             equ 1
OD_CREATE           equ 2
OD_OPEN_IF          equ 3
OD_SUPERSEDE        equ 4
OD_OVERWRITE_IF     equ 5

; Wait results
WAIT_TIMEOUT        equ -1
WAIT_USER_APC       equ -2
WAIT_FAILED         equ -3

; sysconf name constants
_SC_ARG_MAX         equ 0
_SC_CHILD_MAX       equ 1
_SC_CLK_TCK         equ 2
_SC_NGROUPS_MAX     equ 3
_SC_OPEN_MAX        equ 4
_SC_PAGESIZE        equ 28
_SC_PAGE_SIZE       equ 28

; errno values (POSIX E-values; kept in sync with kernel.asm by
; tools/validate_syscalls.py). After a syscall returns -1, read the recorded
; error with SYS_GETERRNO.
EPERM               equ 1
ENOENT              equ 2
ESRCH               equ 3
EINTR               equ 4
EIO                 equ 5
ENXIO               equ 6
ENOEXEC             equ 8
EBADF               equ 9
ECHILD              equ 10
EAGAIN              equ 11
EWOULDBLOCK         equ EAGAIN
ENOMEM              equ 12
EACCES              equ 13
EFAULT              equ 14
EBUSY               equ 16
EEXIST              equ 17
EXDEV               equ 18
ENODEV              equ 19
ENOTDIR             equ 20
EISDIR              equ 21
EINVAL              equ 22
ENFILE              equ 23
EMFILE              equ 24
ENOTTY              equ 25
EFBIG               equ 27
ENOSPC              equ 28
ESPIPE              equ 29
EROFS               equ 30
EMLINK              equ 31
EPIPE               equ 32
ERANGE              equ 34
ENAMETOOLONG        equ 36
ENOSYS              equ 38
ENOTEMPTY           equ 39
ELOOP               equ 40

; setitimer which values
ITIMER_REAL         equ 0

; shutdown() how values
SHUT_RD             equ 0
SHUT_WR             equ 1
SHUT_RDWR           equ 2

; AF_INET
AF_INET             equ 2

; termios c_lflag bits
ISIG_FLAG           equ 0x01
ICANON_FLAG         equ 0x02
ECHO_FLAG           equ 0x08
ECHOE_FLAG          equ 0x10
ECHOK_FLAG          equ 0x20

; SYS_ACCESS mode bits
ACC_F_OK            equ 0   ; existence check only
ACC_R_OK            equ 4   ; read permission
ACC_W_OK            equ 2   ; write permission
ACC_X_OK            equ 1   ; execute permission

; SYS_FCNTL command codes
FCNTL_F_DUPFD       equ 0
FCNTL_F_GETFL       equ 3
FCNTL_F_SETFL       equ 4

; SYS_MMAP protection flags
PROT_NONE           equ 0
PROT_READ           equ 1
PROT_WRITE          equ 2
PROT_EXEC           equ 4

; SYS_MMAP mapping type flags
MAP_SHARED          equ 0x01
MAP_PRIVATE         equ 0x02
MAP_ANONYMOUS       equ 0x20
MAP_ANON            equ MAP_ANONYMOUS

; SYS_MMAP_FILE: OR this into the protection mask to get write-back semantics
; (writes through the mapping reach the file when the mapping is released).
MF_SHARED           equ 0x10

; SYS_CLOCK_GETTIME clock IDs
CLOCK_REALTIME      equ 0
CLOCK_MONOTONIC     equ 1

; v4.0 Priority levels
PRIO_HIGH       equ 0
PRIO_NORMAL     equ 1
PRIO_LOW        equ 2
PRIO_IDLE       equ 3

; v4.0 Signal numbers
SIGINT          equ 2
SIGKILL         equ 9
SIGUSR1         equ 10
SIGUSR2         equ 12
SIGALRM         equ 14
SIGTERM         equ 15
SIGCHLD         equ 17
SIGTSTP         equ 20
SIGCONT         equ 25

; v11.0 Signal dispositions (for SYS_SIGACTION ECX)
SIG_DFL         equ 0           ; Restore default action
SIG_IGN         equ 1           ; Ignore this signal

; Audio format flags (for SYS_AUDIO_PLAY EDX)
SB_FMT_16BIT    equ (1 << 16)
SB_FMT_STEREO   equ (1 << 17)
SB_FMT_SIGNED   equ (1 << 18)

; SYS_GUI sub-functions (EBX)
GUI_CREATE_WINDOW  equ 0        ; ECX=x|y EDX=w|h ESI=title -> EAX=win_id
GUI_DESTROY_WINDOW equ 1        ; ECX=win_id
GUI_FILL_RECT      equ 2        ; ECX=win_id EDX=x|y ESI=w|h EDI=color
GUI_DRAW_TEXT      equ 3        ; ECX=win_id EDX=x|y ESI=text EDI=color
GUI_POLL_EVENT     equ 4        ; -> EAX=type EBX=param1 ECX=param2
GUI_GET_THEME      equ 5        ; ECX=dest_buf
GUI_SET_THEME      equ 6        ; ECX=src_buf
GUI_DRAW_PIXEL     equ 7        ; ECX=win_id EDX=x|y ESI=color
GUI_DRAW_LINE      equ 8        ; ECX=win_id EDX=x1|y1 ESI=x2|y2 EDI=color
GUI_COMPOSE        equ 9        ; Compose desktop to backbuffer
GUI_FLIP           equ 10       ; Flip backbuffer to screen
GUI_DESKTOP        equ 11       ; Reserved
GUI_DRAW_BUTTON    equ 20       ; ECX=win_id ESI=param_block
GUI_DRAW_CHECKBOX  equ 21       ; ECX=win_id ESI=param_block
GUI_DRAW_PROGRESS  equ 22       ; ECX=win_id ESI=param_block
GUI_DRAW_TEXTBOX   equ 23       ; ECX=win_id ESI=param_block
GUI_DRAW_LISTBOX   equ 24       ; ECX=win_id ESI=param_block
GUI_DRAW_LABEL     equ 25       ; ECX=win_id ESI=param_block
GUI_DRAW_RECT      equ 26       ; ECX=win_id ESI=param_block
GUI_LAUNCH         equ 30       ; ESI=program name -> EAX=pid (spawns GUI task)
GUI_EXIT_DESKTOP   equ 31       ; Leave Burrows, back to the shell
GUI_SET_TITLE      equ 32       ; ECX=win_id ESI=title -> retitle your window

; GUI event types
EVT_NONE        equ 0
EVT_MOUSE_CLICK equ 1
EVT_MOUSE_MOVE  equ 2
EVT_KEY_PRESS   equ 3
EVT_CLOSE       equ 4

; VGA constants
VGA_BASE        equ 0xB8000
VGA_WIDTH       equ 80
VGA_HEIGHT      equ 25

; Arrow key codes
KEY_UP          equ 0x80
KEY_DOWN        equ 0x81
KEY_PGUP        equ 0x84        ; v9.0: Page Up
KEY_PGDN        equ 0x85        ; v9.0: Page Down
KEY_LEFT        equ 0x82
KEY_RIGHT       equ 0x83

; Function key codes
KEY_F1          equ 0x84
KEY_F2          equ 0x85
KEY_F3          equ 0x86
KEY_F4          equ 0x87
KEY_F5          equ 0x88
KEY_F6          equ 0x89
KEY_F7          equ 0x8A
KEY_F8          equ 0x8B
KEY_F9          equ 0x8C
KEY_F10         equ 0x8D

; Default color
COLOR_DEFAULT   equ 0x07

; File types (for SYS_FWRITE and SYS_STAT)
FTYPE_TEXT      equ 1
FTYPE_DIR       equ 2
FTYPE_EXEC      equ 3
FTYPE_BATCH     equ 4
FTYPE_LINK      equ 5

;---------------------------------------
; Shared print_dec: print EAX as decimal
; Clobbers no registers (uses pushad/popad)
;---------------------------------------
print_dec:
        pushad
        xor ecx, ecx
        mov ebx, 10
        test eax, eax
        jnz .pd_nonzero
        mov eax, SYS_PUTCHAR
        mov ebx, '0'
        int 0x80
        jmp .pd_done
.pd_nonzero:
.pd_push:
        xor edx, edx
        div ebx
        push edx
        inc ecx
        test eax, eax
        jnz .pd_push
.pd_pop:
        pop ebx
        add ebx, '0'
        mov eax, SYS_PUTCHAR
        int 0x80
        dec ecx
        jnz .pd_pop
.pd_done:
        popad
        ret
