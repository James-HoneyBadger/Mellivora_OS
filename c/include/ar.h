#ifndef MV_AR_H
#define MV_AR_H
/* Portable System V/BSD ar archive wire format. All numeric fields are ASCII. */
#define ARMAG "!<arch>\n"
#define SARMAG 8
#define ARFMAG "`\n"
struct ar_hdr {
    char ar_name[16];
    char ar_date[12];
    char ar_uid[6];
    char ar_gid[6];
    char ar_mode[8];
    char ar_size[10];
    char ar_fmag[2];
};
_Static_assert(sizeof(struct ar_hdr) == 60, "ar wire record");
#endif
