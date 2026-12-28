#include <termios.h>
#include <mv/syscall.h>
#include <errno.h>
static int valid_fd(int fd) {
    if(fd>=0 && fd<=2) return 1;
    errno=fd<0?EBADF:ENOTTY; return 0;
}
static int status(i32 rc) { if(rc==0) return 0; errno=EIO; return -1; }
int tcgetattr(int fd,struct termios *p) {
    if(!valid_fd(fd)) return -1;
    if(!p) { errno=EFAULT; return -1; }
    return status(mv_syscall(SYS_TCGETATTR,(u32)fd,(u32)p,0,0,0));
}
int tcsetattr(int fd,int action,const struct termios *p) {
    if(!valid_fd(fd)) return -1;
    if(!p) { errno=EFAULT; return -1; }
    if(action!=TCSANOW && action!=TCSADRAIN && action!=TCSAFLUSH) { errno=EINVAL; return -1; }
    return status(mv_syscall(SYS_TCSETATTR,(u32)fd,(u32)action,(u32)p,0,0));
}
int tcdrain(int fd) {
    if(!valid_fd(fd)) return -1;
    return status(mv_syscall(SYS_TCDRAIN,(u32)fd,0,0,0,0));
}
int tcflush(int fd,int queue) {
    if(!valid_fd(fd)) return -1;
    if(queue<TCIFLUSH || queue>TCIOFLUSH) { errno=EINVAL; return -1; }
    return status(mv_syscall(SYS_TCFLUSH,(u32)fd,(u32)queue,0,0,0));
}

/* The virtual console has one shadow speed, not independently clocked RX/TX. */
speed_t cfgetospeed(const struct termios *p){return p->c_cflag & CBAUD;}
speed_t cfgetispeed(const struct termios *p){return cfgetospeed(p);}
