#include <wchar.h>
#include <errno.h>
/* The runtime supports the C locale only. UTF-8 parity conversions are separate. */
size_t mbrtowc(wchar_t *wc, const char *s, size_t n, mbstate_t *ps)
{
    if (ps) ps->reserved=0;
    if (!s) return 0;
    if (!n) return (size_t)-2;
    unsigned char c=(unsigned char)*s;
    if (c>127) {errno=EILSEQ; return (size_t)-1;}
    if (wc) *wc=(wchar_t)c;
    return c?1:0;
}
size_t wcrtomb(char *s,wchar_t wc,mbstate_t *ps)
{
    if(ps) ps->reserved=0;
    if(!s) return 1;
    if((wint_t)wc>127) {errno=EILSEQ;return (size_t)-1;}
    *s=(char)wc; return 1;
}
size_t mbrlen(const char *s,size_t n,mbstate_t *ps){return mbrtowc(0,s,n,ps);}
int mbsinit(const mbstate_t *ps){return !ps || !ps->reserved;}
size_t wcsnlen(const wchar_t *s,size_t max){size_t n=0;while(n<max && s[n])++n;return n;}
size_t wcslen(const wchar_t *s){const wchar_t *p=s;while(*p)++p;return (size_t)(p-s);}
int wcscmp(const wchar_t *a,const wchar_t *b){while(*a && *a==*b){++a;++b;}return (*a>*b)-(*a<*b);}
wchar_t *wmemcpy(wchar_t *d,const wchar_t *s,size_t n){for(size_t i=0;i<n;++i)d[i]=s[i];return d;}
wchar_t *wmemset(wchar_t *d,wchar_t c,size_t n){for(size_t i=0;i<n;++i)d[i]=c;return d;}
int wcwidth(wchar_t c){return !c?0:((wint_t)c>=32 && (wint_t)c<=126?1:-1);}
wint_t btowc(int c){return c>=0&&c<=127?(wint_t)c:WEOF;}
int wctob(wint_t c){return c<=127?(int)c:-1;}
/* C locale is stateless. A dry-run must not change the source pointer. */
size_t mbsrtowcs(wchar_t *d,const char **src,size_t n,mbstate_t *ps){
    const unsigned char *p=(const unsigned char *)*src;
    size_t i=0;
    if(ps)ps->reserved=0;
    while(!d||i<n){
        unsigned char c=*p;
        if(c>127){if(d)*src=(const char *)p;errno=EILSEQ;return(size_t)-1;}
        if(!c){if(d){d[i]=0;*src=0;}return i;}
        if(d)d[i]=(wchar_t)c;
        ++p;++i;
    }
    *src=(const char *)p;return i;
}
size_t wcsrtombs(char *d,const wchar_t **src,size_t n,mbstate_t *ps){
    const wchar_t *p=*src;size_t i=0;
    if(ps)ps->reserved=0;
    while(!d||i<n){
        wchar_t c=*p;
        if((wint_t)c>127){if(d)*src=p;errno=EILSEQ;return(size_t)-1;}
        if(!c){if(d){d[i]=0;*src=0;}return i;}
        if(d)d[i]=(char)c;
        ++p;++i;
    }
    *src=p;return i;
}
size_t mbstowcs(wchar_t *d,const char *s,size_t n){return mbsrtowcs(d,&s,n,0);}
size_t wcstombs(char *d,const wchar_t *s,size_t n){return wcsrtombs(d,&s,n,0);}
#include <wctype.h>
#include <ctype.h>
#define WC_CLASS(w,c) int w(wint_t x){return x<=127&&c((int)x);}
WC_CLASS(iswalnum,isalnum)
WC_CLASS(iswalpha,isalpha)
WC_CLASS(iswcntrl,iscntrl)
WC_CLASS(iswdigit,isdigit)
WC_CLASS(iswlower,islower)
WC_CLASS(iswprint,isprint)
WC_CLASS(iswpunct,ispunct)
WC_CLASS(iswspace,isspace)
WC_CLASS(iswupper,isupper)
WC_CLASS(iswxdigit,isxdigit)
int iswblank(wint_t x){return x==' '||x=='\t';}
int iswgraph(wint_t x){return x>=33&&x<=126;}
wint_t towlower(wint_t x){return x<=127?(wint_t)tolower((int)x):x;}
wint_t towupper(wint_t x){return x<=127?(wint_t)toupper((int)x):x;}
