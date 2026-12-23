/*
 * CardPull core — see cardpull.h.
 *
 * Card layout (Deva/Nova/Maxx "mirror" style media, little-endian):
 *   ZFILES/ZDIR.ZZZ      directory: 2 mirrored copies of 65688 sectors each
 *                         rec 0          disk info (magic 0x6677)
 *                         rec 16+f       folder f (magic 0x6677), f = 0..124
 *                         rec (dirLBA - dirBase) + slot   take record (magic 0xBCDE)
 *   ZFILES/ZBLK####.ZAX  audio, a linear sector space starting at audioBase,
 *                         split into equal-size wrapper files.
 * Audio is stored in 64 KB clusters: a 128-byte header ("wf", next-cluster LBA
 * at +0x34, block count at +0x14) followed by 32-sample blocks of 24-bit PCM.
 */
#define _FILE_OFFSET_BITS 64
#include "cardpull.h"
#include "cp_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>

#define SECTOR          512
#define CLUSTER_SECT    128
#define CLUSTER_BYTES   (CLUSTER_SECT * SECTOR)
#define DIR_COPY_SECT   (0x98 + 0x80 * 0x200)   /* 65688 */
#define SLOTS_PER_FOLDER 512
#define HDR_SIZE        0x1800                  /* fixed BWF header size (6144) */

/* ------------------------------------------------------------------ utils */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }
static void wr16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }

void cp__copy_str(char *dst, const uint8_t *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = (char)src[i];
    dst[i] = 0;
}
static int popcount24(uint32_t m) { int c = 0; for (int i = 0; i < 24; i++) c += (m >> i) & 1; return c; }
void cp__seterr(char *err, size_t n, const char *fmt, const char *a) {
    if (err && n) snprintf(err, n, fmt, a ? a : "");
}
static int file_exists(const char *p) { cp_stat_t st; return cp_stat(p, &st) == 0; }
static int dir_exists(const char *p) { cp_stat_t st; return cp_stat(p, &st) == 0 && S_ISDIR(st.st_mode); }

/* ------------------------------------------------------------------ card */



static int read_dir_record(cp_card *c, uint64_t rec, int copy, uint8_t *buf) {
    uint64_t off = (rec + (uint64_t)copy * DIR_COPY_SECT) * SECTOR;
    if (cp_fseek(c->dirf, off, SEEK_SET) != 0) return -1;
    return fread(buf, 1, SECTOR, c->dirf) == SECTOR ? 0 : -1;
}

static void parse_take(cp_take *t, const uint8_t *r) {
    memset(t, 0, sizeof *t);
    t->file_type   = r[5];
    t->bits        = r[6];
    t->fps_index   = r[8];
    t->sample_rate = rd32(r + 0x0c);
    t->tc_samples  = rd64(r + 0x10);
    t->track_mask  = rd32(r + 0x18) & 0xffffff;
    t->ntracks     = (uint8_t)popcount24(t->track_mask);
    t->userbits    = rd32(r + 0x1c);
    t->start_lba   = rd64(r + 0x20);
    t->samples     = rd64(r + 0x30);
    t->date_raw    = rd32(r + 0x38);
    t->time_raw    = rd32(r + 0x3c);
    t->uid3        = rd32(r + 0x40);
    t->size_lba    = rd64(r + 0x48);
    t->slot        = rd16(r + 0x50);
    t->mix_level   = r[0x5b];
    t->mix_mask    = rd32(r + 0x5c);
    copy_str(t->scene, r + 0x64, 16);
    copy_str(t->take,  r + 0x74, 8);
    copy_str(t->note,  r + 0x7c, 32);
    /* Track-name slots: 10 x 32 bytes, 16 x 20 bytes or 24 x 14 bytes, chosen
       by how high the recorded-track bitmap reaches. */
    uint32_t m = rd32(r + 0x18);
    int n, stride;
    if (m <= 0x3ff) { n = 10; stride = 32; }
    else if ((m >> 16) == 0) { n = 16; stride = 20; }
    else { n = 24; stride = 14; }
    for (int i = 0; i < n; i++) copy_str(t->track_names[i], r + 0x9c + i * stride, (size_t)stride);
    int per = 65408 / (96 * (t->ntracks ? t->ntracks : 1));
    t->chunks_per_cluster = (uint16_t)per;
}

int cp__add_take(cp_card *c, const cp_take *t) {
    if (c->ntakes == c->cap) {
        int nc = c->cap ? c->cap * 2 : 256;
        cp_take *nt = realloc(c->takes, (size_t)nc * sizeof *nt);
        if (!nt) return -1;
        c->takes = nt; c->cap = nc;
    }
    c->takes[c->ntakes++] = *t;
    return 0;
}

cp_card *cp_card_open(const char *path, char *err, size_t errlen) {
    cp_card *c = calloc(1, sizeof *c);
    if (!c) { seterr(err, errlen, "out of memory%s", NULL); return NULL; }
    c->af_num = -1;
    char p[1100];
    size_t L = strlen(path);
    if (L >= 8 && strcmp(path + L - 8, "ZDIR.ZZZ") == 0) {
        snprintf(c->zdir, sizeof c->zdir, "%.*s", (int)(L > 9 ? L - 9 : 1), path);
    } else {
        snprintf(p, sizeof p, "%s/ZFILES/ZDIR.ZZZ", path);
        if (file_exists(p)) snprintf(c->zdir, sizeof c->zdir, "%s/ZFILES", path);
        else {
            snprintf(c->zdir, sizeof c->zdir, "%s", path);
            /* transmitter cards: <card>/<unit name>/ZDIR.ZZZ */
            snprintf(p, sizeof p, "%s/ZDIR.ZZZ", path);
            DIR *dp = file_exists(p) ? NULL : opendir(path);
            struct dirent *de;
            while (dp && (de = readdir(dp)) != NULL) {
                if (de->d_name[0] == '.') continue;
                snprintf(p, sizeof p, "%s/%s/ZDIR.ZZZ", path, de->d_name);
                if (file_exists(p)) { snprintf(c->zdir, sizeof c->zdir, "%s/%s", path, de->d_name); break; }
            }
            if (dp) closedir(dp);
        }
    }
    snprintf(p, sizeof p, "%s/ZDIR.ZZZ", c->zdir);
    c->dirf = fopen(p, "rb");
    if (!c->dirf) { seterr(err, errlen, "Can't open %s (is this a Zaxcom card?)", p); free(c); return NULL; }

    uint8_t r[SECTOR];
    if (read_dir_record(c, 0, 0, r) != 0 && read_dir_record(c, 0, 1, r) != 0) {
        seterr(err, errlen, "Can't read disk info sector of %s", p); cp_card_close(c); return NULL;
    }
    uint16_t magic = rd16(r);
    int trx = (r[0] == 0x88 && r[1] == 0x99);
    if (!trx && magic != 0x6677) {
        seterr(err, errlen, "%s: unrecognised directory format", p); cp_card_close(c); return NULL;
    }
    c->capacity_sectors = rd32(r + 0x0c);
    c->dir_base    = rd32(r + 0x10);
    c->folder_base = rd32(r + 0x18);
    c->audio_base  = rd32(r + 0x20);
    if (c->dir_base > c->folder_base) c->dir_base = c->folder_base - 16;
    copy_str(c->label, r + 0x50, 16);

    /* Wrapper files. */
    for (int i = 0; i < 1100; i++) {
        snprintf(p, sizeof p, "%s/ZBLK%04d.ZAX", c->zdir, i);
        cp_stat_t st;
        if (cp_stat(p, &st) != 0) break;
        if (i == 0) c->file_sectors = (uint64_t)st.st_size / SECTOR;
        c->nfiles = i + 1;
    }
    if (c->nfiles == 0 || c->file_sectors == 0) {
        seterr(err, errlen, "No ZBLK####.ZAX audio files found in %s", c->zdir); cp_card_close(c); return NULL;
    }
    if (trx) {
        c->label[0] = 0;
        if (cp__trx_open(c, r, err, errlen) != 0) { cp_card_close(c); return NULL; }
        return c;
    }

    /* Folders and their takes. */
    for (int f = 0; f < CP_MAX_FOLDERS; f++) {
        uint8_t fr[SECTOR];
        uint64_t rec = (uint64_t)(c->folder_base - c->dir_base) + (uint64_t)f;
        if (read_dir_record(c, rec, 0, fr) != 0 && read_dir_record(c, rec, 1, fr) != 0) continue;
        if (rd16(fr) != 0x6677 || fr[4] == 0) continue;
        int limit = rd16(fr + 0x42);
        int count = rd16(fr + 0x44);
        if (limit <= 0 || limit >= SLOTS_PER_FOLDER) continue;
        if (count > SLOTS_PER_FOLDER - 1) count = SLOTS_PER_FOLDER - 1;
        char fname[33]; copy_str(fname, fr + 0x66, 32);
        uint64_t dirlba = rd64(fr + 0x18);
        if (dirlba < c->dir_base) continue;
        for (int s = 1; s <= count; s++) {
            uint8_t dr[SECTOR];
            if (read_dir_record(c, dirlba - c->dir_base + (uint64_t)s, 0, dr) != 0) break;
            if (dr[4] == 0) continue;
            cp_take t;
            parse_take(&t, dr);
            t.folder = f;
            snprintf(t.folder_name, sizeof t.folder_name, "%s", fname);
            if (add_take(c, &t) != 0) { seterr(err, errlen, "out of memory%s", NULL); cp_card_close(c); return NULL; }
        }
    }
    return c;
}

void cp_card_close(cp_card *c) {
    if (!c) return;
    if (c->dirf) fclose(c->dirf);
    if (c->af) fclose(c->af);
    free(c->ra);
    free(c->takes);
    free(c->orig);
    free(c);
}

/* ---------------------------------------------------------- take edits */
static int bcd2(uint32_t v) { return (int)(v >> 4) * 10 + (int)(v & 15); }      /* BCD byte as a number */
static uint32_t tobcd(int v) { return (uint32_t)(((v / 10) << 4) | (v % 10)); }

uint32_t cp_ub_with_date(uint32_t ub, int month, int day, int year2) {
    return (tobcd(month) << 24) | (tobcd(day) << 16) | (tobcd(year2 % 100) << 8) | (ub & 0xff);
}

int cp_ub_swap_month_day(uint32_t ub, uint32_t *out) {
    for (int k = 16; k < 32; k += 4) if (((ub >> k) & 15) > 9) return -1;
    int a = bcd2((ub >> 24) & 0xff), b = bcd2((ub >> 16) & 0xff);   /* a: month now, b: day now */
    if (b < 1 || b > 12 || a < 1 || a > 31) return -1;              /* after: month b, day a */
    *out = (ub & 0x0000ffffu) | ((ub >> 8) & 0x00ff0000u) | ((ub << 8) & 0xff000000u);
    return 0;
}

void cp_take_apply_edit(cp_take *t, const cp_take_edit *e) {
    if (e->set & CP_EDIT_SCENE) snprintf(t->scene, sizeof t->scene, "%s", e->scene);
    if (e->set & CP_EDIT_TAKE) snprintf(t->take, sizeof t->take, "%s", e->take);
    if (e->set & CP_EDIT_NOTE) snprintf(t->note, sizeof t->note, "%s", e->note);
    if (e->set & CP_EDIT_CIRCLED) t->circled = e->circled ? 1 : 0;
    if (e->set & CP_EDIT_UB) t->userbits = e->userbits;
    for (int i = 0; i < CP_MAX_TRACKS; i++)
        if ((e->names_set >> i) & 1) snprintf(t->track_names[i], sizeof t->track_names[i], "%s", e->track_names[i]);
}

int cp_card_edit_take(cp_card *c, int i, const cp_take_edit *e) {
    if (!c || !e || i < 0 || i >= c->ntakes) return -1;
    if (!c->orig) {
        c->orig = malloc(sizeof(cp_take) * (size_t)c->ntakes);
        if (!c->orig) return -1;
        memcpy(c->orig, c->takes, sizeof(cp_take) * (size_t)c->ntakes);
    }
    cp_take_apply_edit(&c->takes[i], e);
    return 0;
}

int cp_card_revert_take(cp_card *c, int i) {
    if (!c || i < 0 || i >= c->ntakes) return -1;
    if (c->orig) c->takes[i] = c->orig[i];
    return 0;
}

const cp_take *cp_card_take_original(const cp_card *c, int i) {
    if (!c || i < 0 || i >= c->ntakes) return NULL;
    return c->orig ? &c->orig[i] : &c->takes[i];
}

int cp_card_take_count(const cp_card *c) { return c ? c->ntakes : 0; }
const cp_take *cp_card_take(const cp_card *c, int i) { return (c && i >= 0 && i < c->ntakes) ? &c->takes[i] : NULL; }
const char *cp_card_label(const cp_card *c) { return c ? c->label : ""; }
uint64_t cp_card_capacity_bytes(const cp_card *c) { return c ? c->capacity_sectors * SECTOR : 0; }

/* Read `n` sectors at card-absolute LBA. Returns sectors read, <0 on error. */
#define READ_AHEAD (1u << 20)

int cp__read_audio(cp_card *c, uint64_t lba, int n, uint8_t *buf) {
    if (lba < c->audio_base || n <= 0) return -1;
    uint64_t rel = lba - c->audio_base;
    int fnum = (int)(rel / c->file_sectors);
    if (fnum >= c->nfiles) return -1;
    if (fnum != c->af_num) {
        if (c->af) fclose(c->af);
        c->ra_len = 0;
        char p[1100];
        snprintf(p, sizeof p, "%s/ZBLK%04d.ZAX", c->zdir, fnum);
        c->af = fopen(p, "rb");
        c->af_num = c->af ? fnum : -1;
        if (!c->af) return -2;
    }
    uint64_t off = (rel % c->file_sectors) * SECTOR;
    size_t want = (size_t)n * SECTOR;
    if (want > READ_AHEAD / 2) {                       /* big reads go straight to the file */
        if (cp_fseek(c->af, off, SEEK_SET) != 0) return -1;
        size_t got = fread(buf, 1, want, c->af);
        return (int)(got / SECTOR);
    }
    if (!c->ra) { c->ra = malloc(READ_AHEAD); c->ra_len = 0; if (!c->ra) return -1; }
    if (!(c->ra_len && off >= c->ra_off && off + want <= c->ra_off + c->ra_len)) {
        /* Refill from a 64 KB boundary at or before the sector, so short steps
           back (header searches) still hit. */
        uint64_t start = off & ~(uint64_t)0xFFFF;
        c->ra_len = 0;
        if (cp_fseek(c->af, start, SEEK_SET) != 0) return -1;
        size_t got = fread(c->ra, 1, READ_AHEAD, c->af);
        c->ra_off = start; c->ra_len = got;
        if (off >= start + got) return 0;
    }
    size_t avail = (size_t)(c->ra_off + c->ra_len - off);
    if (avail > want) avail = want;
    memcpy(buf, c->ra + (off - c->ra_off), avail);
    return (int)(avail / SECTOR);
}

/* ------------------------------------------------------------- options */

void cp_options_default(cp_options *o) {
    memset(o, 0, sizeof *o);
    o->layout = CP_POLY;
    o->bits = 24;
    o->out_dir = ".";
    o->originator = "Card Pull";
    o->history_tag = "Card Pull";
}

static int track_on(const cp_take *t, const cp_options *o, int i) {
    if (!((t->track_mask >> i) & 1)) return 0;
    return o->track_select ? (int)((o->track_select >> i) & 1) : 1;
}
int cp_tracks_selected(const cp_take *t, uint32_t select) {
    int n = 0;
    for (int i = 0; i < CP_MAX_TRACKS; i++)
        if (((t->track_mask >> i) & 1) && (!select || ((select >> i) & 1))) n++;
    return n;
}

/* ------------------------------------------------------------ strings */

static const char *FPS_LABEL[7] = { "23.98", "24", "25", "29.97NDF", "29.97DF", "30NDF", "30DF" };
const char *const cp__FPS_BEXT[7]  = { "23.976FF", "24", "25", "29.97FF", "29.97DF", "30FF", "30DF" };
const char *const cp__FPS_IXML[7]  = { "24000/1001", "24/1", "25/1", "30000/1001", "30000/1001", "30/1", "30/1" };
static const float FPS_VAL[7]   = { 23.976f, 24.0f, 25.0f, 29.97f, 29.97f, 30.0f, 30.0f };

const char *cp_fps_label(int i) { return (i >= 0 && i < 7) ? FPS_LABEL[i] : "?"; }

void cp_timecode_string(char *dst, uint64_t samples, uint32_t rate, int fps, char sep) {
    double r = (double)rate, s = (double)(int64_t)samples, hr = r * 3600.0;
    int h = (int)(s / hr);            s -= (double)h * hr;
    int m = (int)(s / (r * 60.0));    s -= (double)m * (r * 60.0);
    int sec = (int)(s / r);           s -= (double)sec * r;
    double f = (fps >= 0 && fps < 7) ? (double)FPS_VAL[fps] : 30.0;
    int fr = (int)(s / (r / f));
    sprintf(dst, "%02d:%02d:%02d:%02d", h, m, sec, fr);
    if (sep != ':') { dst[2] = dst[5] = dst[8] = sep; }
}

void cp_make_filename(char *dst, size_t n, const cp_take *t, const cp_options *o, int track) {
    cp_make_filename_part(dst, n, t, o, track, 1);
}

void cp_make_filename_part(char *dst, size_t n, const cp_take *t, const cp_options *o, int track, int part) {
    if (o->scene_take_names && t->scene[0] && t->take[0]) {
        char sc[17], tk[9];                       /* characters file systems refuse become '-' */
        snprintf(sc, sizeof sc, "%s", t->scene); snprintf(tk, sizeof tk, "%s", t->take);
        for (char *p = sc; *p; p++) if (strchr("/\\:*?\"<>|", *p)) *p = '-';
        for (char *p = tk; *p; p++) if (strchr("/\\:*?\"<>|", *p)) *p = '-';
        snprintf(dst, n, "%s_T%s_%s%03d", sc, tk, t->folder_name, t->slot);
    }
    else
        snprintf(dst, n, "%s%03d", t->folder_name, t->slot);
    if (track >= 0 && o->layout == CP_MONO) {
        size_t l = strlen(dst);
        snprintf(dst + l, n - l, "_%d", track + 1);
    }
    size_t l = strlen(dst);
    if (part > 1) { snprintf(dst + l, n - l, "_p%d", part); l = strlen(dst); }
    snprintf(dst + l, n - l, "%s", cp__ext(o));
}

/* Escape &<>"' and wrap in <TAG>...</TAG>\r. At most 100 source chars. */
static int ixml_field(char *dst, const char *tag, const char *s) {
    if (!s[0]) return 0;
    char *p = dst + sprintf(dst, "<%s>", tag);
    for (int i = 0; i < 100 && s[i]; i++) {
        switch (s[i]) {
        case '&':  memcpy(p, "&amp;", 5);  p += 5; break;
        case '<':  memcpy(p, "&lt;", 4);   p += 4; break;
        case '>':  memcpy(p, "&gt;", 4);   p += 4; break;
        case '"':  memcpy(p, "&quot;", 6); p += 6; break;
        case '\'': memcpy(p, "&apos;", 6); p += 6; break;
        default:   *p++ = s[i];
        }
    }
    p += sprintf(p, "</%s>\r", tag);
    return (int)(p - dst);
}

/* BCD user-bits date (MMDDYY). The compat flag reproduces the original
   application's decoding, which masks each two-digit value to 4 bits. */
static int ub_digit2(uint32_t ub, int shift, int compat) {
    int hi = (int)((ub >> (shift + 4)) & 0xf), lo = (int)((ub >> shift) & 0xf);
    if (compat) return (int)(((ub >> shift) + 10u * (ub >> (shift + 4))) & 0xf);
    return hi * 10 + lo;
}
int cp__ub_date(uint32_t ub, int compat, int *y, int *m, int *d) {
    int yy = ub_digit2(ub, 8, compat), dd = ub_digit2(ub, 16, compat), mm = ub_digit2(ub, 24, compat);
    int ok;
    if (compat) {
        if ((yy & 0xe) < 10) return 0;
        ok = ((unsigned)(mm - 1) < 12u && dd != 0) || (mm != 0 && (unsigned)(dd - 1) < 12u);
    } else {
        for (int s = 8; s < 32; s += 4) if (((ub >> s) & 0xf) > 9) return 0;
        ok = mm >= 1 && mm <= 12 && dd >= 1 && dd <= 31;
    }
    if (!ok) return 0;
    *y = 2000 + yy; *m = mm; *d = dd;
    return 1;
}

static int std_rate(uint32_t r) {
    return r == 32000 || r == 44100 || r == 48000 || r == 88200 || r == 96000 || r == 192000;
}

static uint64_t bwf_time_reference(const cp_take *t, const cp_options *o, uint64_t tc_samples) {
    int pd = (t->fps_index == 0 || t->fps_index == 3) && std_rate(t->sample_rate);
    if (o->pullup) pd = 1;
    int64_t tc = (int64_t)tc_samples;
    int64_t a = pd ? (int64_t)((double)tc * 1.001) : tc;
    int64_t ref = o->pulldown ? (int64_t)((double)a * 0.999000999000999) : a;
    if (o->pulldown && pd) ref = tc;
    if (o->tc_offset_ms)
        ref += (int64_t)(((double)o->tc_offset_ms / 1000.0) * (double)t->sample_rate);
    return (uint64_t)ref;
}

/* ------------------------------------------------------- BWF header */

/* Per-file values that can differ from the take (trimmed ranges, split parts,
   sample-rate conversion). */
typedef struct {
    uint64_t samples;     /* frames in this file                        */
    uint64_t tc_samples;  /* start timecode of this file, at take rate  */
    uint32_t rate;        /* sample rate written to this file           */
} hdr_ov;

/* Builds the fixed 6144-byte header (bext, fmt, zfil, iXML, data header).
   track = -1 for a poly file, else the 0-based track slot of a mono file. */
static void make_header(uint8_t *buf, const cp_take *t, const cp_options *o, int track, const hdr_ov *ov) {
    const int sbits = o->bits;
    const int bps = sbits / 8;
    const int nsel = cp_tracks_selected(t, o->track_select);
    const int channels = track >= 0 ? 1 : nsel;
    const int total_files = track >= 0 ? nsel : 1;
    const int pad = o->rf64 ? 36 : 0;
    char *b = (char *)buf;

    memset(buf, 0, HDR_SIZE);
    memcpy(buf, "RIFF\xbe\x8b\x1f\x00WAVEbext\x5a\x03\x00\x00" "BWF file    ", 32);
    memcpy(buf + 0x360, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0" "fmt \x10\0\0\0\x01\0\x02\0\x44\xac\0\0\x10\xb1\x02\0\x04\0\x10\0" "zfil\x6a\x04\0\0", 46);
    if (pad) {
        memmove(buf + 0x30, buf + 0x0c, HDR_SIZE - 0x30);
        memset(buf + 0x0c, 0, 36);
    }
    /* iXML chunk: fixed size, space padded */
    const int ixml_size = 0x1262 - pad;
    memcpy(buf + pad + 0x58e, "iXML", 4);
    wr32(buf + pad + 0x592, (uint32_t)ixml_size);
    memset(buf + pad + 0x596, ' ', (size_t)ixml_size);

    char *x = b + pad + 0x596;                 /* iXML cursor */
    char *d = b + pad + 0x14;                  /* bext description cursor */
    char *const d_limit = b + pad + 0x114 - 0x18;
    char name[40];

    static const char XHEAD[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r<BWFXML>\r<IXML_VERSION>1.27</IXML_VERSION>\r";
    memcpy(x, XHEAD, sizeof XHEAD - 1); x += sizeof XHEAD - 1;

    d += sprintf(d, "dUBITS=$%08X\r\n", t->userbits);
    if (t->scene[0]) { d += sprintf(d, "dSCENE=%s\r\n", t->scene); x += ixml_field(x, "SCENE", t->scene); }
    if (t->take[0])  { d += sprintf(d, "dTAKE=%s\r\n", t->take);   x += ixml_field(x, "TAKE", t->take); }
    if (t->note[0])  { d += sprintf(d, "dNOTE=%s\r\n", t->note);   x += ixml_field(x, "NOTE", t->note); }
    if (t->circled)  x += sprintf(x, "<CIRCLED>TRUE</CIRCLED>\r");
    d += sprintf(d, "dTAPE=%s\r\n", t->folder_name);
    x += ixml_field(x, "TAPE", t->folder_name);
    x += sprintf(x, "<SPEED>\r");
    if (t->fps_index <= 6) {
        d += sprintf(d, "dFRAMERATE=%s\r\n", FPS_BEXT[t->fps_index]);
        x += sprintf(x, "<TIMECODE_RATE>%s</TIMECODE_RATE>\r", FPS_IXML[t->fps_index]);
    }
    x += sprintf(x, ((t->fps_index | 2) == 6) ? "<TIMECODE_FLAG>DF</TIMECODE_FLAG>\r" : "<TIMECODE_FLAG>NDF</TIMECODE_FLAG>\r");
    x += sprintf(x, "</SPEED>\r");
    x += sprintf(x, "<TRACK_LIST>\r<TRACK_COUNT>%d</TRACK_COUNT>\r", channels);

    if (track >= 0) {
        snprintf(name, sizeof name, "%s", t->track_names[track]);
        if (name[0]) sprintf(d, "dTRK%d=%s\r\n", track + 1, name);
        x += sprintf(x, "<TRACK><CHANNEL_INDEX>%d</CHANNEL_INDEX>", track + 1);
        x += sprintf(x, "<INTERLEAVE_INDEX>1</INTERLEAVE_INDEX>");
        if (name[0]) x += ixml_field(x, "NAME", name) - 1;
        if ((t->mix_mask >> track) & 1) x += sprintf(x, "<DEFAULT_MIX><LEVEL>%d</LEVEL></DEFAULT_MIX>", t->mix_level);
        x += sprintf(x, "</TRACK>\r");
    } else {
        int n = 0;
        for (int i = 0; i < CP_MAX_TRACKS; i++) {
            if (!track_on(t, o, i)) continue;
            n++;
            snprintf(name, sizeof name, "%s", t->track_names[i]);
            if (d < d_limit && name[0]) d += sprintf(d, "dTRK%d=%s\r\n", n, name);
            x += sprintf(x, "<TRACK><CHANNEL_INDEX>%d</CHANNEL_INDEX> ", i + 1);
            x += sprintf(x, "<INTERLEAVE_INDEX>%d</INTERLEAVE_INDEX> ", n);
            if (name[0]) x += ixml_field(x, "NAME", name) - 1;
            if ((t->mix_mask >> i) & 1) x += sprintf(x, " <DEFAULT_MIX><LEVEL>%d</LEVEL></DEFAULT_MIX> ", t->mix_level);
            x += sprintf(x, "</TRACK>\r");
        }
    }
    x += sprintf(x, "</TRACK_LIST>\r");

    /* Origination date/time: recorder clock, overridden by user-bits date. */
    int year, mon, day, hour, min, sec;
    if (t->date_raw) {
        year = (int)((t->date_raw >> 16) & 0x1fff); mon = (int)((t->date_raw >> 8) & 0xf); day = (int)(t->date_raw & 0x1f);
        hour = (int)((t->time_raw >> 24) & 0x1f); min = (int)((t->time_raw >> 16) & 0x3f); sec = (int)((t->time_raw >> 8) & 0x3f);
    } else {
        time_t now = time(NULL); struct tm *tm = localtime(&now);
        year = tm->tm_year + 1900; mon = tm->tm_mon + 1; day = tm->tm_mday;
        hour = tm->tm_hour; min = tm->tm_min; sec = tm->tm_sec;
    }
    { int y, m, dd; if (ub_date(t->userbits, o->compat_ub_date_bug, &y, &m, &dd)) { year = y; mon = m; day = dd; } }

    uint64_t tref = bwf_time_reference(t, o, ov->tc_samples);
    if (ov->rate != t->sample_rate && t->sample_rate)
        tref = (uint64_t)((long double)tref * ov->rate / t->sample_rate + 0.5L);
    const char *ctype = sbits == 32 ? "FLOAT" : "PCM";

    snprintf(b + pad + 0x114, 32, "%s", o->originator);
    sprintf(b + pad + 0x154, "%04d-%02d-%02d%02d-%02d-%02d", year, mon, day, hour, min, sec);
    wr32(buf + pad + 0x166, (uint32_t)tref);
    buf[pad + 0x16a] = (uint8_t)(tref >> 32);
    sprintf(b + pad + 0x26e, "A=%s,F=%d,W=%d,M=%d,T=%s\r\n", ctype, (int)ov->rate, sbits, channels, o->history_tag);

    x += sprintf(x, "<FILE_SET>\r");
    x += sprintf(x, "<TOTAL_FILES>%d</TOTAL_FILES>\r", total_files);
    x += sprintf(x, "<FAMILY_NAME>%s%03d_%s_%s</FAMILY_NAME>\r", t->folder_name, t->slot, t->scene, t->take);
    x += sprintf(x, "<FAMILY_UID>%s%03d_0x%08X_0x%08X_0x%08X</FAMILY_UID>\r", t->folder_name, t->slot,
                 (uint32_t)ov->tc_samples, (uint32_t)tref, t->uid3);
    x += sprintf(x, "</FILE_SET>\r<BEXT>\r");
    x += sprintf(x, "<BWF_ORIGINATOR>%s</BWF_ORIGINATOR>\r", o->originator);
    x += sprintf(x, "<BWF_ORIGINATION_DATE>%04d-%02d-%02d</BWF_ORIGINATION_DATE>\r", year, mon, day);
    x += sprintf(x, "<BWF_ORIGINATION_TIME>%02d-%02d-%02d</BWF_ORIGINATION_TIME>\r", hour, min, sec);
    x += sprintf(x, "<BWF_TIME_REFERENCE_LOW>%u</BWF_TIME_REFERENCE_LOW>\r", (uint32_t)tref);
    x += sprintf(x, "<BWF_TIME_REFERENCE_HIGH>%u</BWF_TIME_REFERENCE_HIGH>\r", (uint32_t)((tref >> 32) & 0xffffff));
    x += sprintf(x, "<BWF_VERSION>1.0</BWF_VERSION>\r");
    x += sprintf(x, "<BWF_CODING_HISTORY>A=%s,F=%d,W=%d,M=%d,T=%s</BWF_CODING_HISTORY>\r", ctype,
                 (int)ov->rate, sbits, channels, o->history_tag);
    x += sprintf(x, "</BEXT>\r</BWFXML>\r");
    *x = ' ';

    /* fmt */
    uint32_t rate = ov->rate;
    if (o->force48k) {
        if (rate == 47952 || rate == 48048) rate = 48000;
        else if (rate == 95904 || rate == 96096) rate = 96000;
    }
    uint8_t *fmt = buf + pad + 0x376;
    wr16(fmt + 0, sbits == 32 ? 3 : 1);
    wr16(fmt + 2, (uint32_t)channels);
    wr32(fmt + 4, rate);
    wr32(fmt + 8, ov->rate * (uint32_t)bps * (uint32_t)channels);
    wr16(fmt + 12, (uint32_t)(channels * bps));
    wr16(fmt + 14, (uint32_t)sbits);
    wr32(buf + pad + 0x38a, 0x200);            /* zfil chunk size */

    memcpy(buf + 0x17f8, "data", 4);
    uint64_t data_bytes = (uint64_t)channels * (uint64_t)bps * ov->samples;
    if (o->rf64) {
        memcpy(buf, "RF64\xff\xff\xff\xff" "WAVEds64", 16);
        wr32(buf + 0x10, 0x1c);
        wr64(buf + 0x14, data_bytes + HDR_SIZE - 8);
        wr64(buf + 0x1c, data_bytes);
        wr64(buf + 0x24, ov->samples);
        wr32(buf + 0x2c, 0);
        wr32(buf + 0x17fc, 0xffffffffu);
    } else {
        wr32(buf + 0x17fc, (uint32_t)data_bytes);
        wr32(buf + 4, (uint32_t)data_bytes + 0x17f8);
    }
}

/* ------------------------------------------------------- conversion */

#include <math.h>

/* Decode one 32-sample block of one track to left-justified int32 samples.
   src points at the track's first sample; src_stride is the distance between
   successive samples. `swap` = source is big-endian (older planar format). */
static void decode_block(const uint8_t *src, int src_stride, int swap, int32_t *dst, int dst_stride) {
    for (int k = 0; k < 32; k++, src += src_stride, dst += dst_stride) {
        uint8_t s0 = src[0], s1 = src[1], s2 = src[2];
        if (swap) { uint8_t tmp = s0; s0 = s2; s2 = tmp; }
        *dst = (int32_t)(((uint32_t)s0 << 8) | ((uint32_t)s1 << 16) | ((uint32_t)s2 << 24));
    }
}

/* Pack left-justified int32 samples into the output format. */
static void pack_samples(const int32_t *src, int src_stride, size_t n, uint8_t *dst, int dst_stride, int bits) {
    for (size_t k = 0; k < n; k++, src += src_stride, dst += dst_stride) {
        uint32_t v = (uint32_t)*src;
        if (bits == 16) { dst[0] = (uint8_t)(v >> 16); dst[1] = (uint8_t)(v >> 24); }
        else if (bits == 24) { dst[0] = (uint8_t)(v >> 8); dst[1] = (uint8_t)(v >> 16); dst[2] = (uint8_t)(v >> 24); }
        else { float f = (float)(int32_t)v * 4.656613428188905e-10f; memcpy(dst, &f, 4); }
    }
}

int cp__mkdir_p(const char *path) {
    char tmp[1100]; snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (CP_IS_SEP(*p) && p[-1] != ':') { char s = *p; *p = 0; cp_mkdir(tmp); *p = s; }   /* skip "C:" */
    return (cp_mkdir(tmp) == 0 || errno == EEXIST) ? 0 : -1;
}

int cp__same_file(const char *a, const char *b) {
#ifdef _WIN32
    char fa[1100], fb[1100];
    if (!_fullpath(fa, a, sizeof fa) || !_fullpath(fb, b, sizeof fb)) return 0;
    for (char *p = fa; *p; p++) if (*p == '/') *p = '\\';
    for (char *p = fb; *p; p++) if (*p == '/') *p = '\\';
    cp_stat_t s1, s2;
    return _stricmp(fa, fb) == 0 && cp_stat(a, &s1) == 0 && cp_stat(b, &s2) == 0;
#else
    struct stat s1, s2;
    return stat(a, &s1) == 0 && stat(b, &s2) == 0 && s1.st_ino == s2.st_ino && s1.st_dev == s2.st_dev;
#endif
}

#ifdef _WIN32
void *cp__memmem(const void *h, size_t hl, const void *n, size_t nl) {
    if (nl == 0) return (void *)h;
    if (hl < nl) return NULL;
    const char *p = h, *q = n;
    for (size_t i = 0; i + nl <= hl; i++) if (p[i] == q[0] && !memcmp(p + i, q, nl)) return (void *)(p + i);
    return NULL;
}
#endif

/* ---------------------------------------------------------- timecode */

int cp_parse_timecode(const char *s, uint32_t rate, int fps, uint64_t *out) {
    int v[4], n = 0;
    if (!s) return -1;
    while (*s && n < 4) {
        while (*s == ' ') s++;
        if (*s < '0' || *s > '9') return -1;
        int x = 0; while (*s >= '0' && *s <= '9') x = x * 10 + (*s++ - '0');
        v[n++] = x;
        if (*s == ':' || *s == ';' || *s == '.') s++;
    }
    while (*s == ' ') s++;
    if (n != 4 || *s) return -1;
    double f = (fps >= 0 && fps < 7) ? (double)FPS_VAL[fps] : 30.0;
    if (v[0] > 23 || v[1] > 59 || v[2] > 59 || v[3] >= (int)ceil(f)) return -1;
    *out = ((uint64_t)((v[0] * 60 + v[1]) * 60 + v[2])) * rate + (uint64_t)llround(v[3] * (double)rate / f);
    return 0;
}

/* Position of an absolute timecode relative to the take start, allowing for
   takes that run past midnight. */
static int64_t tc_rel(uint64_t tc, const cp_take *t) {
    int64_t day = (int64_t)86400 * t->sample_rate;
    int64_t r = (int64_t)tc - (int64_t)t->tc_samples;
    if (r < -day / 2) r += day;
    else if (r > day / 2) r -= day;
    return r;
}

/* ---------------------------------------------------------- resampler */
/* Kaiser-windowed sinc, arbitrary rational ratio, exact output positions
   (output k sits at input position k*fi/fo; no drift on long takes). */
typedef struct {
    uint32_t fi, fo;
    int      ch;
    int      L;            /* half-width in input samples */
    int      P;            /* table phases per input sample */
    double  *tab;          /* h(i/P), i = 0..L*P+1 */
    double  *coef;         /* 2L per-output coefficients */
    double  *hist;         /* interleaved input history */
    size_t   hcap, hlen;   /* frames */
    int64_t  hbase;        /* input index of hist[0] */
    uint64_t pushed;       /* input frames received */
    uint64_t k;            /* next output frame */
    uint64_t nout;         /* total output frames to produce */
    double   qstep;        /* output quantisation step (int32 units) */
} resampler;

static double bessel_i0(double x) {
    double s = 1, t = 1; for (int k = 1; k < 50; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; if (t < 1e-12 * s) break; } return s;
}

static int rs_init(resampler *r, uint32_t fi, uint32_t fo, int ch, uint64_t nin, int bits) {
    memset(r, 0, sizeof *r);
    r->fi = fi; r->fo = fo; r->ch = ch;
    r->nout = (uint64_t)(((unsigned __int128)nin * fo) / fi);
    double fc = 0.5 * (fo < fi ? (double)fo / fi : 1.0) * 0.95;   /* cutoff, cycles per input sample */
    const double zeros = 64.0, beta = 9.0;
    r->L = (int)ceil(zeros / (2.0 * fc));
    r->P = 512;
    size_t nt = (size_t)r->L * r->P + 2;
    r->tab = malloc(nt * sizeof(double));
    r->coef = malloc((size_t)2 * r->L * sizeof(double));
    r->hcap = (size_t)8192 + 4 * (size_t)r->L;
    r->hist = calloc(r->hcap * (size_t)ch, sizeof(double));
    if (!r->tab || !r->coef || !r->hist) return -1;
    double i0b = bessel_i0(beta);
    for (size_t i = 0; i < nt; i++) {
        double x = (double)i / r->P;
        double w = x >= r->L ? 0 : bessel_i0(beta * sqrt(1 - (x / r->L) * (x / r->L))) / i0b;
        double a = 2 * M_PI * fc * x;
        r->tab[i] = (x == 0 ? 2 * fc : sin(a) / (M_PI * x)) * w;
    }
    /* Normalise so the DC gain is exactly 1. */
    double sum = r->tab[0];
    for (int j = 1; j <= r->L * r->P; j++) if (j % r->P == 0) sum += 2 * r->tab[j];
    for (size_t i = 0; i < nt; i++) r->tab[i] /= sum;
    r->qstep = bits == 16 ? 65536.0 : bits == 24 ? 256.0 : 1.0;
    r->hbase = -r->L;            /* virtual zeros before the first input */
    r->hlen = (size_t)r->L;
    return 0;
}

static void rs_free(resampler *r) { free(r->tab); free(r->coef); free(r->hist); }

static inline double rs_h(const resampler *r, double t) {
    t = fabs(t) * r->P;
    size_t i = (size_t)t; double f = t - (double)i;
    return r->tab[i] + (r->tab[i + 1] - r->tab[i]) * f;
}

/* Feed n input frames (NULL = n zero frames for flushing); write up to `max`
   output frames into out (interleaved int32). Returns frames produced. */
static size_t rs_process(resampler *r, const int32_t *in, size_t n, int32_t *out, size_t max) {
    size_t produced = 0, done_in = 0;
    for (;;) {
        if (r->k >= r->nout) { r->pushed += n - done_in; break; }   /* all output made; ignore the rest */
        if (done_in < n && r->hlen < r->hcap) {
            size_t take = r->hcap - r->hlen; if (take > n - done_in) take = n - done_in;
            for (size_t i = 0; i < take; i++)
                for (int c = 0; c < r->ch; c++)
                    r->hist[(r->hlen + i) * r->ch + c] = in ? (double)in[(done_in + i) * r->ch + c] : 0.0;
            r->hlen += take; done_in += take; r->pushed += take;
        }
        int progressed = 0;
        while (produced < max && r->k < r->nout) {
            unsigned __int128 num = (unsigned __int128)r->k * r->fi;
            int64_t i0 = (int64_t)(num / r->fo);
            double frac = (double)(uint64_t)(num % r->fo) / r->fo;
            int64_t first = i0 - r->L + 1, last = i0 + r->L;
            if (last >= r->hbase + (int64_t)r->hlen) break;          /* need more input */
            for (int m = 0; m < 2 * r->L; m++) r->coef[m] = rs_h(r, (double)(i0 - (first + m)) + frac);
            const double *hp = r->hist + (size_t)(first - r->hbase) * r->ch;
            for (int c = 0; c < r->ch; c++) {
                double y = 0;
                for (int m = 0; m < 2 * r->L; m++) y += hp[(size_t)m * r->ch + c] * r->coef[m];
                double q = floor(y / r->qstep + 0.5) * r->qstep;
                if (q > 2147483648.0 - r->qstep) q = 2147483648.0 - r->qstep;
                if (q < -2147483648.0) q = -2147483648.0;
                out[produced * r->ch + c] = (int32_t)q;
            }
            produced++; r->k++; progressed = 1;
        }
        {   /* drop history no longer needed */
            unsigned __int128 num = (unsigned __int128)r->k * r->fi;
            int64_t need = (int64_t)(num / r->fo) - r->L + 1;
            if (need > r->hbase) {
                size_t drop = (size_t)(need - r->hbase); if (drop > r->hlen) drop = r->hlen;
                memmove(r->hist, r->hist + drop * r->ch, (r->hlen - drop) * r->ch * sizeof(double));
                r->hlen -= drop; r->hbase += (int64_t)drop;
            }
        }
        if (produced >= max) break;                 /* caller sizes `out` so this doesn't drop input */
        if (done_in >= n && !progressed) break;
    }
    return produced;
}

/* ---------------------------------------------------------- writers */

typedef struct {
    FILE    *f;
    int      track;          /* -1 poly, else track slot */
    int      ch;             /* channels in this file */
    int      first_ch;       /* first channel index in the frame buffer */
    int      part;
    uint64_t left;           /* frames left in the current part */
    uint64_t written;        /* output frames written (all parts) */
    int      skip;
    cp_enc  *enc;            /* MP3/AAC encoder instead of a WAV file */
} writer;

typedef struct {
    cp_card *c; const cp_take *t; const cp_options *o;
    char dir[1100];
    uint64_t total_out;      /* output frames per file (all parts) */
    uint64_t per_part;       /* frames per part */
    uint64_t in_start;       /* first input frame (relative to take start) */
    uint32_t out_rate;
    uint32_t enc_rate;       /* rate stamped in MP3/AAC files */
    int bps;
    char (*created)[1400]; int ncreated, capcreated;
    uint8_t *hdr;
    uint8_t *pack;           /* packing buffer */
    size_t packcap;          /* frames */
} wctx;

static int writer_open_part(wctx *x, writer *w, char *err, size_t errlen) {
    char fname[256], path[1400];
    cp_make_filename_part(fname, sizeof fname, x->t, x->o, w->track, w->part);
    snprintf(path, sizeof path, "%s/%s", x->dir, fname);
    if (x->o->format != CP_FORMAT_WAV) {
        char title[256]; snprintf(title, sizeof title, "%s", fname);
        char *dot = strrchr(title, '.'); if (dot) *dot = 0;
        w->enc = cp__enc_open(path, x->o, x->enc_rate, w->ch, x->t, title,
                              w->track >= 0 ? x->t->track_names[w->track] : NULL, err, errlen);
        if (!w->enc) return -1;
    } else {
        w->f = fopen(path, "wb");
        if (!w->f) { seterr(err, errlen, "can't create %s", path); return -1; }
    }
    if (x->ncreated == x->capcreated) {
        int nc = x->capcreated ? x->capcreated * 2 : 16;
        void *p = realloc(x->created, (size_t)nc * sizeof *x->created);
        if (!p) { seterr(err, errlen, "out of memory%s", NULL); return -1; }
        x->created = p; x->capcreated = nc;
    }
    snprintf(x->created[x->ncreated++], 1400, "%s", path);
    uint64_t frames = x->total_out - w->written;
    if (frames > x->per_part) frames = x->per_part;
    if (w->enc) { w->left = frames; return 0; }
    /* start timecode of this part, in take-rate samples */
    uint64_t in_off = x->out_rate == x->t->sample_rate ? w->written
                    : (uint64_t)(((unsigned __int128)w->written * x->t->sample_rate) / x->out_rate);
    hdr_ov ov = { frames, x->t->tc_samples + x->in_start + in_off, x->out_rate };
    make_header(x->hdr, x->t, x->o, w->track, &ov);
    if (fwrite(x->hdr, 1, HDR_SIZE, w->f) != HDR_SIZE) { seterr(err, errlen, "write failed (disk full?)%s", NULL); return -1; }
    w->left = frames;
    return 0;
}

/* Write n frames from an interleaved int32 buffer with `nch` channels. */
static int writer_put(wctx *x, writer *w, const int32_t *buf, int nch, size_t n, char *err, size_t errlen) {
    while (n > 0 && w->written < x->total_out) {
        if (w->left == 0) {
            if (w->enc) return 0;
            if (w->f) { fclose(w->f); w->f = NULL; }
            w->part++;
            if (writer_open_part(x, w, err, errlen)) return -1;
        }
        size_t k = n; if (k > w->left) k = (size_t)w->left;
        if (w->enc) {
            if (cp__enc_write(w->enc, buf, nch, w->first_ch, k)) { seterr(err, errlen, "encoding failed (disk full?)%s", NULL); return -1; }
            w->left -= k; w->written += k; buf += k * (size_t)nch; n -= k;
            continue;
        }
        if (k > x->packcap) k = x->packcap;
        int stride = w->ch * x->bps;
        for (int c = 0; c < w->ch; c++)
            pack_samples(buf + w->first_ch + c, nch, k, x->pack + (size_t)c * x->bps, stride, x->o->bits);
        if (fwrite(x->pack, 1, k * (size_t)stride, w->f) != k * (size_t)stride) { seterr(err, errlen, "write failed (disk full?)%s", NULL); return -1; }
        w->left -= k; w->written += k; buf += k * (size_t)nch; n -= k;
    }
    return 0;
}

int cp_convert_take(cp_card *c, const cp_take *t, const cp_options *o,
                    cp_progress_fn progress, void *ctx, char *err, size_t errlen) {
    if (t->source == CP_SOURCE_TRANSMITTER) return cp__trx_convert(c, t, o, progress, ctx, err, errlen);
    if (o->bits != 16 && o->bits != 24 && o->bits != 32) { seterr(err, errlen, "unsupported bit depth%s", NULL); return -1; }
    const int bps = o->bits / 8;
    const int nsel = cp_tracks_selected(t, o->track_select);
    if (nsel == 0) return 0;
    /* MP3/AAC hold one or two channels: more than two tracks become one file per track. */
    cp_options oo = *o;
    const int comp = o->format != CP_FORMAT_WAV;
    if (comp && oo.layout == CP_POLY && nsel > 2) oo.layout = CP_MONO;
    o = &oo;
    const int nch = t->ntracks;
    if (nch == 0 || nch > CP_MAX_TRACKS) { seterr(err, errlen, "take has no tracks%s", NULL); return -1; }
    if (t->sample_rate == 0) { seterr(err, errlen, "take has no sample rate%s", NULL); return -1; }

    /* Timecode range → input frame window [a, b). */
    uint64_t a = 0, b = t->samples;
    if (o->tc_start && o->tc_start[0]) {
        uint64_t s; if (cp_parse_timecode(o->tc_start, t->sample_rate, t->fps_index, &s)) { seterr(err, errlen, "bad start timecode '%s'", o->tc_start); return -1; }
        int64_t r = tc_rel(s, t); a = r < 0 ? 0 : (uint64_t)r > t->samples ? t->samples : (uint64_t)r;
    }
    if (o->tc_end && o->tc_end[0]) {
        uint64_t e; if (cp_parse_timecode(o->tc_end, t->sample_rate, t->fps_index, &e)) { seterr(err, errlen, "bad end timecode '%s'", o->tc_end); return -1; }
        int64_t r = tc_rel(e, t); b = r < 0 ? 0 : (uint64_t)r > t->samples ? t->samples : (uint64_t)r;
    }
    if (b <= a) return 0;                       /* take lies outside the range */
    const uint64_t nin = b - a;

    uint32_t out_rate = (o->out_rate && o->out_rate != t->sample_rate) ? o->out_rate : t->sample_rate;
    uint32_t enc_rate = out_rate;
    if (comp) { int rs_need; enc_rate = cp__enc_rate(out_rate, &rs_need); if (rs_need) out_rate = enc_rate; }
    const int do_src = out_rate != t->sample_rate;

    wctx x; memset(&x, 0, sizeof x);
    x.c = c; x.t = t; x.o = o; x.bps = bps; x.out_rate = out_rate; x.enc_rate = enc_rate; x.in_start = a;
    x.total_out = do_src ? (uint64_t)(((unsigned __int128)nin * out_rate) / t->sample_rate) : nin;
    const int file_ch = o->layout == CP_POLY ? nsel : 1;
    uint64_t limit = o->max_file_bytes ? o->max_file_bytes : (o->rf64 ? UINT64_MAX : 0xFFFFFFFFull);
    if (limit <= HDR_SIZE + (uint64_t)file_ch * bps) { seterr(err, errlen, "maximum file size too small%s", NULL); return -1; }
    x.per_part = (limit - HDR_SIZE) / ((uint64_t)file_ch * bps);
    if (x.per_part > x.total_out || comp) x.per_part = x.total_out;
    if (x.per_part == 0) x.per_part = 1;

    snprintf(x.dir, sizeof x.dir, "%s/%s", o->out_dir, t->folder_name);
    if (mkdir_p(x.dir) != 0) { seterr(err, errlen, "can't create folder %s", x.dir); return -1; }

    /* Writers. */
    writer w[CP_MAX_TRACKS]; int nw = 0;
    memset(w, 0, sizeof w);
    if (o->layout == CP_POLY) {
        w[0].track = -1; w[0].ch = nsel; w[0].first_ch = 0; nw = 1;
    } else {
        int k = 0;
        for (int i = 0; i < CP_MAX_TRACKS; i++) if (track_on(t, o, i)) { w[nw].track = i; w[nw].ch = 1; w[nw].first_ch = k++; nw++; }
    }
    if (o->skip_existing) {
        int any = 0;
        for (int i = 0; i < nw; i++) {
            char fname[256], path[1400];
            cp_make_filename_part(fname, sizeof fname, t, o, w[i].track, 1);
            snprintf(path, sizeof path, "%s/%s", x.dir, fname);
            if (file_exists(path)) w[i].skip = 1; else any = 1;
        }
        if (!any) return 0;
    }

    x.hdr = malloc(HDR_SIZE);
    x.packcap = 16384;
    x.pack = malloc(x.packcap * (size_t)nsel * 4);
    uint8_t *cl = malloc(CLUSTER_BYTES);
    const size_t maxblock = CLUSTER_BYTES / 96 / 1 * 32;        /* upper bound on frames per cluster */
    int32_t *fb = malloc(maxblock * (size_t)nsel * sizeof(int32_t));
    size_t srccap = do_src ? (size_t)((double)(maxblock + 8192) * out_rate / t->sample_rate) + 4096 : 0;
    int32_t *sb = do_src ? malloc(srccap * (size_t)nsel * sizeof(int32_t)) : NULL;
    resampler rs; int rs_ok = 0;
    int rc = 0, nfiles = 0;
    if (!x.hdr || !x.pack || !cl || !fb || (do_src && !sb)) { seterr(err, errlen, "out of memory%s", NULL); rc = -1; goto done; }
    if (do_src) { if (rs_init(&rs, t->sample_rate, out_rate, nsel, nin, o->bits)) { seterr(err, errlen, "out of memory%s", NULL); rc = -1; goto done; } rs_ok = 1; }

    {
        uint64_t g = 0;                     /* input frame index of the cluster start */
        uint64_t lba = t->start_lba;
        uint64_t nclusters = t->size_lba >> 7;
        for (uint64_t ci = 0; ci < nclusters && g < b; ci++) {
            int got = read_audio(c, lba, CLUSTER_SECT, cl);
            if (got != CLUSTER_SECT) { seterr(err, errlen, "audio read failed (missing or short ZBLK file?)%s", NULL); rc = -1; break; }
            if (rd16(cl) != 0x6677) { seterr(err, errlen, "bad audio cluster header%s", NULL); rc = -1; break; }
            int blocks = (int16_t)rd16(cl + 0x14);
            int data_off = ((int8_t)cl[2] <= 1) ? 0x80 : (int)rd32(cl + 0x1c);
            int packed = (cl[3] == 0x0a) || (rd32(cl + 0x58) == 0x11223344u);
            uint64_t next = rd32(cl + 0x34);
            if (blocks < 0 || data_off < 0 || (size_t)data_off + (size_t)blocks * 96u * (size_t)nch > CLUSTER_BYTES) {
                seterr(err, errlen, "corrupt audio cluster%s", NULL); rc = -1; break;
            }
            uint64_t n = (uint64_t)blocks * 32;
            if (g + n > t->samples) n = t->samples > g ? t->samples - g : 0;
            uint64_t lo = a > g ? a - g : 0, hi = b < g + n ? b - g : n;   /* frames of this cluster to keep */
            if (hi > lo) {
                const uint8_t *src = cl + data_off;
                const int swap = !packed && o->bits != 32;   /* original quirk: planar float path doesn't byte-swap */
                for (int bk = 0; bk < blocks; bk++) {
                    const uint8_t *bsrc = src + (size_t)bk * 96 * nch;
                    int pos = 0, sel = 0;
                    for (int i = 0; i < CP_MAX_TRACKS; i++) {
                        if (!((t->track_mask >> i) & 1)) continue;
                        if (track_on(t, o, i)) {
                            const uint8_t *sp = packed ? bsrc + pos * 3 : bsrc + pos * 96;
                            decode_block(sp, packed ? nch * 3 : 3, swap, fb + (size_t)bk * 32 * nsel + sel, nsel);
                            sel++;
                        }
                        pos++;
                    }
                }
                const int32_t *fr = fb + lo * (size_t)nsel;
                size_t cnt = (size_t)(hi - lo);
                if (do_src) {
                    size_t made = rs_process(&rs, fr, cnt, sb, srccap);
                    fr = sb; cnt = made;
                }
                for (int i = 0; i < nw && !rc; i++)
                    if (!w[i].skip && writer_put(&x, &w[i], fr, nsel, cnt, err, errlen)) rc = -1;
                if (rc) break;
            }
            g += n;
            lba = next;
            if (progress && progress(ctx, g > a ? (g - a > nin ? nin : g - a) : 0, nin, t->folder_name)) {
                seterr(err, errlen, "cancelled%s", NULL); rc = -3; break;
            }
        }
        if (!rc && g < b) { seterr(err, errlen, "take ended early (audio chain broken)%s", NULL); rc = -1; }
        if (!rc && do_src) {                /* flush the resampler tail */
            while (rs.k < rs.nout) {
                size_t made = rs_process(&rs, NULL, (size_t)rs.L + 16, sb, srccap);
                for (int i = 0; i < nw && !rc; i++)
                    if (!w[i].skip && writer_put(&x, &w[i], sb, nsel, made, err, errlen)) rc = -1;
                if (rc || made == 0) break;
            }
        }
    }

done:
    for (int i = 0; i < nw; i++) {
        if (w[i].f) fclose(w[i].f);
        if (w[i].enc && cp__enc_close(w[i].enc, rc == 0) && !rc) { seterr(err, errlen, "couldn't finish the MP3/AAC file%s", NULL); rc = -1; }
    }
    if (rc) { for (int i = 0; i < x.ncreated; i++) remove(x.created[i]); }
    nfiles = x.ncreated;
    free(x.created); free(x.hdr); free(x.pack); free(cl); free(fb); free(sb);
    if (rs_ok) rs_free(&rs);
    return rc ? rc : nfiles;
}

/* -------------------------------------------------------- sound report */

int cp_write_sound_report(const cp_card *c, int folder, const int *idx, int n,
                          const cp_options *o, const char *app_version) {
    if (n <= 0) return 0;
    const cp_take *t0 = cp_card_take(c, idx[0]);
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", o->out_dir, t0->folder_name);
    if (!dir_exists(path)) mkdir_p(path);
    snprintf(path, sizeof path, "%s/%s/SoundReport_%s.csv", o->out_dir, t0->folder_name, t0->folder_name);
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "Sound Report created by %s     ", app_version);
    fprintf(f, "FolderName = %s\n", t0->folder_name);
    fputs("FileID    ,FileName  ,Tracks    ,FrameRate ,TimeCode  ,UserBits  ,Duration  ,SampleRate,"
          "Scene     ,Take      ,Note      ,", f);
    for (int i = 1; i <= CP_MAX_TRACKS; i++) fprintf(f, "Track%d,", i);
    if (!o->compat_zaxconvert) fputs("Circled,", f);
    fputc('\n', f);
    for (int k = 0; k < n; k++) {
        const cp_take *t = cp_card_take(c, idx[k]);
        if (!t || t->folder != folder) continue;
        char fname[256], tc[16];
        cp_options po = *o; po.layout = CP_POLY;
        if (t->source == CP_SOURCE_TRANSMITTER) cp__trx_report_name(fname, sizeof fname, t, &po);
        else cp_make_filename(fname, sizeof fname, t, &po, -1);
        cp_timecode_string(tc, t->tc_samples, t->sample_rate, t->fps_index, ':');
        int64_t secs = (int64_t)(((t->samples >> 5) * 32) / (t->sample_rate ? t->sample_rate : 1));
        fprintf(f, "%d,\"%s\",%d,%s,%s,\"%08X\",\"%1.1fm\",%d,%s,%s,%s,",
                t->slot, fname, t->ntracks, cp_fps_label(t->fps_index), tc, t->userbits,
                (double)((float)secs / 60.0f), (int)t->sample_rate, t->scene, t->take, t->note);
        for (int i = 0; i < CP_MAX_TRACKS; i++) {
            if ((t->track_mask >> i) & 1) fprintf(f, "%s,", t->track_names[i]);
            else fputc(',', f);
        }
        if (!o->compat_zaxconvert) fputs(t->circled ? "Y," : ",", f);
        fputc('\n', f);
    }
    fclose(f);
    return 0;
}

/* ---------------------------------------------------------- accessors */
const char *cp_take_folder_name(const cp_take *t) { return t ? t->folder_name : ""; }
const char *cp_take_scene(const cp_take *t) { return t ? t->scene : ""; }
const char *cp_take_take(const cp_take *t) { return t ? t->take : ""; }
const char *cp_take_note(const cp_take *t) { return t ? t->note : ""; }
const char *cp_take_track_name(const cp_take *t, int i) { return (t && i >= 0 && i < CP_MAX_TRACKS) ? t->track_names[i] : ""; }

/* ------------------------------------------------------------- threads */

#define CP_THREAD_STACK (8u << 20)   /* worker threads get a main thread's stack */
#ifdef _WIN32
typedef struct { void *(*fn)(void *); void *arg; } cp__tstart;
static DWORD WINAPI cp__thread_tramp(LPVOID p) { cp__tstart s = *(cp__tstart *)p; free(p); s.fn(s.arg); return 0; }
int cp__thread_start(cp_thread *t, void *(*fn)(void *), void *arg) {
    cp__tstart *s = malloc(sizeof *s); if (!s) return -1;
    s->fn = fn; s->arg = arg;
    *t = CreateThread(NULL, CP_THREAD_STACK, cp__thread_tramp, s, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!*t) { free(s); return -1; }
    return 0;
}
void cp__thread_join(cp_thread t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
#else
int cp__thread_start(cp_thread *t, void *(*fn)(void *), void *arg) {
    pthread_attr_t a;                                  /* macOS gives other threads only 512 KB */
    if (pthread_attr_init(&a)) return pthread_create(t, NULL, fn, arg) ? -1 : 0;
    pthread_attr_setstacksize(&a, CP_THREAD_STACK);
    int r = pthread_create(t, &a, fn, arg);
    pthread_attr_destroy(&a);
    return r ? -1 : 0;
}
void cp__thread_join(cp_thread t) { pthread_join(t, NULL); }
#endif

/* ------------------------------------------------------------- batch conversion */

cp_card *cp_card_dup(const cp_card *c) {
    if (!c) return NULL;
    cp_card *d = malloc(sizeof *d);
    if (!d) return NULL;
    *d = *c;
    d->af = NULL; d->af_num = -1;
    d->ra = NULL; d->ra_len = 0;
    d->takes = malloc(sizeof(cp_take) * (size_t)(c->ntakes > 0 ? c->ntakes : 1));
    if (!d->takes) { free(d); return NULL; }
    if (c->ntakes > 0) memcpy(d->takes, c->takes, sizeof(cp_take) * (size_t)c->ntakes);
    d->cap = c->ntakes;
    d->orig = NULL;
    if (c->orig && c->ntakes > 0 && (d->orig = malloc(sizeof(cp_take) * (size_t)c->ntakes)))
        memcpy(d->orig, c->orig, sizeof(cp_take) * (size_t)c->ntakes);
    char p[1100];
    snprintf(p, sizeof p, "%s/ZDIR.ZZZ", c->zdir);
    d->dirf = fopen(p, "rb");
    if (!d->dirf) { free(d->takes); free(d->orig); free(d); return NULL; }
    return d;
}

typedef struct {
    const cp_batch_item *items; int n;
    const cp_options *o;
    cp_progress_fn progress; cp_item_done_fn item_done; void *ctx;
    cp_mutex lock;
    int next, cancel;
    double *weight, *frac, wsum;
    int *order;               /* longest takes first, so no core is left with a long one at the end */
} batch_t;

typedef struct { batch_t *b; int item; } batch_wctx;

static int batch_report(batch_t *b, const char *what) {     /* call with the lock held */
    if (!b->progress || b->wsum <= 0) return b->cancel;
    double done = 0;
    for (int i = 0; i < b->n; i++) done += b->weight[i] * b->frac[i];
    uint64_t total = 1000000;
    uint64_t d = (uint64_t)(done / b->wsum * (double)total);
    if (d > total) d = total;
    if (b->progress(b->ctx, d, total, what)) b->cancel = 1;
    return b->cancel;
}

static int batch_item_progress(void *ctx, uint64_t done, uint64_t total, const char *what) {
    batch_wctx *w = ctx; batch_t *b = w->b;
    cp_mutex_lock(&b->lock);
    b->frac[w->item] = total ? (double)done / (double)total : 1;
    if (b->frac[w->item] > 1) b->frac[w->item] = 1;
    int stop = batch_report(b, what);
    cp_mutex_unlock(&b->lock);
    return stop;
}

typedef struct { const cp_card *orig; cp_card *dup; } dupslot;

static void *batch_worker(void *arg) {
    batch_t *b = arg;
    dupslot dups[16]; int ndup = 0;
    for (;;) {
        cp_mutex_lock(&b->lock);
        int k = b->cancel ? b->n : b->next++;
        cp_mutex_unlock(&b->lock);
        if (k >= b->n) break;
        int i = b->order[k];
        const cp_batch_item *it = &b->items[i];
        cp_card *c = NULL;
        for (int k = 0; k < ndup; k++) if (dups[k].orig == it->card) { c = dups[k].dup; break; }
        if (!c) {
            c = cp_card_dup(it->card);
            if (c && ndup < 16) { dups[ndup].orig = it->card; dups[ndup].dup = c; ndup++; }
        }
        char err[512] = "";
        int rc;
        const cp_take *t = c ? cp_card_take(c, it->index) : NULL;
        if (!t) { rc = -1; snprintf(err, sizeof err, "%s", c ? "no such take" : "couldn't open the card again"); }
        else {
            batch_wctx w = { b, i };
            rc = cp_convert_take(c, t, b->o, batch_item_progress, &w, err, sizeof err);
        }
        if (c && (ndup == 0 || dups[ndup - 1].dup != c)) {      /* not cached (more than 16 cards) */
            int cached = 0; for (int k = 0; k < ndup; k++) if (dups[k].dup == c) cached = 1;
            if (!cached) cp_card_close(c);
        }
        cp_mutex_lock(&b->lock);
        b->frac[i] = 1;
        if (b->item_done) b->item_done(b->ctx, i, rc, rc < 0 ? err : "");
        batch_report(b, t ? t->folder_name : "");
        cp_mutex_unlock(&b->lock);
    }
    for (int k = 0; k < ndup; k++) cp_card_close(dups[k].dup);
    return NULL;
}

typedef struct { double w; int i; } batch_rank;
static int batch_longest_first(const void *a, const void *b) {
    const batch_rank *x = a, *y = b;
    return x->w > y->w ? -1 : x->w < y->w ? 1 : x->i - y->i;
}

int cp_convert_batch(const cp_batch_item *items, int n, const cp_options *o, int threads,
                     cp_progress_fn progress, cp_item_done_fn item_done, void *ctx) {
    if (n <= 0) return 0;
    if (threads <= 0) { threads = cp_ncpu(); if (threads > 8) threads = 8; }
    if (threads > n) threads = n;
    if (threads < 1) threads = 1;
    batch_t b;
    memset(&b, 0, sizeof b);
    b.items = items; b.n = n; b.o = o; b.progress = progress; b.item_done = item_done; b.ctx = ctx;
    b.weight = calloc((size_t)n, sizeof(double)); b.frac = calloc((size_t)n, sizeof(double));
    b.order = calloc((size_t)n, sizeof(int));
    if (!b.weight || !b.frac || !b.order) { free(b.weight); free(b.frac); free(b.order); return -1; }
    for (int i = 0; i < n; i++) {
        const cp_take *t = cp_card_take(items[i].card, items[i].index);
        b.weight[i] = t ? (double)(t->samples ? t->samples * (uint64_t)(t->ntracks > 0 ? t->ntracks : 1) : t->size_lba) + 1 : 1;
        b.wsum += b.weight[i];
    }
    batch_rank *rank = malloc(sizeof(batch_rank) * (size_t)n);
    if (rank) {
        for (int i = 0; i < n; i++) { rank[i].w = b.weight[i]; rank[i].i = i; }
        qsort(rank, (size_t)n, sizeof *rank, batch_longest_first);
        for (int i = 0; i < n; i++) b.order[i] = rank[i].i;
        free(rank);
    } else for (int i = 0; i < n; i++) b.order[i] = i;
    cp_mutex_init(&b.lock);
    cp_thread *th = calloc((size_t)threads, sizeof(cp_thread));
    int started = 0;
    if (th) for (int k = 0; k < threads; k++) { if (cp__thread_start(&th[k], batch_worker, &b) == 0) started++; else break; }
    if (started == 0) batch_worker(&b);                            /* no threads: do it here */
    for (int k = 0; k < started; k++) cp__thread_join(th[k]);
    free(th);
    cp_mutex_destroy(&b.lock);
    int stopped = b.cancel;
    free(b.weight); free(b.frac); free(b.order);
    return stopped ? 1 : 0;
}
