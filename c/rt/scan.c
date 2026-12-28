/* C-locale string scanf: integers, c, s, n, literal %, suppression and widths.
 * Floating point, scansets, wide input and pointers are not implemented.
 * Unsupported conversions stop with ENOTSUP; invalid numeric range stops
 * without assignment. Input and format are NUL-terminated strings. */
#include <stdio.h>
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <sys/types.h>
#include <string.h>

enum len { L_INT,L_HH,L_H,L_L,L_LL,L_J,L_Z,L_T };
static unsigned digit(unsigned char c) {
    if(c>='0'&&c<='9') return c-'0';
    if(c>='a'&&c<='f') return c-'a'+10;
    if(c>='A'&&c<='F') return c-'A'+10;
    return 99;
}
#define SIGNED_STORE(v) do { switch(l){ \
 case L_HH:*va_arg(ap,signed char*)=(signed char)(v);break; \
 case L_H:*va_arg(ap,short*)=(short)(v);break; \
 case L_L:*va_arg(ap,long*)=(long)(v);break; \
 case L_LL:*va_arg(ap,long long*)=(long long)(v);break; \
 case L_J:*va_arg(ap,intmax_t*)=(intmax_t)(v);break; \
 case L_Z:*va_arg(ap,ssize_t*)=(ssize_t)(v);break; \
 case L_T:*va_arg(ap,ptrdiff_t*)=(ptrdiff_t)(v);break; \
 default:*va_arg(ap,int*)=(int)(v);break; }}while(0)
#define UNSIGNED_STORE(v) do { switch(l){ \
 case L_HH:*va_arg(ap,unsigned char*)=(unsigned char)(v);break; \
 case L_H:*va_arg(ap,unsigned short*)=(unsigned short)(v);break; \
 case L_L:*va_arg(ap,unsigned long*)=(unsigned long)(v);break; \
 case L_LL:*va_arg(ap,unsigned long long*)=(unsigned long long)(v);break; \
 case L_J:*va_arg(ap,uintmax_t*)=(uintmax_t)(v);break; \
 case L_Z:*va_arg(ap,size_t*)=(size_t)(v);break; \
 case L_T:*va_arg(ap,unsigned int*)=(unsigned int)(v);break; \
 default:*va_arg(ap,unsigned int*)=(unsigned int)(v);break; }}while(0)

int vsscanf(const char *s,const char *fmt,va_list ap)
{
    int assigned=0, converted=0;
    const char *start=s;
    if(!s||!fmt){errno=EINVAL;return EOF;}
    while(*fmt) {
        if(isspace((unsigned char)*fmt)){while(isspace((unsigned char)*fmt))++fmt;while(isspace((unsigned char)*s))++s;continue;}
        if(*fmt!='%'){if(!*s)return converted?assigned:EOF;if(*s!=*fmt)return assigned;++s;++fmt;continue;}
        ++fmt;
        if(*fmt=='%'){if(!*s)return converted?assigned:EOF;if(*s!='%')return assigned;++s;++fmt;continue;}
        int suppress=0,haswidth=0;
        if(*fmt=='*'){suppress=1;++fmt;}
        size_t width=0;
        while(isdigit((unsigned char)*fmt)){
            haswidth=1; unsigned x=(unsigned)(*fmt++-'0');
            if(width>((size_t)-1-x)/10)width=(size_t)-1;else width=width*10+x;
        }
        if(haswidth&&!width){errno=EINVAL;return assigned;}
        if(!haswidth)width=(size_t)-1;
        enum len l=L_INT;
        if(*fmt=='h'){++fmt;l=L_H;if(*fmt=='h'){++fmt;l=L_HH;}}
        else if(*fmt=='l'){++fmt;l=L_L;if(*fmt=='l'){++fmt;l=L_LL;}}
        else if(*fmt=='j'){++fmt;l=L_J;}
        else if(*fmt=='z'){++fmt;l=L_Z;}
        else if(*fmt=='t'){++fmt;l=L_T;}
        char spec=*fmt;
        if(!spec){errno=EINVAL;return assigned;}
        ++fmt;
        if(spec=='n'){if(!suppress)SIGNED_STORE((size_t)(s-start));continue;}
        if(spec!='c')while(isspace((unsigned char)*s))++s;
        if(!*s)return converted?assigned:EOF;
        if(spec=='c'||spec=='s'){
            if(l!=L_INT){errno=ENOTSUP;return assigned;}
            if(spec=='c'&&!haswidth)width=1;
            size_t n=0;while(n<width&&s[n]&&(spec=='c'||!isspace((unsigned char)s[n])))++n;
            if(!n||(spec=='c'&&n!=width))return converted?assigned:EOF;
            if(!suppress){char *d=va_arg(ap,char*);memcpy(d,s,n);if(spec=='s')d[n]=0;++assigned;}
            s+=n;converted=1;continue;
        }
        unsigned base=10;int sig=(spec=='d'||spec=='i'),neg=0;
        if(spec=='i')base=0;else if(spec=='o')base=8;else if(spec=='x'||spec=='X')base=16;
        else if(spec!='d'&&spec!='u'){errno=ENOTSUP;return assigned;}
        const char *p=s;
        if(width&&(*p=='+'||*p=='-')){neg=*p=='-';++p;--width;}
        if(width>=3&&*p=='0'&&(base==0||base==16)&&(p[1]=='x'||p[1]=='X')&&digit((unsigned char)p[2])<16){p+=2;width-=2;base=16;}
        if(!base)base=(*p=='0')?8:10;
        unsigned long long value=0; size_t n=0;
        while(n<width&&p[n]){
            unsigned x=digit((unsigned char)p[n]);if(x>=base)break;
            if((base==10&&(value>1844674407370955161ULL||(value==1844674407370955161ULL&&x>5)))||
               (base==8&&value>(~0ULL>>3))||(base==16&&value>(~0ULL>>4))){errno=ERANGE;return assigned;}
            value=value*base+x;++n;
        }
        if(!n)return assigned;
        unsigned bits=l==L_HH?8:l==L_H?16:(l==L_LL||l==L_J?64:32);
        unsigned long long max=bits==64?~0ULL:((1ULL<<bits)-1);
        if(sig)max=(max>>1)+(unsigned)neg;
        if(value>max){errno=ERANGE;return assigned;}
        if(neg)value=0ULL-value;
        if(!suppress){if(sig)SIGNED_STORE(value);else UNSIGNED_STORE(value);++assigned;}
        s=p+n;converted=1;
    }
    return assigned;
}
int sscanf(const char *s,const char *fmt,...)
{
    va_list ap;va_start(ap,fmt);int rc=vsscanf(s,fmt,ap);va_end(ap);return rc;
}
