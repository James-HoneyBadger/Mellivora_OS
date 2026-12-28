#include <stdio.h>
#include <string.h>
#include <errno.h>
int main(void){
 int a=0,b=0,n=-1;char c=0,s[8]; unsigned x=0;long long ll=0;
 if(sscanf("12;34R","%d;%d%c",&a,&b,&c)!=3||a!=12||b!=34||c!='R')return 1;
 if(sscanf("  -23 0x2a ABCxyz","%d %x %3s%n",&a,&x,s,&n)!=3||a!=-23||x!=42||strcmp(s,"ABC")||n!=14)return 2;
 if(sscanf("abc,77","%*3c,%d",&a)!=1||a!=77)return 3;
 if(sscanf("9223372036854775807","%lld",&ll)!=1||ll!=9223372036854775807LL)return 4;
 if(sscanf("","%d",&a)!=EOF||sscanf("z","%d",&a)!=0||sscanf("3","%d%d",&a,&b)!=1)return 5;
 if(sscanf("2147483648","%d",&a)!=0||errno!=ERANGE)return 6;
 if(sscanf("111/222/33","%d/%d/%d",&a,&b,&n)!=3||n!=33)return 7;
 puts("GNU_SCANF_NATIVE_OK");return 0;
}
