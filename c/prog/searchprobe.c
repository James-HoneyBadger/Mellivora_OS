#include <search.h>
#include <stdio.h>
static int vals[]={4,2,6,1,3,5,7}; static int visits;
static int cmp(const void *a,const void *b){int x=*(const int *)a,y=*(const int *)b;return (x>y)-(x<y);}
static void visit(const void *n,VISIT kind,int d){(void)n;(void)d;if(kind==leaf||kind==preorder)++visits;}
int main(void){void *root=0;for(int i=0;i<7;i++){void *p=tsearch(vals+i,&root,cmp);if(!p||*(const int **)p!=vals+i)return 1;} if(tsearch(vals,&root,cmp)!=root)return 2;twalk(root,visit);if(visits!=7)return 3;tdelete(vals,&root,cmp);if(tfind(vals,&root,cmp))return 4;for(int i=1;i<7;i++){if(!tfind(vals+i,&root,cmp))return 5;tdelete(vals+i,&root,cmp);}if(root)return 6;puts("GNU_SEARCH_TREE_OK");return 0;}
