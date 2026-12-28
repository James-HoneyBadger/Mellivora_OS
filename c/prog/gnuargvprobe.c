#include <mv/args.h>
#include <mv/syscall.h>
#include <mv/string.h>
#include <mv/types.h>

// Include our GNU argv header
#include "../../ports/gnu/mv_argv.h"

int main(void)
{
    char buf[MV_ARGS_BUFSZ];
    char *argv[MV_ARGS_MAX];

    // Test 1: Empty arguments
    buf[0] = '\0';
    int argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, MV_ARGS_MAX);
    if (argc != 1 || strcmp(argv[0], "test") != 0) {
        return -1;
    }

    // Test 2: Whitespace only
    strcpy(buf, "   \t  ");
    argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, MV_ARGS_MAX);
    if (argc != 1 || strcmp(argv[0], "test") != 0) {
        return -1;
    }

    // Test 3: Quoted spaces
    strcpy(buf, "'hello world' 'foo bar'");
    argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, MV_ARGS_MAX);
    if (argc != 3 || strcmp(argv[0], "test") != 0 ||
        strcmp(argv[1], "hello world") != 0 || strcmp(argv[2], "foo bar") != 0) {
        return -1;
    }

    // Test 4: Adjacent mixed segments
    strcpy(buf, "hello'world' foo");
    argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, MV_ARGS_MAX);
    if (argc != 3 || strcmp(argv[0], "test") != 0 ||
        strcmp(argv[1], "helloworld") != 0 || strcmp(argv[2], "foo") != 0) {
        return -1;
    }

    // Test 5: Empty quotes
    strcpy(buf, "''");
    argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, MV_ARGS_MAX);
    if (argc != 2 || strcmp(argv[0], "test") != 0 || strcmp(argv[1], "") != 0) {
        return -1;
    }

    // Test 6: Unmatched quotes
    strcpy(buf, "'hello");
    argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, MV_ARGS_MAX);
    if (argc != -1) {
        return -1;
    }

    // Test 7: Unterminated buffer (should be handled by our null check)
    memset(buf,'x',sizeof(buf));
    argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, MV_ARGS_MAX);
    if (argc != -1) {
        return -1;
    }

    // Test 8: Cap overflow
    strcpy(buf, "a b c d e f g h i j k l m n o p q r s t u v w x y z");
    argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, 5); // Only room for 4 args + null
    if (argc != -1) {
        return -1;
    }

    // Test 9: NULL terminator
    strcpy(buf, "a b c");
    argc = mv_gnu_split(buf, MV_ARGS_BUFSZ, "test", argv, MV_ARGS_MAX);
    if (argc != 4 || argv[4] != NULL) {
        return -1;
    }

    /* Minimum argv capacity, small buffers and a live quoted argument tail. */
    strcpy(buf,"");
    if (mv_gnu_split(buf,1,"test",argv,2)!=1 || argv[1]!=NULL ||
        mv_gnu_split(buf,1,"test",argv,1)!=-1) return 10;
    argc=mv_gnu_args("gnuargvprobe",buf,sizeof(buf),argv,MV_ARGS_MAX);
    if (argc!=3 || strcmp(argv[1],"native arg") || strcmp(argv[2],"tail") ||
        argv[3]!=NULL) return 11;
    // If we get here, all tests passed
    mv_print("MV_GNU_ARGV_OK\n");
    return 0;
}
