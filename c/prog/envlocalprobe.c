#include <stdlib.h>
#include <string.h>
#include <stdio.h>
int main(void){const char *n="__MV_LOCAL_QA";char v[]="one";if(setenv(n,v,1))return 1;v[0]='x';if(strcmp(getenv(n),"one"))return 2;if(setenv(n,"two",0)||strcmp(getenv(n),"one"))return 3;if(setenv(n,"two",1)||strcmp(getenv(n),"two"))return 4;if(unsetenv(n)||getenv(n))return 5;if(setenv("a=b","x",1)!=-1)return 6;puts("GNU_ENV_LOCAL_OK");return 0;}
