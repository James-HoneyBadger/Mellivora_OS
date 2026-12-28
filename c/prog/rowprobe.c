#include "../../ports/gnu/nano/mv_row.h"
int main(void) {
    if (mv_console_write_row(79,24,"X",1)!=-1 ||
        mv_console_write_row(79,0,"XX",2)!=-1 ||
        mv_console_write_row(0,0,"\t",1)!=-1 ||
        mv_console_write_row(0,0,"\xff",1)!=-1 ||
        mv_console_write_row(0,0,0,1)!=-1) return 1;
    if (mv_console_write_row(0,20,"ROW",3)!=0) return 2;
    mv_print("\nMV_NANO_ROW_OK\n");
    return 0;
}
