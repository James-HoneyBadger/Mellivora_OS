#include <wchar.h>
#include <errno.h>
#include <stdio.h>
int main(void) {
    wchar_t w=0; mbstate_t s={0}; char c=0;
    if(mbrtowc(&w,"A",1,&s)!=1 || w!=L'A' || !mbsinit(&s)) return 1;
    if(mbrtowc(&w,"A",0,&s)!=(size_t)-2 || mbrtowc(&w,"",1,&s)!=0 || w) return 2;
    if(mbrtowc(&w,"\xc3",1,&s)!=(size_t)-1 || errno!=EILSEQ) return 3;
    if(wcrtomb(&c,L'Z',&s)!=1 || c!='Z' || wcrtomb(&c,0x100,&s)!=(size_t)-1) return 4;
    if(wcslen(L"abc")!=3 || wcscmp(L"abc",L"abd")>=0 || wcwidth(L'A')!=1 || wcwidth(7)!=-1) return 5;
    wchar_t buf[4]; const char *src="ab"; const char *initial=src;
    if(mbsrtowcs(0,&src,0,&s)!=2 || src!=initial) return 6;
    if(mbsrtowcs(buf,&src,1,&s)!=1 || *src!='b' || buf[0]!=L'a')return 7;
    if(mbsrtowcs(buf,&src,4,&s)!=1 || src || buf[1]!=0)return 8;
    const wchar_t *ws=L"XY"; char cb[4]; if(wcsrtombs(cb,&ws,4,&s)!=2||ws||cb[2])return 9;
    puts("GNU_WCHAR_C_LOCALE_OK"); return 0;
}
