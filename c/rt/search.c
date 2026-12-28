/* POSIX search tree: node starts with the caller-owned key pointer. */
#include <search.h>
#include <stdlib.h>
typedef struct node { const void *key; struct node *left, *right; } node;
void *tsearch(const void *key, void **root, int (*cmp)(const void *,const void *)) {
    if(!root || !cmp) return NULL;
    node *n=*root, *parent=NULL; int c=0;
    while(n){ c=cmp(key,n->key); if(!c)return n; parent=n; n=c<0?n->left:n->right; }
    n=malloc(sizeof *n); if(!n)return NULL;
    n->key=key; n->left=n->right=NULL;
    if(!parent)*root=n; else if(c<0)parent->left=n; else parent->right=n;
    return n;
}
void *tfind(const void *key, void *const *root, int (*cmp)(const void *,const void *)) {
    if(!root || !cmp)return NULL;
    node *n=*root; while(n){int c=cmp(key,n->key);if(!c)return n;n=c<0?n->left:n->right;}return NULL;
}
void *tdelete(const void *key, void **root, int (*cmp)(const void *,const void *)) {
    if(!root || !cmp)return NULL;
    node *n=*root,*parent=NULL; int c=0;
    while(n && (c=cmp(key,n->key))!=0){parent=n;n=c<0?n->left:n->right;}
    if(!n)return NULL;
    node *replacement;
    if(n->left && n->right){
        node *p=n,*s=n->right;while(s->left){p=s;s=s->left;}
        n->key=s->key;if(p==n)p->right=s->right;else p->left=s->right;free(s);return parent?parent:n;
    }
    replacement=n->left?n->left:n->right;
    if(!parent)*root=replacement;else if(parent->left==n)parent->left=replacement;else parent->right=replacement;
    free(n);return parent?parent:replacement;
}
static void walk(const node *n,void (*visit)(const void *,VISIT,int),int depth){
    if(!n)return;
    if(!n->left&&!n->right){visit(n,leaf,depth);return;}
    visit(n,preorder,depth);walk(n->left,visit,depth+1);visit(n,postorder,depth);walk(n->right,visit,depth+1);visit(n,endorder,depth);
}
void twalk(const void *root,void (*visit)(const void *,VISIT,int)){if(visit)walk(root,visit,0);}
