/* Private to the CardPull core: shared between cardpull.c and trx.c. */
#ifndef CP_INTERNAL_H
#define CP_INTERNAL_H
#include "cardpull.h"
#include "cp_port.h"
#include <stdio.h>

enum { CP_KIND_DEVA = 0, CP_KIND_TRX = 1 };

struct cp_card {
    int      kind;                /* CP_KIND_* */
    /* transmitter (TRX/ZFR) cards */
    uint32_t trx_wrap;            /* sectors in the circular audio area */
    int      trx_nmax;            /* directory slots */
    int      trx_group;           /* sectors per directory group (512) */
    char     zdir[1024];          /* folder containing ZDIR.ZZZ and ZBLK files */
    FILE    *dirf;
    uint32_t dir_base, folder_base, audio_base;
    uint64_t capacity_sectors;
    char     label[64];
    uint64_t file_sectors;        /* sectors per ZBLK file */
    int      nfiles;
    int      ntakes, cap;
    cp_take *takes;
    cp_take *orig;                /* the takes as read, kept from the first edit on (NULL before) */
    /* open audio file cache */
    FILE    *af;
    int      af_num;
    /* read-ahead: a 1 MB piece of the open ZBLK file, so the card is read in big
       pieces instead of 512-byte sectors (much faster from SD card readers) */
    uint8_t *ra;
    uint64_t ra_off;           /* byte offset of ra[0] in file af_num */
    size_t   ra_len;           /* valid bytes in ra (0 = empty) */
};

#define copy_str     cp__copy_str
#define seterr       cp__seterr
#define add_take     cp__add_take
#define read_audio   cp__read_audio
#define ub_date      cp__ub_date
#define mkdir_p      cp__mkdir_p
#define FPS_BEXT     cp__FPS_BEXT
#define FPS_IXML     cp__FPS_IXML

void cp__copy_str(char *dst, const uint8_t *src, size_t n);
void cp__seterr(char *err, size_t n, const char *fmt, const char *a);
int  cp__add_take(cp_card *c, const cp_take *t);
int  cp__read_audio(cp_card *c, uint64_t lba, int n, uint8_t *buf);
int  cp__ub_date(uint32_t ub, int compat, int *y, int *m, int *d);
int  cp__mkdir_p(const char *path);
extern const char *const cp__FPS_BEXT[7];
extern const char *const cp__FPS_IXML[7];

/* encode.c — MP3 (LAME) and AAC (macOS) output */
typedef struct cp_enc cp_enc;
const char *cp__ext(const cp_options *o);
uint32_t    cp__enc_rate(uint32_t rate, int *resample);
cp_enc     *cp__enc_open(const char *path, const cp_options *o, uint32_t rate, int ch, const cp_take *t,
                         const char *title, const char *artist, char *err, size_t errlen);
int         cp__enc_write(cp_enc *e, const int32_t *buf, int stride, int first, size_t frames);
int         cp__enc_close(cp_enc *e, int ok);

/* trx.c */
int  cp__trx_open(cp_card *c, const uint8_t *diskinfo, char *err, size_t errlen);
int  cp__trx_convert(cp_card *c, const cp_take *t, const cp_options *o,
                     cp_progress_fn progress, void *ctx, char *err, size_t errlen);
void cp__trx_report_name(char *dst, size_t n, const cp_take *t, const cp_options *o);
extern int cp__trx_fma;
typedef struct cp_trx_reader cp_trx_reader;
cp_trx_reader *cp__trx_reader_open(cp_card *c, const cp_take *t, int64_t start_sample);
int     cp__trx_reader_read(cp_trx_reader *r, float *ch1, float *ch2, int n);
int64_t cp__trx_reader_pos(const cp_trx_reader *r);
void    cp__trx_reader_close(cp_trx_reader *r);
double  cp__trx_start_seconds(const cp_take *t);          /* reproduce the arm64 build's fused multiply-adds */

#endif
