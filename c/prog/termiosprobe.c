#include <termios.h>
#include <mv/syscall.h>
#include <errno.h>
#include <string.h>
int main(void) {
    struct termios orig, edit, actual;
    if(tcgetattr(-1,&orig)!=-1 || errno!=EBADF ||
       tcgetattr(3,&orig)!=-1 || errno!=ENOTTY ||
       tcgetattr(0,0)!=-1 || errno!=EFAULT ||
       mv_syscall(SYS_TCGETATTR,(u32)-1,(u32)&orig,0,0,0)!=-1 ||
       mv_syscall(SYS_TCGETATTR,0,1,0,0,0)!=-1 ||
       tcgetattr(0,&orig)!=0) goto fail;
    if(!(orig.c_lflag&ICANON) || orig.c_cc[VERASE]!=8 || orig.c_cc[VMIN]!=1) goto fail;
    edit=orig; edit.c_lflag^=ECHO;
    if(tcsetattr(0,TCSANOW,&edit)!=0) goto fail;
    int rc=tcgetattr(0,&actual);
    int restore=tcsetattr(0,TCSANOW,&orig);
    if(rc || restore || memcmp(&edit,&actual,sizeof edit)) goto fail;
    mv_print("NANO_TERMIOS_SHADOW_OK\n"); return 0;
fail:
    mv_print("NANO_TERMIOS_SHADOW_FAIL\n"); return 1;
}
