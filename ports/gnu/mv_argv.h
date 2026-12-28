#ifndef MV_ARGV_H
#define MV_ARGV_H
#include <mv/args.h>
#include <mv/syscall.h>

/* Native flattened argument tail; quotes are grouping only, no escapes,
 * globbing or shell expansion. Buffer and argv must not overlap. An error
 * can leave the input compacted; callers must not use partial argv. */
static inline int mv_gnu_split(char *tail,u32 size,const char *prog,char **argv,u32 cap) {
    char *r,*w,*end;
    u32 argc=1;
    if (!tail || !prog || !argv || size==0 || size>512 || cap<2) return -1;
    for (end=tail; end<tail+size && *end; ++end) {}
    if (end==tail+size) return -1;
    argv[0]=(char *)prog;
    r=w=tail;
    while (r<end) {
        char quote=0;
        while (r<end && (*r==' ' || *r=='\t')) ++r;
        if (r==end) break;
        if (argc>=cap-1) goto bad;
        argv[argc++]=w;
        while (r<end) {
            char ch=*r++;
            if (quote) {
                if (ch==quote) quote=0;
                else *w++=ch;
            } else if (ch=='\'' || ch=='"') quote=ch;
            else if (ch==' ' || ch=='\t') break;
            else *w++=ch;
        }
        if (quote) goto bad;
        *w++='\0';
    }
    argv[argc]=NULL;
    return (int)argc;
bad:
    argv[0]=NULL;
    return -1;
}
static inline int mv_gnu_args(const char *prog,char *buf,u32 size,char **argv,int max) {
    i32 n;
    if (!prog || !buf || !argv || size<512 || max<2) return -1;
    n=mv_getargs(buf,512);
    if (n<0 || n>=512 || buf[n]!='\0') return -1;
    return mv_gnu_split(buf,512,prog,argv,(u32)max);
}
#endif
