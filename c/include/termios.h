#ifndef MV_TERMIOS_H
#define MV_TERMIOS_H
#include <mv/types.h>
typedef u32 tcflag_t;
typedef u8 cc_t;
#define NCCS 20
struct termios { tcflag_t c_iflag,c_oflag,c_cflag,c_lflag; cc_t c_cc[NCCS]; };
MV_STATIC_ASSERT(sizeof(struct termios)==36, termios_size);
/* Kernel shadow ABI: stored attributes, not a complete line discipline. */
#define INLCR 0x40
#define IGNCR 0x80
#define ISTRIP 0x20
#define ICRNL 0x100
#define IXON  0x400
#define OPOST 1
#define ONLCR 4
#define CSIZE 0x30
#define CS8 0x30
#define ISIG  1
#define ICANON 2
#define ECHO 8
#define ECHOE 16
#define ECHOK 32
#define ECHONL 64
#define IEXTEN 0x8000
typedef u32 speed_t;
#define B0 0
#define B50 1
#define B75 2
#define B110 3
#define B134 4
#define B150 5
#define B200 6
#define B300 7
#define B600 8
#define B1200 9
#define B1800 10
#define B2400 11
#define B4800 12
#define B9600 15
#define CBAUD 0x0f
speed_t cfgetospeed(const struct termios *);
speed_t cfgetispeed(const struct termios *);
#define VINTR 0
#define VQUIT 1
#define VKILL 3
#define VEOF 4
#define VSTART 6
#define VSTOP 7
#define VERASE 8
#define VSUSP 10
#define VMIN 11
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
#define TCIFLUSH 0
#define TCOFLUSH 1
#define TCIOFLUSH 2
int tcgetattr(int,struct termios *);
int tcsetattr(int,int,const struct termios *);
int tcdrain(int);
int tcflush(int,int);
#endif
