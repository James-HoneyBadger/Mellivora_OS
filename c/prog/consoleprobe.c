#include <mv/console.h>
int main(void) {
    if (MV_CONSOLE_WIDTH != 80 || MV_CONSOLE_HEIGHT != 25 ||
        mv_console_set_cursor(80,0) != -1 ||
        mv_console_set_cursor(0,25) != -1 ||
        mv_console_set_cursor((u32)-1,0) != -1) return 1;
    mv_print("MV_CONSOLE_PROBE_OK\n");
    return 0;
}
