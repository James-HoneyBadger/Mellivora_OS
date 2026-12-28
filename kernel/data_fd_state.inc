fd_table:       resb FD_MAX * FD_ENTRY_SIZE
; Shell private fd table snapshot (saved/restored on shell↔task context switches)
shell_fd_table: resb FD_MAX * FD_ENTRY_SIZE
; Shell snapshot of the VFS virtual-fd table (same lifetime as shell_fd_table)
shell_vfd_table: resb FD_PAGE_VFD_BYTES
