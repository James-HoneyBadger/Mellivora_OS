vga_cursor_x:   resd 1
vga_cursor_y:   resd 1
vga_color:      resb 1
default_color:  resb 1
prog_saved_color:   resb 1      ; default_color when a foreground program started
prog_color_saved:   resb 1      ; 1 while prog_saved_color is waiting to be restored
prog_color_persist: resb 1      ; set by SYS_SETCOLOR with SETCOLOR_PERSIST
