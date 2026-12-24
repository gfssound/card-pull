/*
 * CardPull core — conform transmitter (TRX/ZFR) audio to recorder files.
 *
 * For each recorder file listed in a sound report, the transmitter takes that
 * overlap it in timecode are decoded and re-timed onto the recorder's sample
 * grid. Wireless latency and the transmitter's clock drift are measured by
 * cross-correlating short windows against every recorder track; the best
 * matching track (the same mic, received over the air) gives a delay at each
 * window, and a straight-line fit (delay + drift) drives a band-limited
 * interpolator, so the result lines up to a fraction of a sample.
 */
#define _FILE_OFFSET_BITS 64
#include "cp_internal.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include <strings.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

#define MAX_CH 64
#define MAX_TX 16

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

/* Day number of a BCD MMDDYY user-bits date, or -1. */
static int ub_day(uint32_t ub) {
    for (int sh = 8; sh < 32; sh += 4) if (((ub >> sh) & 0xf) > 9) return -1;
    int mm = (int)((ub >> 28) & 0xf) * 10 + (int)((ub >> 24) & 0xf);
    int dd = (int)((ub >> 20) & 0xf) * 10 + (int)((ub >> 16) & 0xf);
    int yy = (int)((ub >> 12) & 0xf) * 10 + (int)((ub >> 8) & 0xf);
    if (mm < 1 || mm > 12 || dd < 1 || dd > 31) return -1;
    int y = 2000 + yy - (mm <= 2), era = y / 400, yoe = y - era * 400;
    int doy = (153 * (mm + (mm > 2 ? -3 : 9)) + 2) / 5 + dd - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy;
}

void cp_conform_options_default(cp_conform_options *o) {
    memset(o, 0, sizeof *o);
    o->mode = CP_CONFORM_ADD_TRACKS;
    o->auto_align = 1;
    o->max_latency_ms = 100;
    o->match_level = 1;
    o->out_rate = 48000;
    o->bits = 24;
}

int cp_card_is_transmitter(const cp_card *c) { return c && c->kind == CP_KIND_TRX; }

static void logf_(const cp_conform_options *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void logf_(const cp_conform_options *o, const char *fmt, ...) {
    if (!o->log) return;
    char b[1024]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    o->log(o->log_ctx, b);
}

/* ================================================================ WAV in */

typedef struct { char id[5]; uint64_t off, size; } chunk;

typedef struct {
    char     path[1400];
    FILE    *f;
    int      ch, bits, fmt_tag;   /* 1 PCM, 3 float */
    uint32_t rate;
    uint64_t data_off, frames;
    uint64_t tref;
    uint32_t ub; int has_ub;
    int      rf64;
    chunk    ck[32]; int nck;
    char    *ixml; size_t ixml_len;
    uint8_t *bext; size_t bext_len;
    char     names[MAX_CH][64];
} wavin;

static void wav_close(wavin *w) {
    if (w->f) fclose(w->f);
    free(w->ixml); free(w->bext);
    memset(w, 0, sizeof *w);
}

static int wav_open(wavin *w, const char *path, char *err, size_t errlen) {
    memset(w, 0, sizeof *w);
    snprintf(w->path, sizeof w->path, "%s", path);
    w->f = fopen(path, "rb");
    if (!w->f) { seterr(err, errlen, "can't open %s", path); return -1; }
    uint8_t h[12];
    if (fread(h, 1, 12, w->f) != 12 || (memcmp(h, "RIFF", 4) && memcmp(h, "RF64", 4)) || memcmp(h + 8, "WAVE", 4)) {
        seterr(err, errlen, "%s is not a WAV file", path); wav_close(w); return -1;
    }
    w->rf64 = !memcmp(h, "RF64", 4);
    uint64_t ds_data = 0, ds_frames = 0, pos = 12;
    uint8_t ch[8];
    while (cp_fseek(w->f, pos, SEEK_SET) == 0 && fread(ch, 1, 8, w->f) == 8) {
        uint64_t n = le32(ch + 4);
        chunk *c = w->nck < 32 ? &w->ck[w->nck++] : NULL;
        if (c) { memcpy(c->id, ch, 4); c->id[4] = 0; c->off = pos + 8; c->size = n; }
        if (!memcmp(ch, "ds64", 4)) {
            uint8_t d[24]; if (fread(d, 1, 24, w->f) == 24) { ds_data = le64(d + 8); ds_frames = le64(d + 16); }
        } else if (!memcmp(ch, "fmt ", 4)) {
            uint8_t d[40] = {0}; if (fread(d, 1, n < 40 ? n : 40, w->f) < 16) break;
            w->fmt_tag = le16(d); w->ch = le16(d + 2); w->rate = le32(d + 4); w->bits = le16(d + 14);
            if (w->fmt_tag == 0xfffe && n >= 40) w->fmt_tag = le16(d + 24);
        } else if (!memcmp(ch, "bext", 4)) {
            w->bext = malloc(n + 1); w->bext_len = n;
            if (w->bext && fread(w->bext, 1, n, w->f) == n && n >= 346) {
                w->tref = le64(w->bext + 338);
                char d[257]; memcpy(d, w->bext, 256); d[256] = 0;
                char *u = strstr(d, "dUBITS=$");
                if (u) { w->ub = (uint32_t)strtoul(u + 8, NULL, 16); w->has_ub = 1; }
            }
        } else if (!memcmp(ch, "iXML", 4)) {
            w->ixml = malloc(n + 1);
            if (w->ixml) { w->ixml_len = fread(w->ixml, 1, n, w->f); w->ixml[w->ixml_len] = 0; }
        } else if (!memcmp(ch, "data", 4)) {
            w->data_off = pos + 8;
            uint64_t bytes = (n == 0xffffffffu && ds_data) ? ds_data : n;
            if (c) c->size = bytes;
            int fb = w->ch * (w->bits / 8);
            w->frames = fb ? bytes / (uint64_t)fb : 0;
            if (ds_frames && w->rf64 && n == 0xffffffffu) w->frames = ds_frames;
            n = bytes;
        }
        pos += 8 + n + (n & 1);
    }
    if (!w->ch || !w->rate || !w->data_off || (w->bits != 16 && w->bits != 24 && w->bits != 32)) {
        seterr(err, errlen, "%s: unsupported WAV format", path); wav_close(w); return -1;
    }
    if (w->ch > MAX_CH) { seterr(err, errlen, "%s: too many channels", path); wav_close(w); return -1; }
    /* track names from iXML, by interleave index */
    for (char *p = w->ixml; p && (p = strstr(p, "<TRACK>")) != NULL; p++) {
        char *e = strstr(p, "</TRACK>"); if (!e) break;
        char *ii = strstr(p, "<INTERLEAVE_INDEX>"), *nm = strstr(p, "<NAME>");
        if (ii && ii < e) {
            int k = atoi(ii + 18) - 1;
            if (k >= 0 && k < w->ch && nm && nm < e) {
                char *ne = strstr(nm, "</NAME>");
                if (ne && ne < e) { size_t l = (size_t)(ne - nm - 6); if (l > 63) l = 63; memcpy(w->names[k], nm + 6, l); w->names[k][l] = 0; }
            }
        }
        p = e;
    }
    return 0;
}

/* ------------------------------------------------ edits for WAV files */

/* Replace (or drop, when val is "") the bext description line "key=..."; add it if missing. */
static void bext_desc_set(wavin *w, const char *key, const char *val) {
    if (!w->bext || w->bext_len < 256) return;
    char d[257]; memcpy(d, w->bext, 256); d[256] = 0;
    char out[520] = ""; size_t ol = 0, kl = strlen(key);
    for (char *line = d; *line; ) {
        char *nl = strchr(line, '\n'); size_t ll = nl ? (size_t)(nl - line + 1) : strlen(line);
        if (!(strncmp(line, key, kl) == 0 && line[kl] == '=')) { memcpy(out + ol, line, ll); ol += ll; out[ol] = 0; }
        line += ll;
    }
    if (val[0]) ol += (size_t)snprintf(out + ol, sizeof out - ol, "%s=%s\r\n", key, val);
    if (ol > 256) ol = 256;
    memset(w->bext, 0, 256); memcpy(w->bext, out, ol);
}

/* Replace (or drop, when val is "") the iXML element <tag>...</tag> (top level of BWFXML);
   add it after the iXML version (or <BWFXML>) if missing. */
static void ixml_set(wavin *w, const char *tag, const char *val) {
    if (!w->ixml) return;
    char open_[48], close_[48]; snprintf(open_, sizeof open_, "<%s>", tag); snprintf(close_, sizeof close_, "</%s>", tag);
    char esc[200] = ""; size_t el = 0;
    for (const char *p = val; *p && el < sizeof esc - 8; p++) {
        const char *r = *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : NULL;
        if (r) { memcpy(esc + el, r, strlen(r)); el += strlen(r); } else esc[el++] = *p;
    }
    esc[el] = 0;
    char ins[260] = ""; if (val[0]) snprintf(ins, sizeof ins, "%s%s%s", open_, esc, close_);
    char *a = strstr(w->ixml, open_), *b = a ? strstr(a, close_) : NULL;
    size_t pre, cut;
    if (a && b) { pre = (size_t)(a - w->ixml); cut = (size_t)(b + strlen(close_) - a); }
    else {
        if (!val[0]) return;
        char *v = strstr(w->ixml, "</IXML_VERSION>");
        char *h = v ? v + 15 : strstr(w->ixml, "<BWFXML>");
        if (!h) return;
        if (!v) h += 8;
        pre = (size_t)(h - w->ixml); cut = 0;
    }
    size_t len = strlen(w->ixml), nl = len - cut + strlen(ins);
    char *x = malloc(nl + 1); if (!x) return;
    memcpy(x, w->ixml, pre); memcpy(x + pre, ins, strlen(ins));
    memcpy(x + pre + strlen(ins), w->ixml + pre + cut, len - pre - cut); x[nl] = 0;
    free(w->ixml); w->ixml = x; w->ixml_len = nl;
}

/* The edit for this file, if any (by file name, size and time reference). */
static const cp_take_edit *wav_edit_for(const wavin *w, const cp_conform_options *o) {
    if (!o || !o->nwav_edits || !o->wav_edits) return NULL;
    const char *b = strrchr(w->path, '/'), *b2 = strrchr(w->path, '\\'); if (b2 > b) b = b2;
    b = b ? b + 1 : w->path;
    cp_stat_t st; if (cp_stat(w->path, &st)) return NULL;
    for (int i = 0; i < o->nwav_edits; i++) {
        const cp_wav_edit *e = &o->wav_edits[i];
        if (e->name && !strcmp(e->name, b) && e->size == (uint64_t)st.st_size && e->tref == w->tref) return &e->e;
    }
    return NULL;
}

static void wav_apply_edit(wavin *w, const cp_take_edit *e) {
    if (e->set & CP_EDIT_SCENE) { bext_desc_set(w, "dSCENE", e->scene); ixml_set(w, "SCENE", e->scene); }
    if (e->set & CP_EDIT_TAKE) { bext_desc_set(w, "dTAKE", e->take); ixml_set(w, "TAKE", e->take); }
    if (e->set & CP_EDIT_NOTE) { bext_desc_set(w, "dNOTE", e->note); ixml_set(w, "NOTE", e->note); }
    if (e->set & CP_EDIT_CIRCLED) ixml_set(w, "CIRCLED", e->circled ? "TRUE" : "");
    if (e->set & CP_EDIT_UB) {
        char u[16]; snprintf(u, sizeof u, "$%08X", e->userbits);
        bext_desc_set(w, "dUBITS", u);
        snprintf(u, sizeof u, "%08X", e->userbits); ixml_set(w, "UBITS", w->ixml && strstr(w->ixml, "<UBITS>") ? u : "");
        w->ub = e->userbits; w->has_ub = 1;
    }
    for (int k = 0; k < w->ch && k < CP_MAX_TRACKS; k++)
        if ((e->names_set >> k) & 1) snprintf(w->names[k], sizeof w->names[k], "%s", e->track_names[k]);
}

/* wav_open, then the file's edit (if the options have one for it). */
static int wav_open_e(wavin *w, const char *path, const cp_conform_options *o, char *err, size_t errlen) {
    if (wav_open(w, path, err, errlen)) return -1;
    const cp_take_edit *e = wav_edit_for(w, o);
    if (e) wav_apply_edit(w, e);
    return 0;
}

/* Read frames [start, start+n) as float (full scale ±2^31). */
static int wav_read(wavin *w, uint64_t start, size_t n, float *out, uint8_t *scratch) {
    int bps = w->bits / 8; size_t fb = (size_t)w->ch * (size_t)bps;
    if (start >= w->frames) { memset(out, 0, n * (size_t)w->ch * sizeof(float)); return 0; }
    size_t k = n; if (start + k > w->frames) k = (size_t)(w->frames - start);
    if (cp_fseek(w->f, w->data_off + start * fb, SEEK_SET) != 0) return -1;
    size_t got = fread(scratch, 1, k * fb, w->f) / fb;
    size_t m = got * (size_t)w->ch;
    for (size_t i = 0; i < m; i++) {
        const uint8_t *p = scratch + i * (size_t)bps;
        float v;
        if (bps == 2) v = (float)(int32_t)((uint32_t)le16(p) << 16);
        else if (bps == 3) v = (float)(int32_t)(((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24));
        else if (w->fmt_tag == 3) { float f; memcpy(&f, p, 4); v = f * 2147483648.0f; }
        else v = (float)(int32_t)le32(p);
        out[i] = v;
    }
    if (got < n) memset(out + m, 0, (n - got) * (size_t)w->ch * sizeof(float));
    return (int)got;
}

/* =========================================================== CSV in */

typedef struct { char file[512]; } csvrow;

/* Field `want` of one CSV line (0-based), quotes removed and spaces trimmed. */
static void csv_field(const char *line, int want, char *out, size_t n) {
    int col = 0; size_t k = 0; int q = 0;
    out[0] = 0;
    for (const char *p = line; *p && *p != '\n' && *p != '\r'; p++) {
        if (*p == '"') { if (q && p[1] == '"') { if (col == want && k + 1 < n) out[k++] = '"'; p++; } else q = !q; continue; }
        if (*p == ',' && !q) { if (col == want) break; col++; continue; }
        if (col == want && k + 1 < n) out[k++] = *p;
    }
    out[k] = 0;
    while (k && isspace((unsigned char)out[k - 1])) out[--k] = 0;
    size_t b = 0; while (out[b] && isspace((unsigned char)out[b])) b++;
    if (b) memmove(out, out + b, k - b + 1);
}

/* A sound report: a "FileID" header line, then a line per file. The file name is the FileName
   column (Zaxcom recorders and ZaxConvert quote it; the Nova doesn't), else the second column. */
static int read_report(const char *path, csvrow **rows, char *err, size_t errlen) {
    FILE *f = fopen(path, "r");
    if (!f) { seterr(err, errlen, "can't open %s", path); return -1; }
    char line[8192]; int n = 0, cap = 0, hdr = 0, col = 1;
    *rows = NULL;
    while (fgets(line, sizeof line, f)) {
        if (!hdr) {
            if (strncmp(line, "FileID", 6) == 0) {
                hdr = 1;
                for (int c = 0; c < 64; c++) {
                    char h[64]; csv_field(line, c, h, sizeof h);
                    if (!strcasecmp(h, "FileName") || !strcasecmp(h, "File Name")) { col = c; break; }
                }
            }
            continue;
        }
        char name[512]; csv_field(line, col, name, sizeof name);
        if (!name[0]) continue;
        if (n == cap) { cap = cap ? cap * 2 : 64; csvrow *r = realloc(*rows, (size_t)cap * sizeof **rows); if (!r) break; *rows = r; }
        snprintf((*rows)[n].file, sizeof (*rows)[n].file, "%s", name); n++;
    }
    fclose(f);
    if (!hdr) { seterr(err, errlen, "%s is not a sound report (no FileID header)", path); free(*rows); *rows = NULL; return -1; }
    return n;
}

/* A folder of BWF files (e.g. a recorder's mirror card) used in place of a sound report.
   Lists .wav files under `dir`, a few folders deep, as paths relative to it. Hidden files,
   macOS "._" files and earlier "_Conformed" output folders are skipped. */
static int add_row(csvrow **rows, int *n, int *cap, const char *rel) {
    if (*n == *cap) { int c = *cap ? *cap * 2 : 64; csvrow *r = realloc(*rows, (size_t)c * sizeof **rows); if (!r) return -1; *rows = r; *cap = c; }
    size_t l = strlen(rel); if (l >= sizeof (*rows)[0].file) return 0;
    memcpy((*rows)[*n].file, rel, l + 1); (*n)++;
    return 0;
}
static void scan_dir(const char *root, const char *rel, int depth, const char *skip, csvrow **rows, int *n, int *cap) {
    char path[1400];
    snprintf(path, sizeof path, "%s%s%s", root, rel[0] ? "/" : "", rel);
    if (skip && skip[0] && !strcmp(path, skip)) return;
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        const char *nm = e->d_name;
        if (nm[0] == '.') continue;
        char r2[1024], full[1400]; cp_stat_t st;
        snprintf(r2, sizeof r2, "%s%s%s", rel, rel[0] ? "/" : "", nm);
        snprintf(full, sizeof full, "%s/%s", root, r2);
        if (cp_stat(full, &st)) continue;
        size_t l = strlen(nm);
        if (S_ISDIR(st.st_mode)) {
            if (depth < 4 && !(l >= 10 && !strcmp(nm + l - 10, "_Conformed"))) scan_dir(root, r2, depth + 1, skip, rows, n, cap);
        } else if (S_ISREG(st.st_mode) && l > 4 && !strcasecmp(nm + l - 4, ".wav") && strlen(r2) < sizeof (*rows)[0].file) {
            if (add_row(rows, n, cap, r2)) break;
        }
    }
    closedir(d);
}
static int cmp_row(const void *a, const void *b) { return strcmp(((const csvrow *)a)->file, ((const csvrow *)b)->file); }
static int scan_wavs(const char *dir, const char *skip, csvrow **rows, char *err, size_t errlen) {
    int n = 0, cap = 0; *rows = NULL;
    cp_stat_t st;
    if (cp_stat(dir, &st) || !S_ISDIR(st.st_mode)) { seterr(err, errlen, "can't open folder %s", dir); return -1; }
    scan_dir(dir, "", 0, skip, rows, &n, &cap);
    if (n == 0) { seterr(err, errlen, "no WAV files in %s", dir); free(*rows); *rows = NULL; return -1; }
    qsort(*rows, (size_t)n, sizeof **rows, cmp_row);
    return n;
}

/* Recording day from a MMDDYY folder in the file's path (mirror cards file takes by day),
   for files without user bits. */
static int folder_day(const char *rel) {
    int day = -1;
    const char *p = rel;
    while (*p) {
        const char *e = strchr(p, '/'); if (!e) break;        /* folders only, not the file name */
        if (e - p == 6) {
            int digits = 1; for (int i = 0; i < 6; i++) if (!isdigit((unsigned char)p[i])) digits = 0;
            if (digits) { char b[7]; memcpy(b, p, 6); b[6] = 0; int d = ub_day((uint32_t)strtoul(b, NULL, 16) << 8); if (d >= 0) day = d; }
        }
        p = e + 1;
    }
    return day;
}

/* ========================================================= interpolator */

#define KZ 32               /* taps each side */
#define KP 512              /* phases */
static float *g_kern;       /* (KP+1) x 2KZ */

static double bessel0(double x) { double s = 1, t = 1; for (int k = 1; k < 40; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; }
static void fft_tables_init(void);
static void kern_init(void) {
    fft_tables_init();
    if (g_kern) return;
    float *k = malloc(sizeof(float) * (KP + 1) * 2 * KZ);
    if (!k) return;
    const double fc = 0.47, beta = 8.6, ib = 1.0 / bessel0(beta);
    for (int ph = 0; ph <= KP; ph++)
        for (int j = 0; j < 2 * KZ; j++) {
            double t = (double)ph / KP + KZ - 1 - j;
            double x = 2 * fc * t, s = fabs(x) < 1e-12 ? 1.0 : sin(M_PI * x) / (M_PI * x);
            double u = t / KZ, w = fabs(u) >= 1 ? 0 : bessel0(beta * sqrt(1 - u * u)) * ib;
            k[ph * 2 * KZ + j] = (float)(2 * fc * s * w);
        }
    g_kern = k;
}

/* A transmitter take decoded into a sliding window, sampled at fractional positions. */
typedef struct {
    cp_card *card; const cp_take *t;
    cp_trx_reader *rd;
    float   *buf;  int64_t base;  int len, cap;   /* buf[i] = sample base+i */
} txsrc;

static void txsrc_close(txsrc *s) { if (s->rd) cp__trx_reader_close(s->rd); free(s->buf); memset(s, 0, sizeof *s); }

/* Make sure samples [lo, hi) are in the window (zeros outside the take). */
static int txsrc_need(txsrc *s, int64_t lo, int64_t hi) {
    if (!s->buf) { s->cap = 1 << 18; s->buf = malloc(sizeof(float) * (size_t)s->cap); if (!s->buf) return -1; s->len = 0; s->base = lo; }
    if (lo < s->base || lo > s->base + s->len + 65536) {           /* jump: reopen */
        if (s->rd) cp__trx_reader_close(s->rd);
        s->rd = NULL; s->base = lo; s->len = 0;
    }
    if (lo - s->base > s->cap / 2) {                                /* slide */
        int64_t drop = lo - s->base; if (drop > s->len) drop = s->len;
        memmove(s->buf, s->buf + drop, sizeof(float) * (size_t)(s->len - drop));
        s->len -= (int)drop; s->base += drop;
    }
    while (s->base + s->len < hi) {
        if (s->len >= s->cap) { s->cap *= 2; float *nb = realloc(s->buf, sizeof(float) * (size_t)s->cap); if (!nb) return -1; s->buf = nb; }
        int64_t want = s->base + s->len;
        int room = s->cap - s->len;
        if (want < 0 || (uint64_t)want >= s->t->samples) {        /* outside the take: silence */
            int64_t stop = want < 0 ? (hi < 0 ? hi : 0) : hi;
            int64_t k = stop - want; if (k > room) k = room; if (k < 1) k = 1;
            memset(s->buf + s->len, 0, sizeof(float) * (size_t)k); s->len += (int)k;
            continue;
        }
        if (!s->rd) s->rd = cp__trx_reader_open(s->card, s->t, want);
        if (!s->rd) return -1;
        if (cp__trx_reader_pos(s->rd) != want) { cp__trx_reader_close(s->rd); s->rd = cp__trx_reader_open(s->card, s->t, want); if (!s->rd) return -1; }
        int k = room < 65536 ? room : 65536;
        int got = cp__trx_reader_read(s->rd, s->buf + s->len, NULL, k);
        if (got <= 0) { memset(s->buf + s->len, 0, sizeof(float) * (size_t)k); got = k; cp__trx_reader_close(s->rd); s->rd = NULL; }
        s->len += got;
    }
    return 0;
}

static inline float txsrc_at(txsrc *s, double p) {
    double fl = floor(p); int64_t i0 = (int64_t)fl;
    double fr = (p - fl) * KP; int ph = (int)fr; float a = (float)(fr - ph);
    const float *k0 = g_kern + ph * 2 * KZ, *k1 = k0 + 2 * KZ;
    const float *x = s->buf + (i0 - KZ + 1 - s->base);
    float acc = 0;
    for (int j = 0; j < 2 * KZ; j++) acc += x[j] * (k0[j] + a * (k1[j] - k0[j]));
    return acc;
}

/* Render n output samples at positions p0 + k*step (in take samples). */
static int txsrc_render(txsrc *s, double p0, double step, int n, float *out) {
    double p1 = p0 + step * (n - 1);
    int64_t lo = (int64_t)floor(p0 < p1 ? p0 : p1) - KZ, hi = (int64_t)floor(p0 > p1 ? p0 : p1) + KZ + 2;
    if (txsrc_need(s, lo, hi)) return -1;
    for (int k = 0; k < n; k++) out[k] = 256.0f * txsrc_at(s, p0 + step * k);   /* 24-bit → ±2^31 */
    return 0;
}

/* ================================================================ FFT */

/* Any power-of-two size (the Sync view's); conform's measuring uses the faster fft4 below. */
static void fft_any(double *re, double *im, int n, int inv) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit;
        if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double a = 2 * M_PI / len * (inv ? 1 : -1), wr = cos(a), wi = sin(a);
        for (int i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int u = i + k, v = u + len / 2;
                double xr = re[v] * cr - im[v] * ci, xi = re[v] * ci + im[v] * cr;
                re[v] = re[u] - xr; im[v] = im[u] - xi; re[u] += xr; im[u] += xi;
                double t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
            }
        }
    }
}

/* ========================================================== measurement */

#define WIN  (1 << 16)
#define NFFT (1 << 17)

/* NFFT-point transforms with a twiddle table and radix-4 passes (half as many passes over
   memory as radix-2): about 1.8x faster than fft_any, same results to rounding. */
static double *g_twc, *g_tws;   /* cos / sin(2 pi k / NFFT), k < NFFT/2 */
static int    *g_rev;           /* bit-reversed index */
static void fft_tables_init(void) {
    if (g_rev) return;
    double *c = malloc(sizeof(double) * NFFT / 2), *sn = malloc(sizeof(double) * NFFT / 2);
    int *r = malloc(sizeof(int) * NFFT);
    if (!c || !sn || !r) { free(c); free(sn); free(r); return; }
    for (int k = 0; k < NFFT / 2; k++) { c[k] = cos(2 * M_PI * k / NFFT); sn[k] = sin(2 * M_PI * k / NFFT); }
    for (int i = 0, j = 0; i < NFFT; i++) { r[i] = j; int bit = NFFT >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; }
    g_twc = c; g_tws = sn; g_rev = r;
}
static void fft4(double *re, double *im, int inv) {
    for (int i = 0; i < NFFT; i++) {
        int j = g_rev[i];
        if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    const double sg = inv ? 1 : -1;
    int len = 1, lg = 0;
    while ((1 << lg) < NFFT) lg++;
    if (lg & 1) {                                   /* odd log2: one radix-2 pass first */
        for (int i = 0; i < NFFT; i += 2) {
            double ar = re[i], ai = im[i], br = re[i + 1], bi = im[i + 1];
            re[i] = ar + br; im[i] = ai + bi; re[i + 1] = ar - br; im[i + 1] = ai - bi;
        }
        len = 2;
    }
    for (; len < NFFT; len <<= 2) {                 /* two radix-2 stages per pass */
        const int step = NFFT / (len * 4);
        for (int i = 0; i < NFFT; i += len * 4)
            for (int k = 0; k < len; k++) {
                const double w1r = g_twc[2 * k * step], w1i = sg * g_tws[2 * k * step];
                const double w2r = g_twc[k * step],     w2i = sg * g_tws[k * step];
                const int a = i + k, b = a + len, c = b + len, d = c + len;
                double xr = re[b] * w1r - im[b] * w1i, xi = re[b] * w1i + im[b] * w1r;
                const double a0r = re[a] + xr, a0i = im[a] + xi, a1r = re[a] - xr, a1i = im[a] - xi;
                xr = re[d] * w1r - im[d] * w1i; xi = re[d] * w1i + im[d] * w1r;
                const double c0r = re[c] + xr, c0i = im[c] + xi, c1r = re[c] - xr, c1i = im[c] - xi;
                const double yr = c0r * w2r - c0i * w2i, yi = c0r * w2i + c0i * w2r;
                re[a] = a0r + yr; im[a] = a0i + yi; re[c] = a0r - yr; im[c] = a0i - yi;
                const double zr = c1r * w2r - c1i * w2i, zi = c1r * w2i + c1i * w2r;
                const double tr = -sg * zi, ti = sg * zr;          /* times sg*i */
                re[b] = a1r + tr; im[b] = a1i + ti; re[d] = a1r - tr; im[d] = a1i - ti;
            }
    }
}
static void fft(double *re, double *im, int n, int inv) {
    if (n == NFFT && g_rev) fft4(re, im, inv); else fft_any(re, im, n, inv);
}

typedef struct { double t, lag, corr, gain; } meas;

typedef struct {
    int     ok, nwin, track;      /* best-matching recorder channel (0-based), -1 none */
    int     phat;                 /* measured by GCC-PHAT (it fitted more tightly than plain correlation) */
    int     other_ok;             /* the other method also matched ... */
    double  other_mid;            /* ... at this lag (samples, middle of the take) */
    int     manual;               /* latency set by hand (Sync view) */
    double  c0, c1;               /* lag (recorder samples) = c0 + c1 * frame */
    double  corr, gain;
    double  lag_start, lag_end;
} lagfit;

/* Map: recorder frame k  ->  take sample position, without latency. */
typedef struct { double a, b; } posmap;

static int cmp_d(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

/* Each window is measured two ways:
     plain cross-correlation, which follows where most of the energy is (in speech, the
       low-mid frequencies), and
     GCC-PHAT, which weighs every frequency from 100 Hz to 8 kHz equally, so a filtered
       path or a strong low end can't pull it.
   Both are fitted to a line (latency + clock drift) and the one whose windows sit more
   tightly on its line (smaller standard error) is used. GCC-PHAT confidence is the peak
   as a share of a perfect match (1.0). */
#define PHAT_MIN 0.25
#define PLAIN_MIN 0.5

typedef struct { int ok, n, track; double c0, c1, corr, gain, se; } mfit;

static int find_peak(const double *x, int maxlag, double *lag, double *val) {
    int bi = 0; double bv = -1e300;
    for (int l = -maxlag; l <= maxlag; l++) { double v = x[(l + NFFT) % NFFT]; if (v > bv) { bv = v; bi = l; } }
    double y0 = x[(bi - 1 + NFFT) % NFFT], y2 = x[(bi + 1 + NFFT) % NFFT], den = y0 - 2 * bv + y2;   /* bi may be negative */
    *lag = bi + (den != 0 ? 0.5 * (y0 - y2) / den : 0);
    *val = bv;
    return bi;
}

/* Fit lag = c0 + c1*t to the best track's confident windows: around the median, then
   again without outliers. se: standard error of the fitted line (samples). */
static void fit_windows(const meas *ms, int nw, int ch, const double *score, double th, uint64_t span, mfit *f) {
    memset(f, 0, sizeof *f); f->track = -1; f->se = 1e9;
    int best = -1;
    for (int c = 0; c < ch; c++) if (score[c] > 0 && (best < 0 || score[c] > score[best])) best = c;
    if (best < 0) return;
    double lags[64]; int nl = 0;
    for (int wi = 0; wi < nw && nl < 64; wi++) { const meas *x = &ms[wi * ch + best]; if (x->corr >= th) lags[nl++] = x->lag; }
    if (nl == 0) return;
    qsort(lags, (size_t)nl, sizeof *lags, cmp_d);
    double c0 = lags[nl / 2], c1 = 0; int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        double sw = 0, st = 0, sl = 0, stt = 0, stl = 0, sc = 0, sg = 0; n = 0;
        for (int wi = 0; wi < nw; wi++) {
            const meas *x = &ms[wi * ch + best];
            if (x->corr < th) continue;
            if (fabs(x->lag - (c0 + c1 * x->t)) > (pass ? 3.0 : 40.0)) continue;
            sw += 1; st += x->t; sl += x->lag; stt += x->t * x->t; stl += x->t * x->lag; sc += x->corr; sg += x->gain; n++;
        }
        if (n == 0) return;
        double den = sw * stt - st * st;
        if (n >= 2 && den > 0) {
            double cc1 = (sw * stl - st * sl) / den, cc0 = (sl - cc1 * st) / sw;
            if (fabs(cc1) * (double)span < 200) { c1 = cc1; c0 = cc0; } else { c1 = 0; c0 = sl / sw; }
        } else { c1 = 0; c0 = sl / sw; }
        f->corr = sc / n; f->gain = sg / n;
    }
    double ss = 0;
    for (int wi = 0; wi < nw; wi++) {
        const meas *x = &ms[wi * ch + best];
        if (x->corr < th) continue;
        double r = x->lag - (c0 + c1 * x->t);
        if (fabs(r) <= 3.0) ss += r * r;
    }
    f->ok = 1; f->n = n; f->track = best; f->c0 = c0; f->c1 = c1;
    /* precision of the line; with few windows, fall back to a coarse figure */
    f->se = n >= 3 ? sqrt(ss / (n - 2)) / sqrt((double)n) : 1.0 / n;
}

static int measure(wavin *w, txsrc *s, posmap m, uint64_t f0, uint64_t f1, const cp_conform_options *o, lagfit *fit,
                   meas *wout, int *nwout) {
    (void)o;
    *nwout = 0;
    memset(fit, 0, sizeof *fit); fit->track = -1;
    int maxlag = (int)(o->max_latency_ms * w->rate / 1000.0);
    if (maxlag < 16) maxlag = 16;
    if (maxlag > NFFT - WIN - 2) maxlag = NFFT - WIN - 2;
    uint64_t span = f1 - f0;
    int nw = span < WIN ? 0 : (int)((span - WIN) / (w->rate * 3)) + 1;
    if (nw > 40) nw = 40;
    if (nw < 1) return 0;
    double *re = malloc(sizeof(double) * NFFT), *im = malloc(sizeof(double) * NFFT);
    double *tr = malloc(sizeof(double) * NFFT), *ti = malloc(sizeof(double) * NFFT);
    double *pr = malloc(sizeof(double) * NFFT), *pi = malloc(sizeof(double) * NFFT);
    double *ar = malloc(sizeof(double) * NFFT), *ai = malloc(sizeof(double) * NFFT);
    float *rec = malloc(sizeof(float) * (size_t)WIN * (size_t)w->ch), *tx = malloc(sizeof(float) * WIN);
    uint8_t *scr = malloc((size_t)WIN * (size_t)w->ch * 4);
    meas *mp = calloc((size_t)nw * (size_t)w->ch, sizeof *mp), *mh = calloc((size_t)nw * (size_t)w->ch, sizeof *mh);
    double sp[MAX_CH] = {0}, sh[MAX_CH] = {0};
    int rc = -1;
    if (!re || !im || !tr || !ti || !pr || !pi || !ar || !ai || !rec || !tx || !scr || !mp || !mh) goto out;
    const double flo = 100.0 * NFFT / w->rate, fhi = 8000.0 * NFFT / w->rate, nbins = 2.0 * (fhi - flo);
    const int debug = getenv("CARDPULL_MEASURE_DEBUG") != NULL;
    for (int wi = 0; wi < nw; wi++) {
        uint64_t st = f0 + (nw == 1 ? (span - WIN) / 2 : (uint64_t)((double)(span - WIN) * wi / (nw - 1)));
        if (txsrc_render(s, m.a + m.b * (double)st, m.b, WIN, tx)) goto out;
        if (wav_read(w, st, WIN, rec, scr) < 0) goto out;
        double et = 0;
        for (int i = 0; i < NFFT; i++) { tr[i] = i < WIN ? tx[i] : 0; ti[i] = 0; et += i < WIN ? (double)tx[i] * tx[i] : 0; }
        if (et < 1e10 * WIN) continue;                                   /* transmitter silent here */
        fft(tr, ti, NFFT, 0);
        /* Two recorder tracks per transform: c0 in the real part, c1 in the imaginary part, then
           split apart. Each track's plain and GCC-PHAT correlations come back from one inverse
           transform too (plain in the real part, PHAT in the imaginary): both are real signals. */
        for (int c0 = 0; c0 < w->ch; c0 += 2) {
            const int c1 = c0 + 1 < w->ch ? c0 + 1 : -1;
            double er0 = 0, er1 = 0;
            for (int i = 0; i < NFFT; i++) {
                double v0 = i < WIN ? rec[(size_t)i * (size_t)w->ch + (size_t)c0] : 0;
                double v1 = (i < WIN && c1 >= 0) ? rec[(size_t)i * (size_t)w->ch + (size_t)c1] : 0;
                re[i] = v0; im[i] = v1; er0 += v0 * v0; er1 += v1 * v1;
            }
            const int use0 = er0 >= 1e10 * WIN, use1 = c1 >= 0 && er1 >= 1e10 * WIN;
            if (!use0 && !use1) continue;
            fft(re, im, NFFT, 0);
            for (int i = 0; i <= NFFT / 2; i++) {                     /* track c0 -> (ar, ai), c1 -> (pr, pi) */
                const int j = (NFFT - i) & (NFFT - 1);
                const double zr = re[i], zi = im[i], yr = re[j], yi = im[j];
                ar[i] = 0.5 * (zr + yr); ai[i] = 0.5 * (zi - yi);
                pr[i] = 0.5 * (zi + yi); pi[i] = -0.5 * (zr - yr);
                ar[j] = ar[i]; ai[j] = -ai[i]; pr[j] = pr[i]; pi[j] = -pi[i];
            }
            for (int h = 0; h < 2; h++) {
                const int c = h ? c1 : c0;
                if (!(h ? use1 : use0)) continue;
                const double er = h ? er1 : er0;
                const double *sr = h ? pr : ar, *si = h ? pi : ai;
                /* PHAT is scaled up to the plain correlation's size, so the plain one's rounding
                   doesn't swamp it in the shared transform, and back down after. */
                const double sc = sqrt(er * et), isc = 1.0 / sc;
                for (int i = 0; i < NFFT; i++) {                      /* X = S conj(T); X + i * PHAT(X) */
                    const double a = sr[i], b = si[i];
                    const double xr = a * tr[i] + b * ti[i], xi = b * tr[i] - a * ti[i];
                    const int k = i <= NFFT / 2 ? i : NFFT - i;
                    const double mg = sqrt(xr * xr + xi * xi);
                    double hr = 0, hi = 0;
                    if (!(k < flo || k > fhi || mg <= 0)) { hr = sc * xr / mg; hi = sc * xi / mg; }
                    re[i] = xr - hi; im[i] = xi + hr;
                }
                fft(re, im, NFFT, 1);
                double lp, vp, lh, vh;
                find_peak(re, maxlag, &lp, &vp);
                find_peak(im, maxlag, &lh, &vh);
                vh *= isc;
                vp /= NFFT;
                double gain = vp / et;                                    /* plain least-squares level */
                meas *a = &mp[wi * w->ch + c], *b = &mh[wi * w->ch + c];
                a->t = b->t = (double)st + WIN / 2.0;
                a->lag = lp; a->corr = vp / sqrt(er * et); a->gain = gain;
                b->lag = lh; b->corr = vh / nbins;      b->gain = gain;
                if (a->corr > 0) sp[c] += a->corr;
                if (b->corr > 0) sh[c] += b->corr;
                if (debug) fprintf(stderr, "win %d ch %d plain %.3f (%.3f) phat %.3f (%.3f)\n", wi, c, lp, a->corr, lh, b->corr);
            }
        }
    }
    rc = 0;
    mfit P, H;
    fit_windows(mp, nw, w->ch, sp, PLAIN_MIN, span, &P);
    fit_windows(mh, nw, w->ch, sh, PHAT_MIN, span, &H);
    const char *force = getenv("CARDPULL_METHOD");                       /* testing: "plain" or "phat" */
    int usephat = !P.ok ? 1 : !H.ok ? 0 : H.se < P.se;
    if (force && !strcmp(force, "plain") && P.ok) usephat = 0;
    if (force && !strcmp(force, "phat") && H.ok) usephat = 1;
    if (debug) fprintf(stderr, "plain: %s n %d lag %.3f se %.4f | GCC-PHAT: %s n %d lag %.3f se %.4f -> %s\n",
                       P.ok ? "ok" : "--", P.n, P.c0 + P.c1 * (f0 + f1) / 2.0, P.se, H.ok ? "ok" : "--", H.n, H.c0 + H.c1 * (f0 + f1) / 2.0, H.se, usephat ? "GCC-PHAT" : "plain");
    mfit *F = usephat ? &H : &P;
    if (!F->ok) goto out;
    meas *ms = usephat ? mh : mp; double th = usephat ? PHAT_MIN : PLAIN_MIN;
    fit->ok = 1; fit->nwin = F->n; fit->track = F->track; fit->corr = F->corr; fit->gain = F->gain;
    fit->c0 = F->c0; fit->c1 = F->c1; fit->phat = usephat;
    fit->other_ok = usephat ? P.ok : H.ok;
    fit->other_mid = usephat ? P.c0 + P.c1 * (f0 + f1) / 2.0 : H.c0 + H.c1 * (f0 + f1) / 2.0;
    for (int wi = 0; wi < nw; wi++) { meas *x = &ms[wi * w->ch + F->track]; if (x->corr >= th) wout[(*nwout)++] = *x; }
    fit->lag_start = fit->c0 + fit->c1 * (double)f0; fit->lag_end = fit->c0 + fit->c1 * (double)f1;
out:
    free(re); free(im); free(tr); free(ti); free(pr); free(pi); free(ar); free(ai); free(rec); free(tx); free(scr); free(mp); free(mh);
    return rc;
}

/* ============================================================ output */

typedef struct {
    int      nch;
    char     names[MAX_CH][80];
    int      bits, fmt_tag;
    uint32_t rate;
    uint64_t frames;
    /* one file of a mono set (set_total > 0): its track number and the set's id */
    int      set_total, set_index;
    char     family[200];
} outfmt;

static int wr(FILE *f, const void *p, size_t n) { return fwrite(p, 1, n, f) == n ? 0 : -1; }
static int wr_chunk_hdr(FILE *f, const char *id, uint32_t n) { uint8_t h[8]; memcpy(h, id, 4); put32(h + 4, n); return wr(f, h, 8); }

static void xml_escape(char *dst, size_t n, const char *s) {
    size_t o = 0;
    for (; *s && o + 7 < n; s++) {
        const char *r = NULL;
        switch (*s) { case '&': r = "&amp;"; break; case '<': r = "&lt;"; break; case '>': r = "&gt;"; break; case '"': r = "&quot;"; break; }
        if (r) { size_t l = strlen(r); memcpy(dst + o, r, l); o += l; } else dst[o++] = *s;
    }
    dst[o] = 0;
}

static char *make_track_list(const outfmt *of) {
    size_t cap = 256 + (size_t)of->nch * 400; char *x = malloc(cap); if (!x) return NULL;
    size_t o = (size_t)snprintf(x, cap, "<TRACK_LIST>\r<TRACK_COUNT>%d</TRACK_COUNT>\r", of->nch);
    for (int i = 0; i < of->nch; i++) {
        char nm[256]; xml_escape(nm, sizeof nm, of->names[i]);
        o += (size_t)snprintf(x + o, cap - o, "<TRACK><CHANNEL_INDEX>%d</CHANNEL_INDEX><INTERLEAVE_INDEX>%d</INTERLEAVE_INDEX><NAME>%s</NAME></TRACK>\r",
                              of->set_total ? of->set_index : i + 1, i + 1, nm);
    }
    snprintf(x + o, cap - o, "</TRACK_LIST>\r");
    return x;
}

/* iXML of the source with its track list replaced (or a minimal one). */
static char *make_ixml(const char *src, const outfmt *of, const char *tape, const char *speed_xml, uint64_t tref) {
    char *tl = make_track_list(of); if (!tl) return NULL;
    size_t cap = (src ? strlen(src) : 0) + strlen(tl) + 2048;
    char *x = malloc(cap); if (!x) { free(tl); return NULL; }
    const char *a = src ? strstr(src, "<TRACK_LIST>") : NULL, *b = src ? strstr(src, "</TRACK_LIST>") : NULL;
    if (a && b && b > a) {
        b += strlen("</TRACK_LIST>"); while (*b == '\r' || *b == '\n') b++;
        size_t pre = (size_t)(a - src);
        memcpy(x, src, pre); x[pre] = 0;
        strcat(x, tl);
        /* drop the source's trailing space padding */
        size_t l = strlen(b); while (l && b[l - 1] == ' ') l--;
        strncat(x, b, l);
    } else {
        char tp[128]; xml_escape(tp, sizeof tp, tape ? tape : "");
        snprintf(x, cap, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r<BWFXML>\r<IXML_VERSION>1.27</IXML_VERSION>\r"
                 "<TAPE>%s</TAPE>\r%s%s<BEXT>\r<BWF_ORIGINATOR>Card Pull</BWF_ORIGINATOR>\r"
                 "<BWF_TIME_REFERENCE_LOW>%u</BWF_TIME_REFERENCE_LOW>\r<BWF_TIME_REFERENCE_HIGH>%u</BWF_TIME_REFERENCE_HIGH>\r"
                 "</BEXT>\r</BWFXML>\r", tp, speed_xml ? speed_xml : "", tl, (uint32_t)tref, (uint32_t)(tref >> 32));
    }
    free(tl);
    if (of->set_total) {      /* a file of a mono set: its own FILE_SET */
        char fam[256], fs[700]; xml_escape(fam, sizeof fam, of->family);
        snprintf(fs, sizeof fs, "<FILE_SET><TOTAL_FILES>%d</TOTAL_FILES><FAMILY_UID>%s</FAMILY_UID><FAMILY_NAME>%s</FAMILY_NAME><FILE_SET_INDEX>%d</FILE_SET_INDEX></FILE_SET>",
                 of->set_total, fam, fam, of->set_index);
        char *a = strstr(x, "<FILE_SET>"), *b = a ? strstr(a, "</FILE_SET>") : NULL;
        size_t pre, cut;
        if (a && b) { pre = (size_t)(a - x); cut = (size_t)(b + 11 - a); }
        else { char *e = strstr(x, "</BWFXML>"); pre = e ? (size_t)(e - x) : strlen(x); cut = 0; }
        size_t len = strlen(x), nl = len - cut + strlen(fs);
        char *y = malloc(nl + 1);
        if (!y) { free(x); return NULL; }
        memcpy(y, x, pre); memcpy(y + pre, fs, strlen(fs)); memcpy(y + pre + strlen(fs), x + pre + cut, len - pre - cut); y[nl] = 0;
        free(x); x = y;
    }
    return x;
}

/* bext: keep the source's lines, rewrite dTRK lines, add a coding-history line. */
static uint8_t *make_bext(const uint8_t *src, size_t srclen, const outfmt *of, size_t *outlen,
                          const char *desc_extra, uint64_t tref, const char *orig) {
    char hist_src[4096] = "";
    if (src && srclen > 602) { size_t l = srclen - 602; if (l > sizeof hist_src - 1) l = sizeof hist_src - 1; memcpy(hist_src, src + 602, l); hist_src[l] = 0; }
    char add[256];
    snprintf(add, sizeof add, "A=%s,F=%u,W=%d,M=%d,T=Card Pull conform\r\n", of->fmt_tag == 3 ? "FLOAT" : "PCM", of->rate, of->bits, of->nch);
    size_t hl = strlen(hist_src) + strlen(add);
    size_t n = 602 + hl; n += n & 1;
    uint8_t *b = calloc(1, n + 2); if (!b) return NULL;
    if (src && srclen >= 602) memcpy(b, src, 602);
    /* description */
    char desc[257] = "", *d = desc;
    if (src) {
        char tmp[257]; memcpy(tmp, src, 256); tmp[256] = 0;
        for (char *line = strtok(tmp, "\n"); line; line = strtok(NULL, "\n")) {
            if (!strncmp(line, "dTRK", 4) || !*line || *line == '\r') continue;
            d += snprintf(d, (size_t)(desc + sizeof desc - d), "%s\n", line);
        }
    }
    if (desc_extra) d += snprintf(d, (size_t)(desc + sizeof desc - d), "%s", desc_extra);
    for (int i = 0; i < of->nch && d < desc + 220; i++)
        if (of->names[i][0]) {
            char line[128]; int l = snprintf(line, sizeof line, "dTRK%d=%s\r\n", i + 1, of->names[i]);
            if (d + l < desc + 256) { memcpy(d, line, (size_t)l); d += l; *d = 0; }
        }
    memset(b, 0, 256); memcpy(b, desc, strlen(desc));
    if (!src) {
        snprintf((char *)b + 256, 32, "%s", orig ? orig : "Card Pull");
        put32(b + 338, (uint32_t)tref); put32(b + 342, (uint32_t)(tref >> 32));
        put16(b + 346, 1);
    }
    memcpy(b + 602, hist_src, strlen(hist_src));
    memcpy(b + 602 + strlen(hist_src), add, strlen(add));
    *outlen = n;
    return b;
}

static int write_header(FILE *f, const outfmt *of, const wavin *src, const char *tape, const char *speed_xml,
                        const char *desc_extra, uint64_t tref) {
    size_t blen = 0;
    uint8_t *bext = make_bext(src ? src->bext : NULL, src ? src->bext_len : 0, of, &blen, desc_extra, tref, "Card Pull");
    char *ixml = make_ixml(src ? src->ixml : NULL, of, tape, speed_xml, tref);
    if (!bext || !ixml) { free(bext); free(ixml); return -1; }
    size_t xl = strlen(ixml);
    int bps = of->bits / 8;
    uint64_t data = of->frames * (uint64_t)of->nch * (uint64_t)bps;
    /* other chunks from the source (zfil, JUNK, ...) */
    uint64_t extra = 0;
    if (src) for (int i = 0; i < src->nck; i++) {
        const char *id = src->ck[i].id;
        if (!strcmp(id, "data") || !strcmp(id, "ds64") || !strcmp(id, "fmt ") || !strcmp(id, "bext") || !strcmp(id, "iXML")) continue;
        extra += 8 + src->ck[i].size + (src->ck[i].size & 1);
    }
    uint64_t body = 4 + (8 + blen) + (8 + 16) + extra + (8 + xl + (xl & 1)) + 8 + data;
    int rf64 = body + 36 > 0xffffffffull;
    int ok = 0;
    uint8_t h[64];
    if (rf64) {
        memcpy(h, "RF64", 4); put32(h + 4, 0xffffffffu); memcpy(h + 8, "WAVE", 4);
        memcpy(h + 12, "ds64", 4); put32(h + 16, 28);
        put64(h + 20, body + 36); put64(h + 28, data); put64(h + 36, of->frames); put32(h + 44, 0);
        ok |= wr(f, h, 48);
    } else {
        memcpy(h, "RIFF", 4); put32(h + 4, (uint32_t)body); memcpy(h + 8, "WAVE", 4);
        ok |= wr(f, h, 12);
    }
    ok |= wr_chunk_hdr(f, "bext", (uint32_t)blen) | wr(f, bext, blen);
    uint8_t fm[16];
    put16(fm, (uint32_t)of->fmt_tag); put16(fm + 2, (uint32_t)of->nch); put32(fm + 4, of->rate);
    put32(fm + 8, of->rate * (uint32_t)(of->nch * bps)); put16(fm + 12, (uint32_t)(of->nch * bps)); put16(fm + 14, (uint32_t)of->bits);
    ok |= wr_chunk_hdr(f, "fmt ", 16) | wr(f, fm, 16);
    if (src) for (int i = 0; i < src->nck && !ok; i++) {
        const chunk *c = &src->ck[i];
        if (!strcmp(c->id, "data") || !strcmp(c->id, "ds64") || !strcmp(c->id, "fmt ") || !strcmp(c->id, "bext") || !strcmp(c->id, "iXML")) continue;
        uint8_t *buf = malloc(c->size + 1);
        if (!buf) { ok = -1; break; }
        if (cp_fseek(src->f, c->off, SEEK_SET) || fread(buf, 1, c->size, src->f) != c->size) memset(buf, 0, c->size);
        buf[c->size] = 0;
        ok |= wr_chunk_hdr(f, c->id, (uint32_t)c->size) | wr(f, buf, c->size + (c->size & 1));
        free(buf);
    }
    ok |= wr_chunk_hdr(f, "iXML", (uint32_t)xl);
    ok |= wr(f, ixml, xl);
    if (xl & 1) ok |= wr(f, " ", 1);
    ok |= wr_chunk_hdr(f, "data", rf64 ? 0xffffffffu : (uint32_t)data);
    free(bext); free(ixml);
    return ok;
}

static void pack(uint8_t *dst, const float *src, size_t n, int bits, int tag) {
    int bps = bits / 8;
    for (size_t i = 0; i < n; i++, dst += bps) {
        float v = src[i];
        if (tag == 3) { float f = v / 2147483648.0f; memcpy(dst, &f, 4); continue; }
        double x = v; if (x > 2147483647.0) x = 2147483647.0; if (x < -2147483648.0) x = -2147483648.0;
        int32_t s = (int32_t)lrint(x);
        if (bits == 16) { int32_t q = s >> 16; if ((s & 0xffff) >= 0x8000 && q < 32767) q++; put16(dst, (uint32_t)q); }
        else if (bits == 24) { int32_t q = s >> 8; if ((s & 0xff) >= 0x80 && q < 8388607) q++; dst[0] = (uint8_t)q; dst[1] = (uint8_t)(q >> 8); dst[2] = (uint8_t)(q >> 16); }
        else put32(dst, (uint32_t)s);
    }
}

/* ============================================================ driver */

typedef struct {
    cp_card *card;
    char     unit[40];
    const cp_take **takes; int ntakes;
} txcard;

typedef struct {               /* one transmitter take placed on the output timeline */
    const cp_take *t; txcard *tc;
    int64_t k0, k1;            /* output frames it covers */
    double  a, b;              /* take position = a + b * k */
    lagfit  fit;
    double  gain;
    txsrc   src;
} piece;

/* day < 0: match on time of day only. */
static int find_pieces(txcard *tc, int day, double start_s, uint32_t rate, uint64_t frames, piece *out, int max) {
    int n = 0;
    for (int i = 0; i < tc->ntakes && n < max; i++) {
        const cp_take *t = tc->takes[i];
        double ts = cp__trx_start_seconds(t), tr = t->sample_rate ? t->sample_rate : 32000.0;
        int tday = ub_day(t->userbits);
        double d;
        if (day >= 0 && tday >= 0) d = (start_s + 86400.0 * day) - (ts + 86400.0 * tday);
        else { d = start_s - ts; if (d < -43200) d += 86400; else if (d > 43200) d -= 86400; }
        double a = d * tr, b = tr / rate;
        double k0 = ceil(-a / b), k1 = floor(((double)t->samples - a) / b);
        if (k0 < 0) k0 = 0;
        if (k1 > (double)frames) k1 = (double)frames;
        if (k1 - k0 < rate * 0.05) continue;
        piece *p = &out[n++]; memset(p, 0, sizeof *p);
        p->t = t; p->tc = tc; p->k0 = (int64_t)k0; p->k1 = (int64_t)k1; p->a = a; p->b = b; p->gain = 1;
        p->src.card = tc->card; p->src.t = t;
    }
    return n;
}

/* ------------------------------------------------ other recorders' poly WAVs */

static int recorder_day(const wavin *w, const char *rel);

typedef struct {               /* one WAV of another recorder, as scanned */
    char     path[1800];
    int      src;              /* index into o->other_dirs */
    uint32_t rate, ubdate;     /* ubdate: user bits >> 8 (MMDDYY), 0 if none */
    uint64_t frames, tref;
    int      day, ch;
} ofile;

typedef struct { ofile *f; int n, cap; } olist;

typedef struct {               /* one of them placed on a recorder file's timeline */
    const ofile *of;
    int64_t k0, k1;            /* output frames it covers */
    double  a, b;              /* its frame = a + b * k */
    int     dest[MAX_CH];      /* output channel per track (-1 none) */
    wavin   w;
    float  *buf; size_t cap;
    uint8_t *scr; size_t scap;
} opiece;

static void opiece_close(opiece *p) { if (p->w.f) wav_close(&p->w); free(p->buf); free(p->scr); p->buf = NULL; p->scr = NULL; }

static void other_label(const cp_conform_options *o, int src, char *out, size_t n) {
    if (o->other_labels && o->other_labels[src] && o->other_labels[src][0]) { snprintf(out, n, "%s", o->other_labels[src]); return; }
    char d[1400]; snprintf(d, sizeof d, "%s", o->other_dirs[src]);
    size_t l = strlen(d); while (l > 1 && (d[l - 1] == '/' || d[l - 1] == '\\')) d[--l] = 0;
    const char *b = strrchr(d, '/'), *b2 = strrchr(d, '\\'); if (b2 > b) b = b2;
    snprintf(out, n, "%s", b ? b + 1 : d);
    l = strlen(out); if (l > 4 && !strcasecmp(out + l - 4, ".wav")) out[l - 4] = 0;
}

static void scan_others(const cp_conform_options *o, olist *L) {
    uint32_t want = (o->only_date && o->only_date[0]) ? (uint32_t)strtoul(o->only_date, NULL, 16) : 0;
    for (int s = 0; s < o->nother; s++) {
        const char *dir = o->other_dirs[s]; if (!dir || !dir[0]) continue;
        csvrow *rows = NULL; int n = 0, cap = 0;
        cp_stat_t st;
        int single = !cp_stat(dir, &st) && S_ISREG(st.st_mode);
        if (single) { if (add_row(&rows, &n, &cap, "")) n = 0; }
        else scan_dir(dir, "", 0, o->out_dir, &rows, &n, &cap);
        int used = 0;
        for (int i = 0; i < n; i++) {
            char path[1800];
            if (single) snprintf(path, sizeof path, "%s", dir); else snprintf(path, sizeof path, "%s/%s", dir, rows[i].file);
            wavin w; char e2[512];
            if (wav_open_e(&w, path, o, e2, sizeof e2)) { logf_(o, "Other recorder: skipped %s (%s)", path, e2); continue; }
            uint32_t ubd = w.has_ub ? (w.ub >> 8) : 0;
            if (want && ubd && ubd != want) { wav_close(&w); continue; }
            if (L->n == L->cap) { int c = L->cap ? L->cap * 2 : 64; ofile *q = realloc(L->f, (size_t)c * sizeof *q); if (!q) { wav_close(&w); break; } L->f = q; L->cap = c; }
            ofile *f = &L->f[L->n++]; memset(f, 0, sizeof *f);
            snprintf(f->path, sizeof f->path, "%s", path);
            f->src = s; f->rate = w.rate; f->ubdate = ubd; f->frames = w.frames; f->tref = w.tref; f->ch = w.ch;
            f->day = recorder_day(&w, single ? "" : rows[i].file);
            used++;
            wav_close(&w);
        }
        char lab[200]; other_label(o, s, lab, sizeof lab);
        logf_(o, "Other recorder %s: %d WAV file(s)", lab, used);
        free(rows);
    }
}

/* The other recorders' files that overlap [start_s, +frames) of a recorder file. */
static int find_others(const olist *L, const char *rec_path, int day, uint64_t tref, uint32_t rate, uint64_t frames, opiece *out, int max) {
    int n = 0;
    for (int i = 0; i < L->n && n < max; i++) {
        const ofile *f = &L->f[i];
        if (cp__same_file(f->path, rec_path)) continue;
        double b = (double)f->rate / rate, a;
        double dd = 0;
        if (day >= 0 && f->day >= 0) dd = 86400.0 * (day - f->day);
        if (f->rate == rate) {                    /* same rate: whole frames, from the time references */
            int64_t d = (int64_t)tref - (int64_t)f->tref + (int64_t)llround(dd * rate);
            if (day < 0 || f->day < 0) { int64_t half = (int64_t)rate * 43200; if (d < -half) d += 2 * half; else if (d > half) d -= 2 * half; }
            a = (double)d;
        } else {
            double d = (double)tref / rate - (double)f->tref / f->rate + dd;
            if (day < 0 || f->day < 0) { if (d < -43200) d += 86400; else if (d > 43200) d -= 86400; }
            a = d * f->rate;
        }
        double k0 = ceil(-a / b), k1 = floor(((double)f->frames - a) / b);
        if (k0 < 0) k0 = 0;
        if (k1 > (double)frames) k1 = (double)frames;
        if (k1 - k0 < rate * 0.05) continue;
        opiece *p = &out[n++]; memset(p, 0, sizeof *p);
        p->of = f; p->k0 = (int64_t)k0; p->k1 = (int64_t)k1; p->a = a; p->b = b;
        for (int c = 0; c < MAX_CH; c++) p->dest[c] = -1;
    }
    return n;
}

/* Frames [start, start+n) of all channels, zeros outside the file. */
static int wav_read_any(wavin *w, int64_t start, size_t n, float *out, uint8_t *scr) {
    size_t lead = 0;
    if (start < 0) {
        lead = (size_t)(-start) < n ? (size_t)(-start) : n;
        memset(out, 0, lead * (size_t)w->ch * sizeof(float));
        start = 0;
    }
    if (lead == n) return 0;
    return wav_read(w, (uint64_t)start, n - lead, out + lead * (size_t)w->ch, scr) < 0 ? -1 : 0;
}

/* Mix output frames [k, k+n) of an other-recorder piece into ob. */
static int opiece_render(opiece *p, uint64_t k, int n, float *ob, int nch) {
    int64_t lo = (int64_t)k > p->k0 ? (int64_t)k : p->k0, hi = (int64_t)k + n < p->k1 ? (int64_t)k + n : p->k1;
    if (hi <= lo) return 0;
    if (!p->w.f) { char e2[512]; if (wav_open_e(&p->w, p->of->path, NULL, e2, sizeof e2)) return -1; }
    const int ch = p->w.ch;
    int exact = p->b == 1.0 && p->a == floor(p->a);
    int64_t r0, len;
    if (exact) { r0 = (int64_t)p->a + lo; len = hi - lo; }
    else {
        double q0 = p->a + p->b * (double)lo, q1 = p->a + p->b * (double)(hi - 1);
        r0 = (int64_t)floor(q0) - KZ + 1; len = (int64_t)floor(q1) + KZ + 1 - r0;
    }
    size_t need = (size_t)len * (size_t)ch;
    if (need > p->cap) { float *nb = realloc(p->buf, need * sizeof(float)); if (!nb) return -1; p->buf = nb; p->cap = need; }
    if (need * 4 > p->scap) { uint8_t *ns = realloc(p->scr, need * 4); if (!ns) return -1; p->scr = ns; p->scap = need * 4; }
    if (wav_read_any(&p->w, r0, (size_t)len, p->buf, p->scr)) return -1;
    for (int c = 0; c < ch; c++) {
        int d = p->dest[c]; if (d < 0) continue;
        float *o = ob + (size_t)(lo - (int64_t)k) * nch + d;
        if (exact) {
            const float *x = p->buf + c;
            for (int64_t i = lo; i < hi; i++, o += nch, x += ch) *o = *x;
        } else {
            for (int64_t i = lo; i < hi; i++, o += nch) {
                double q = p->a + p->b * (double)i, fl = floor(q);
                double fr = (q - fl) * KP; int ph = (int)fr; float al = (float)(fr - ph);
                const float *k0 = g_kern + ph * 2 * KZ, *k1 = k0 + 2 * KZ;
                const float *x = p->buf + ((int64_t)fl - KZ + 1 - r0) * ch + c;
                float acc = 0;
                for (int j = 0; j < 2 * KZ; j++) acc += x[(size_t)j * ch] * (k0[j] + al * (k1[j] - k0[j]));
                *o = acc;
            }
        }
    }
    return 0;
}

static void fps_speed_xml(char *x, size_t n, int fps) {
    static const char *R[7] = { "24000/1001", "24/1", "25/1", "30000/1001", "30000/1001", "30/1", "30/1" };
    if (fps < 0 || fps > 6) { x[0] = 0; return; }
    snprintf(x, n, "<SPEED>\r<TIMECODE_RATE>%s</TIMECODE_RATE>\r<TIMECODE_FLAG>%s</TIMECODE_FLAG>\r</SPEED>\r", R[fps], ((fps | 2) == 6) ? "DF" : "NDF");
}

#define BLK 16384

/* Render one output file. rec may be NULL (merge). */
/* The file(s) one output goes to: one poly file, or one mono file per track. */
typedef struct { int n, mono; FILE *f[MAX_CH]; char name[MAX_CH][620], path[MAX_CH][1800]; } outset;

/* Output file name of track k (0-based) of the output called `name` ("X.WAV" -> "X_3.WAV"). */
static void mono_name(char *dst, size_t n, const char *name, int k) {
    char b[600]; snprintf(b, sizeof b, "%s", name);
    char *d = strrchr(b, '.'); const char *ext = ".WAV";
    if (d) { ext = name + (d - b); *d = 0; }
    snprintf(dst, n, "%s_%d%s", b, k + 1, ext);
}

static void outset_close(outset *os, int ok) {
    for (int i = 0; i < os->n; i++) if (os->f[i]) { if (fclose(os->f[i])) ok = 0; os->f[i] = NULL; }
    if (!ok) for (int i = 0; i < os->n; i++) remove(os->path[i]);
}

/* Create the file(s) of an output and write their headers. Returns 0, or -1 (err filled,
   nothing left on disk). */
static int outset_open(outset *os, const char *dir, const char *name, int mono, const outfmt *of, const wavin *src,
                       const char *tape, const char *speed, const char *desc, uint64_t tref, char *err, size_t errlen) {
    memset(os, 0, sizeof *os);
    os->mono = mono && of->nch > 0;
    os->n = os->mono ? of->nch : 1;
    char fam[200]; snprintf(fam, sizeof fam, "%s", name);
    { char *d = strrchr(fam, '.'); if (d) *d = 0; }
    size_t fl = strlen(fam); snprintf(fam + fl, sizeof fam - fl, "_%llX_%d", (unsigned long long)tref, of->nch);
    for (int i = 0; i < os->n; i++) {
        if (os->mono) mono_name(os->name[i], sizeof os->name[i], name, i); else snprintf(os->name[i], sizeof os->name[i], "%s", name);
        snprintf(os->path[i], sizeof os->path[i], "%s/%s", dir, os->name[i]);
        os->f[i] = fopen(os->path[i], "wb");
        if (!os->f[i]) { seterr(err, errlen, "can't create %s", os->path[i]); outset_close(os, 0); return -1; }
        int rc;
        if (os->mono) {
            outfmt one = *of; one.nch = 1; snprintf(one.names[0], sizeof one.names[0], "%s", of->names[i]);
            one.set_total = of->nch; one.set_index = i + 1; snprintf(one.family, sizeof one.family, "%s", fam);
            rc = write_header(os->f[i], &one, src, tape, speed, desc, tref);
        } else rc = write_header(os->f[i], of, src, tape, speed, desc, tref);
        if (rc) { seterr(err, errlen, "write failed (disk full?)%s", NULL); outset_close(os, 0); return -1; }
    }
    return 0;
}

/* "a.WAV;b.WAV;..." */
static void outset_list(const outset *os, char *dst, size_t n) {
    size_t l = 0; dst[0] = 0;
    for (int i = 0; i < os->n && l < n; i++) l += (size_t)snprintf(dst + l, n - l, "%s%s", i ? ";" : "", os->name[i]);
}

static int render(outset *os, const outfmt *of, wavin *rec, int rec_ch_map[], piece *pcs, int npcs, int nrec_out,
                  int replace_ch[], opiece *ops, int nops, cp_progress_fn progress, void *ctx, uint64_t *done, uint64_t total) {
    int nch = of->nch;
    float *rb = rec ? malloc(sizeof(float) * BLK * (size_t)rec->ch) : NULL;
    uint8_t *scr = rec ? malloc((size_t)BLK * (size_t)rec->ch * 4) : NULL;
    float *ob = malloc(sizeof(float) * BLK * (size_t)nch), *tb = malloc(sizeof(float) * BLK);
    uint8_t *pk = malloc((size_t)BLK * (size_t)nch * 4);
    int rc = 0;
    if ((rec && (!rb || !scr)) || !ob || !tb || !pk) { rc = -1; goto out; }
    for (uint64_t k = 0; k < of->frames; k += BLK) {
        int n = (int)(of->frames - k < BLK ? of->frames - k : BLK);
        memset(ob, 0, sizeof(float) * (size_t)n * (size_t)nch);
        if (rec) {
            if (wav_read(rec, k, (size_t)n, rb, scr) < 0) { rc = -1; goto out; }
            for (int i = 0; i < n; i++) for (int c = 0; c < nrec_out; c++) ob[(size_t)i * nch + c] = rb[(size_t)i * rec->ch + rec_ch_map[c]];
        }
        for (int pi = 0; pi < npcs; pi++) {
            piece *p = &pcs[pi];
            int64_t a = (int64_t)k > p->k0 ? (int64_t)k : p->k0, b = (int64_t)k + n < p->k1 ? (int64_t)k + n : p->k1;
            if (b <= a) continue;
            double lag0 = p->fit.c0, lag1 = p->fit.c1;
            double pos = p->a + p->b * (double)a - p->b * (lag0 + lag1 * (double)a);
            double step = p->b * (1.0 - lag1);
            if (txsrc_render(&p->src, pos, step, (int)(b - a), tb)) { rc = -1; goto out; }
            int ch = replace_ch[pi];
            for (int64_t i = a; i < b; i++) ob[(size_t)(i - (int64_t)k) * nch + ch] = (float)(tb[i - a] * p->gain);
        }
        for (int q = 0; q < nops; q++) if (opiece_render(&ops[q], k, n, ob, nch)) { rc = -1; goto out; }
        if (os->mono) {
            for (int c = 0; c < nch; c++) {
                for (int i = 0; i < n; i++) tb[i] = ob[(size_t)i * nch + c];
                pack(pk, tb, (size_t)n, of->bits, of->fmt_tag);
                if (wr(os->f[c], pk, (size_t)n * (size_t)(of->bits / 8))) { rc = -1; goto out; }
            }
        } else {
            pack(pk, ob, (size_t)n * (size_t)nch, of->bits, of->fmt_tag);
            if (wr(os->f[0], pk, (size_t)n * (size_t)nch * (size_t)(of->bits / 8))) { rc = -1; goto out; }
        }
        *done += (uint64_t)n;
        if (progress && progress(ctx, *done, total, "conform")) { rc = -2; goto out; }
    }
    for (int i = 0; i < os->n; i++)
        if ((of->frames * (uint64_t)(os->mono ? 1 : nch) * (uint64_t)(of->bits / 8)) & 1) rc |= wr(os->f[i], "", 1);
out:
    free(rb); free(scr); free(ob); free(tb); free(pk);
    return rc;
}

static void dirname_of(char *dst, size_t n, const char *path) {
    snprintf(dst, n, "%s", path);
    char *s = strrchr(dst, '/'); if (s) *s = 0; else snprintf(dst, n, ".");
}

static void stem(char *dst, size_t n, const char *name) {
    snprintf(dst, n, "%s", name);
    char *d = strrchr(dst, '.'); if (d) *d = 0;
}

/* Latency model of one transmitter take: lag (recorder samples) = d0 + d1 * take position. */
typedef struct {
    txcard *tc; int slot;
    double *x, *y; int n, cap;
    int ok; double d0, d1;
} takemodel;

static takemodel *model_for(takemodel **ms, int *nm, int *cap, txcard *tc, int slot) {
    for (int i = 0; i < *nm; i++) if ((*ms)[i].tc == tc && (*ms)[i].slot == slot) return &(*ms)[i];
    if (*nm == *cap) { int nc = *cap ? *cap * 2 : 16; takemodel *n = realloc(*ms, sizeof **ms * (size_t)nc); if (!n) return NULL; *ms = n; *cap = nc; }
    takemodel *m = &(*ms)[(*nm)++]; memset(m, 0, sizeof *m); m->tc = tc; m->slot = slot;
    return m;
}

static void model_add(takemodel *m, double x, double y) {
    if (m->n == m->cap) {
        int nc = m->cap ? m->cap * 2 : 64;
        double *nx = realloc(m->x, sizeof(double) * (size_t)nc); if (!nx) return; m->x = nx;
        double *ny = realloc(m->y, sizeof(double) * (size_t)nc); if (!ny) return; m->y = ny;
        m->cap = nc;
    }
    m->x[m->n] = x; m->y[m->n] = y; m->n++;
}

static void model_fit(takemodel *m, double take_rate) {
    if (m->n == 0) return;
    double *t = malloc(sizeof(double) * (size_t)m->n); if (!t) return;
    memcpy(t, m->y, sizeof(double) * (size_t)m->n);
    qsort(t, (size_t)m->n, sizeof *t, cmp_d);
    double d0 = t[m->n / 2], d1 = 0;
    free(t);
    for (int pass = 0; pass < 3; pass++) {
        double lim = pass == 0 ? 40 : 3;
        double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0, xmin = 1e300, xmax = -1e300;
        for (int i = 0; i < m->n; i++) {
            if (fabs(m->y[i] - (d0 + d1 * m->x[i])) > lim) continue;
            sw++; sx += m->x[i]; sy += m->y[i]; sxx += m->x[i] * m->x[i]; sxy += m->x[i] * m->y[i];
            if (m->x[i] < xmin) xmin = m->x[i];
            if (m->x[i] > xmax) xmax = m->x[i];
        }
        if (sw == 0) return;
        double den = sw * sxx - sx * sx;
        if (sw >= 3 && den > 0 && xmax - xmin >= 60.0 * take_rate) { d1 = (sw * sxy - sx * sy) / den; d0 = (sy - d1 * sx) / sw; }
        else { d1 = 0; d0 = sy / sw; }
    }
    m->ok = 1; m->d0 = d0; m->d1 = d1;
}

typedef struct { txcard *tc; int slot, track; double corr, gain; int ok, phat; } pres;

/* Files written in this run, for the sound report. */
typedef struct { char (*name)[600]; int *id; int n, cap; } outlist;
static void outlist_add(outlist *l, const char *name, int id) {
    if (!l) return;
    if (l->n == l->cap) {
        int c = l->cap ? l->cap * 2 : 32;
        char (*nn)[600] = realloc(l->name, sizeof *nn * (size_t)c); if (!nn) return; l->name = nn;
        int *ni = realloc(l->id, sizeof *ni * (size_t)c); if (!ni) return; l->id = ni;
        l->cap = c;
    }
    snprintf(l->name[l->n], sizeof l->name[0], "%s", name); l->id[l->n] = id; l->n++;
}

/* File number of a recorder file: the digits at the end of its name ("…RELIANT003" → 3), or 0. */
static int trailing_number(const char *stemname) {
    size_t l = strlen(stemname), i = l;
    while (i > 0 && isdigit((unsigned char)stemname[i - 1])) i--;
    return (i < l && l - i <= 6) ? atoi(stemname + i) : 0;
}

static int recorder_day(const wavin *w, const char *rel) {
    int d = w->has_ub ? ub_day(w->ub) : -1;
    return d >= 0 ? d : folder_day(rel);
}

/* Pass 1 (measuring) runs on several threads, a recorder file each at a time; each thread reads
   the transmitter cards through its own copy of them. */
typedef struct { int card, slot; double a, b; int nw; meas w[64]; } pwin;   /* one piece's windows */
typedef struct {
    txcard *cards; int ncards; const cp_conform_options *o; csvrow *rows; int nr; const char *rdir;
    pres (*res)[MAX_TX * 4]; int *nres; pwin **pw; int *npw;
    int next, stop, oom; uint64_t total, done;      /* stop: 1 out of memory, 2 cancelled */
    cp_progress_fn progress; void *ctx; cp_mutex lock;
} m1job;

static void *measure_worker(void *arg) {
    m1job *J = arg;
    const cp_conform_options *o = J->o;
    txcard wc[MAX_TX];
    int ok = 1;
    for (int c = 0; c < J->ncards; c++) { wc[c] = J->cards[c]; wc[c].card = cp_card_dup(J->cards[c].card); if (!wc[c].card) ok = 0; }
    if (!ok) { cp_mutex_lock(&J->lock); J->oom = 1; J->stop = 1; cp_mutex_unlock(&J->lock); goto out; }
    for (;;) {
        cp_mutex_lock(&J->lock);
        int i = J->stop ? J->nr : J->next++;
        cp_mutex_unlock(&J->lock);
        if (i >= J->nr) break;
        if (o->only_file && o->only_file[0] && strcmp(o->only_file, J->rows[i].file)) continue;
        char path[1800]; snprintf(path, sizeof path, "%s/%s", J->rdir, J->rows[i].file);
        wavin w; char e2[512];
        if (wav_open_e(&w, path, o, e2, sizeof e2)) continue;
        piece pcs[MAX_TX * 4]; int np = 0;
        for (int c = 0; c < J->ncards; c++) np += find_pieces(&wc[c], recorder_day(&w, J->rows[i].file), (double)w.tref / w.rate, w.rate, w.frames, pcs + np, MAX_TX * 4 - np);
        pwin *pw = calloc((size_t)(np > 0 ? np : 1), sizeof *pw);
        int bad = !pw;
        for (int pi = 0; pi < np; pi++) {
            piece *p = &pcs[pi];
            const int cidx = (int)(p->tc - wc);
            pres *r = &J->res[i][J->nres[i]++];          /* only this thread touches file i */
            r->tc = &J->cards[cidx]; r->slot = p->t->slot; r->track = -1;
            if (o->auto_align && pw) {
                posmap m = { p->a, p->b }; lagfit ft; int nw = 0;
                if (measure(&w, &p->src, m, (uint64_t)p->k0, (uint64_t)p->k1, o, &ft, pw[pi].w, &nw) < 0) bad = 1;
                if (ft.ok) { r->ok = 1; r->track = ft.track; r->corr = ft.corr; r->gain = ft.gain; r->phat = ft.phat; }
                pw[pi].card = cidx; pw[pi].slot = p->t->slot; pw[pi].a = p->a; pw[pi].b = p->b; pw[pi].nw = nw;
            }
            txsrc_close(&p->src);
        }
        J->pw[i] = pw; J->npw[i] = pw ? np : 0;
        cp_mutex_lock(&J->lock);
        J->done += w.frames;
        if (bad) { J->oom = 1; J->stop = 1; }
        if (J->progress && J->progress(J->ctx, J->done, J->total ? J->total : 1, "measuring")) J->stop = 2;
        cp_mutex_unlock(&J->lock);
        wav_close(&w);
    }
out:
    for (int c = 0; c < J->ncards; c++) if (wc[c].card && wc[c].card != J->cards[c].card) cp_card_close(wc[c].card);
    return NULL;
}

/* Output track name not used yet: name, else "name 2", "name 3"... */
static void unique_name(outfmt *of, int ch, const char *name, const char *label) {
    char t[80]; snprintf(t, sizeof t, "%s", name);
    for (int k = 1; k < 100; k++) {
        int clash = 0;
        for (int c = 0; c < of->nch && !clash; c++) if (c != ch && !strcasecmp(of->names[c], t)) clash = 1;
        if (!clash) break;
        if (k == 1) snprintf(t, sizeof t, "%.38s %.38s", name, label);       /* "Boom Cantar" */
        else snprintf(t, sizeof t, "%.38s %.30s %d", name, label, k);
    }
    snprintf(of->names[ch], sizeof of->names[ch], "%s", t);
}

static int conform_recorder(txcard *cards, int ncards, const olist *others, const cp_conform_options *o, FILE *rep, outlist *ol,
                            cp_progress_fn progress, void *ctx, char *err, size_t errlen) {
    csvrow *rows = NULL;
    char rdir[1200];
    if (o->recorder_dir && o->recorder_dir[0]) snprintf(rdir, sizeof rdir, "%s", o->recorder_dir);
    else dirname_of(rdir, sizeof rdir, o->report_csv);
    int from_folder = !o->report_csv || !o->report_csv[0];
    int nr = from_folder ? scan_wavs(rdir, o->out_dir, &rows, err, errlen) : read_report(o->report_csv, &rows, err, errlen);
    if (!from_folder) {
        /* A report Card Pull can't use (another recorder's layout, or its files renamed or moved
           away): conform every WAV in the report's folder instead of writing nothing. */
        int found = 0;
        for (int i = 0; i < nr && !found; i++) {
            char path[1800]; snprintf(path, sizeof path, "%s/%s", rdir, rows[i].file);
            cp_stat_t st; if (!cp_stat(path, &st)) found = 1;
        }
        if (!found) {
            const char *base = strrchr(o->report_csv, '/'); base = base ? base + 1 : o->report_csv;
            logf_(o, nr < 0 ? "%s isn't a sound report Card Pull can read; conforming every WAV in its folder"
                            : "%s lists no WAV files in its folder; conforming every WAV in its folder", base);
            free(rows); rows = NULL;
            nr = scan_wavs(rdir, o->out_dir, &rows, err, errlen);
            if (nr >= 0) { from_folder = 1; logf_(o, "%d WAV file(s) in %s", nr, rdir); }
        }
    } else if (nr >= 0) logf_(o, "%d WAV file(s) in %s", nr, rdir);
    if (nr < 0) return -1;
    if (mkdir_p(o->out_dir)) { free(rows); seterr(err, errlen, "can't create %s", o->out_dir); return -1; }

    pres (*res)[MAX_TX * 4] = calloc((size_t)nr + 1, sizeof *res);
    int *nres = calloc((size_t)nr + 1, sizeof *nres);
    takemodel *models = NULL; int nmod = 0, capmod = 0;
    int files = 0, rcall = 0;
    uint64_t total = 0, done = 0;
    const int passes = ncards > 0 ? 2 : 1;          /* nothing to measure without transmitters */
    opiece *ops = calloc(64, sizeof *ops);
    outset *os = calloc(1, sizeof *os);
    if (!res || !nres || !ops || !os) { seterr(err, errlen, "out of memory%s", NULL); rcall = -1; goto end; }

    /* Pass 1: measure every recorder file against the transmitter takes it overlaps, several
       files at once. */
    for (int i = 0; i < nr; i++) {
        if (o->only_file && o->only_file[0] && strcmp(o->only_file, rows[i].file)) continue;
        char path[1800]; snprintf(path, sizeof path, "%s/%s", rdir, rows[i].file);
        wavin w; char e2[512];
        if (wav_open(&w, path, e2, sizeof e2)) continue;
        total += w.frames * (uint64_t)passes;
        wav_close(&w);
    }
    if (ncards > 0) {
        m1job J; memset(&J, 0, sizeof J);
        J.cards = cards; J.ncards = ncards; J.o = o; J.rows = rows; J.nr = nr; J.rdir = rdir;
        J.res = res; J.nres = nres; J.total = total; J.progress = progress; J.ctx = ctx;
        J.pw = calloc((size_t)nr + 1, sizeof *J.pw); J.npw = calloc((size_t)nr + 1, sizeof *J.npw);
        if (!J.pw || !J.npw) { free(J.pw); free(J.npw); seterr(err, errlen, "out of memory%s", NULL); rcall = -1; goto end; }
        cp_mutex_init(&J.lock);
        int threads = cp_ncpu(); if (threads > 8) threads = 8; if (threads > nr) threads = nr; if (threads < 1) threads = 1;
        cp_thread th[8]; int started = 0;
        for (int k = 1; k < threads; k++) { if (cp__thread_start(&th[started], measure_worker, &J) == 0) started++; else break; }
        measure_worker(&J);                                   /* this thread works too */
        for (int k = 0; k < started; k++) cp__thread_join(th[k]);
        cp_mutex_destroy(&J.lock);
        done = J.done;
        /* the take models, from the windows in file order (as before) */
        for (int i = 0; i < nr; i++) {
            for (int k = 0; k < J.npw[i] && o->auto_align; k++) {
                const pwin *pw = &J.pw[i][k];
                takemodel *tm = model_for(&models, &nmod, &capmod, &cards[pw->card], pw->slot);
                for (int q = 0; tm && q < pw->nw; q++) model_add(tm, pw->a + pw->b * pw->w[q].t, pw->w[q].lag);
            }
            free(J.pw[i]);
        }
        free(J.pw); free(J.npw);
        if (J.oom) { seterr(err, errlen, "out of memory%s", NULL); rcall = -1; goto end; }
        if (J.stop == 2) { rcall = -2; goto end; }
    }
    for (int m = 0; m < nmod; m++) model_fit(&models[m], 32000.0);

    /* Pass 2: write. */
    for (int i = 0; i < nr; i++) {
        if (o->only_file && o->only_file[0] && strcmp(o->only_file, rows[i].file)) continue;
        char path[1800]; snprintf(path, sizeof path, "%s/%s", rdir, rows[i].file);
        wavin w; char e2[512];
        if (wav_open_e(&w, path, o, e2, sizeof e2)) {
            logf_(o, "%s: skipped (%s)", rows[i].file, e2);
            fprintf(rep, "\"%s\",,,,,,,,,,\"recorder file not found\",\"%s\"\n", rows[i].file, path);
            continue;
        }
        piece pcs[MAX_TX * 4]; int np = 0;
        for (int c = 0; c < ncards; c++) np += find_pieces(&cards[c], recorder_day(&w, rows[i].file), (double)w.tref / w.rate, w.rate, w.frames, pcs + np, MAX_TX * 4 - np);
        int nop = others ? find_others(others, path, recorder_day(&w, rows[i].file), w.tref, w.rate, w.frames, ops, 64) : 0;
        if (np == 0 && nop == 0) {
            const char *what = ncards && others && others->n ? "transmitter or other recorder" : ncards ? "transmitter" : "other recorder";
            logf_(o, "%s: no %s audio at this date and timecode", rows[i].file, what);
            fprintf(rep, "\"%s\",,,,,,,,,,\"no %s audio at this date and timecode\",\"%s\"\n", rows[i].file, what, path);
            done += w.frames; wav_close(&w); continue;
        }
        for (int pi = 0; pi < np; pi++) {
            piece *p = &pcs[pi]; lagfit *ft = &p->fit;
            memset(ft, 0, sizeof *ft); ft->track = -1;
            takemodel *tm = NULL;
            for (int m = 0; m < nmod; m++) if (models[m].tc == p->tc && models[m].slot == p->t->slot && models[m].ok) tm = &models[m];
            if (tm) { ft->ok = 1; ft->c0 = tm->d0 + tm->d1 * p->a; ft->c1 = tm->d1 * p->b; }
            else { ft->c0 = o->offset_ms * w.rate / 1000.0; ft->c1 = 0; }
            for (int k = 0; k < nres[i]; k++) if (res[i][k].tc == p->tc && res[i][k].slot == p->t->slot && res[i][k].ok) {
                ft->track = res[i][k].track; ft->corr = res[i][k].corr; ft->gain = res[i][k].gain; ft->phat = res[i][k].phat;
            }
            ft->lag_start = ft->c0 + ft->c1 * (double)p->k0; ft->lag_end = ft->c0 + ft->c1 * (double)p->k1;
            if (o->set_unit && o->set_unit[0] && !strcmp(p->tc->unit, o->set_unit)) {
                /* Latency set by hand: shift the measured line (keeping drift) so its middle is there. */
                double want = o->set_latency_ms * w.rate / 1000.0;
                if (ft->ok) ft->c0 += want - 0.5 * (ft->lag_start + ft->lag_end);
                else { ft->ok = 1; ft->c0 = want; ft->c1 = 0; }
                ft->manual = 1;
                ft->lag_start = ft->c0 + ft->c1 * (double)p->k0; ft->lag_end = ft->c0 + ft->c1 * (double)p->k1;
            }
        }
        outfmt of; memset(&of, 0, sizeof of);
        of.bits = w.bits; of.fmt_tag = w.fmt_tag == 3 ? 3 : 1; of.rate = w.rate; of.frames = w.frames;
        int map[MAX_CH], nrec = 0, dest[MAX_TX * 4];
        if (o->mode == CP_CONFORM_ADD_TRACKS || o->mode == CP_CONFORM_REPLACE_TRACK)
            for (int c = 0; c < w.ch; c++) { map[nrec] = c; snprintf(of.names[nrec], sizeof of.names[0], "%s", w.names[c]); nrec++; }
        of.nch = nrec;
        char note[256] = "";
        for (int pi = 0; pi < np; pi++) {
            piece *p = &pcs[pi];
            int prev = -1;
            for (int q = 0; q < pi; q++) if (pcs[q].tc == p->tc && dest[q] >= 0) prev = dest[q];
            if (o->mode == CP_CONFORM_REPLACE_TRACK) {
                int tr = p->fit.track;
                if (o->replace_track && o->replace_track[0] && ncards == 1) {
                    tr = -1;
                    for (int c = 0; c < w.ch; c++) if (!strcasecmp(w.names[c], o->replace_track)) tr = c;
                    if (tr < 0 && isdigit((unsigned char)o->replace_track[0])) tr = atoi(o->replace_track) - 1;
                    if (tr >= w.ch) tr = -1;
                }
                if (tr < 0) { snprintf(note, sizeof note, "no matching recorder track for %s; nothing replaced", p->tc->unit); dest[pi] = -1; continue; }
                dest[pi] = tr;
                if (!strstr(of.names[tr], " TX")) { char t2[80]; snprintf(t2, sizeof t2, "%.70s TX", of.names[tr][0] ? of.names[tr] : p->tc->unit); snprintf(of.names[tr], sizeof of.names[tr], "%s", t2); }
                if (o->match_level && p->fit.track == tr && p->fit.gain > 0.01 && p->fit.gain < 100) p->gain = p->fit.gain;
            } else {
                if (prev >= 0) dest[pi] = prev;
                else if (of.nch < MAX_CH) { dest[pi] = of.nch; snprintf(of.names[of.nch], sizeof of.names[0], "TX %s", p->tc->unit); of.nch++; }
                else dest[pi] = -1;
            }
        }
        int okeep = 0;
        for (int q = 0; q < nop; q++) {          /* other recorders: every track, after the transmitters */
            opiece *p = &ops[q]; char e2[512];
            if (wav_open_e(&p->w, p->of->path, o, e2, sizeof e2)) { logf_(o, "%s: skipped %s (%s)", rows[i].file, p->of->path, e2); continue; }
            char lab[200]; other_label(o, p->of->src, lab, sizeof lab);
            for (int c = 0; c < p->w.ch; c++) {
                for (int r = 0; r < q && p->dest[c] < 0; r++)
                    if (ops[r].of->src == p->of->src && c < ops[r].w.ch) p->dest[c] = ops[r].dest[c];
                if (p->dest[c] < 0 && of.nch < MAX_CH) {
                    char nm[80];
                    if (p->w.names[c][0]) snprintf(nm, sizeof nm, "%s", p->w.names[c]); else snprintf(nm, sizeof nm, "%.60s %d", lab, c + 1);
                    p->dest[c] = of.nch++; unique_name(&of, p->dest[c], nm, lab);
                }
                if (p->dest[c] >= 0) okeep = 1;
            }
            if (p->w.rate != w.rate) logf_(o, "%s: %s is %u Hz; converted to %u Hz", rows[i].file, p->of->path, p->w.rate, w.rate);
        }
        char base[512], name[600], out[1800];
        {   /* file name only; prefix the folder path when two files share a name */
            const char *fn = strrchr(rows[i].file, '/'); fn = fn ? fn + 1 : rows[i].file;
            int dup = 0;
            for (int j = 0; j < nr && !dup; j++) {
                const char *g = strrchr(rows[j].file, '/'); g = g ? g + 1 : rows[j].file;
                if (j != i && !strcasecmp(g, fn)) dup = 1;
            }
            char flat[512]; snprintf(flat, sizeof flat, "%s", dup ? rows[i].file : fn);
            for (char *c = flat; *c; c++) if (*c == '/') *c = '_';
            stem(base, sizeof base, flat);
        }
        snprintf(name, sizeof name, o->mode == CP_CONFORM_TX_ONLY ? "%s_TX.WAV" : "%s.WAV", base);
        snprintf(out, sizeof out, "%s/%s", o->out_dir, name);
        int keep = okeep;
        for (int pi = 0; pi < np; pi++) if (dest[pi] >= 0) keep++;
        int rc = 0, wrote = 0;
        os->n = 0;
        if (keep > 0 && of.nch > 0) {
            if (cp__same_file(out, path)) {
                seterr(err, errlen, "the output folder is the recorder folder; choose another%s", NULL); rc = -1;
            }
            if (!rc) rc = outset_open(os, o->out_dir, name, o->layout == CP_MONO, &of, &w, NULL, NULL, NULL, w.tref, err, errlen);
            if (!rc) {
                piece use[MAX_TX * 4]; int du[MAX_TX * 4], nu = 0;
                for (int pi = 0; pi < np; pi++) if (dest[pi] >= 0) { use[nu] = pcs[pi]; du[nu] = dest[pi]; nu++; }
                rc = render(os, &of, (o->mode == CP_CONFORM_TX_ONLY) ? NULL : &w, map, use, nu, nrec, du, ops, nop, progress, ctx, &done, total);
                for (int q = 0; q < nu; q++) txsrc_close(&use[q].src);
                outset_close(os, rc == 0);
                if (!rc) { files++; for (int q = 0; q < os->n; q++) outlist_add(ol, os->name[q], trailing_number(base)); wrote = 1; }
                for (int pi = 0, q = 0; pi < np; pi++) if (dest[pi] >= 0) pcs[pi].src = use[q++].src;
            }
        } else done += w.frames;
        char setlist[MAX_CH * 640] = "";
        if (wrote) outset_list(os, setlist, sizeof setlist);
        for (int pi = 0; pi < np; pi++) {
            piece *p = &pcs[pi];
            const char *tn = (p->fit.track >= 0 && p->fit.track < w.ch) ? w.names[p->fit.track] : "";
            double ppm = -p->fit.c1 * 1e6;   /* transmitter clock vs recorder */
            char lat[200];
            if (p->fit.ok) snprintf(lat, sizeof lat, "latency %.3f → %.3f ms, transmitter clock %+.2f ppm%s", p->fit.lag_start * 1000.0 / w.rate, p->fit.lag_end * 1000.0 / w.rate, ppm,
                                    p->fit.manual ? " (set in the Sync view)" : p->fit.phat ? " · GCC-PHAT" : " · cross-correlation");
            else snprintf(lat, sizeof lat, "latency not measured, used %.3f ms", o->offset_ms);
            if (tn[0]) logf_(o, "%s ← %s take %d: matches %s, %s", name, p->tc->unit, p->t->slot, tn, lat);
            else logf_(o, "%s ← %s take %d: %s", name, p->tc->unit, p->t->slot, lat);
            fprintf(rep, "\"%s\",\"%s\",\"%s\",%d,\"%s\",%.3f,%.3f,%.3f,%.2f,%.2f,\"%s\",\"%s\",\"%s\",\"%s\"\n", rows[i].file,
                    dest[pi] < 0 ? "" : (os->mono && wrote) ? os->name[dest[pi]] : name, p->tc->unit, p->t->slot,
                    tn, p->fit.corr, p->fit.lag_start * 1000.0 / w.rate, p->fit.lag_end * 1000.0 / w.rate, p->fit.ok ? ppm : 0,
                    p->gain > 0 ? 20 * log10(p->gain) : 0, !p->fit.ok ? "latency not measured" : (dest[pi] < 0 ? note : (p->fit.manual ? "latency set in the Sync view" : tn[0] ? "" : "latency from other files on this take")), path,
                    !p->fit.ok ? "" : p->fit.manual ? "set by hand" : p->fit.phat ? "GCC-PHAT" : "cross-correlation", dest[pi] >= 0 && wrote ? setlist : "");
            txsrc_close(&p->src);
        }
        for (int q = 0; q < nop; q++) {
            opiece *p = &ops[q];
            char lab[200]; other_label(o, p->of->src, lab, sizeof lab);
            const char *fn = strrchr(p->of->path, '/'); fn = fn ? fn + 1 : p->of->path;
            char tracks[600] = ""; size_t tl = 0;
            for (int c = 0; c < p->w.ch && p->w.f; c++) if (p->dest[c] >= 0) {
                int k = snprintf(tracks + tl, sizeof tracks - tl, "%s%s", tl ? ", " : "", of.names[p->dest[c]]);
                if (k < 0 || (size_t)k >= sizeof tracks - tl) break;
                tl += (size_t)k;
            }
            int used = p->w.f && tracks[0] && rc == 0;
            if (used) logf_(o, "%s ← %s %s by timecode (%s)", name, lab, fn, tracks);
            char note[2100];
            snprintf(note, sizeof note, used ? "%s by timecode: %s" : "%s: not added", fn, tracks);
            int d0 = -1; for (int c = 0; c < p->w.ch && d0 < 0 && p->w.f; c++) d0 = p->dest[c];
            fprintf(rep, "\"%s\",\"%s\",\"%s\",,,,,,,,\"%s\",\"%s\",\"timecode\",\"%s\"\n", rows[i].file,
                    !used ? "" : (os->mono && d0 >= 0) ? os->name[d0] : name, lab, note, path, used ? setlist : "");
            opiece_close(p);
        }
        wav_close(&w);
        if (rc == -2) { seterr(err, errlen, "cancelled%s", NULL); rcall = -1; goto end; }
        if (rc) { if (!err[0]) seterr(err, errlen, "write failed (disk full?)%s", NULL); rcall = -1; goto end; }
    }
end:
    if (rcall == -2) { seterr(err, errlen, "cancelled%s", NULL); rcall = -1; }
    for (int m = 0; m < nmod; m++) { free(models[m].x); free(models[m].y); }
    free(models); free(res); free(nres); free(rows); free(ops); free(os);
    return rcall < 0 ? rcall : files;
}

typedef struct { double s, e; } span;
static int cmp_span(const void *a, const void *b) { double x = ((const span *)a)->s, y = ((const span *)b)->s; return x < y ? -1 : x > y; }

static int conform_merge(txcard *cards, int ncards, const cp_conform_options *o, FILE *rep, outlist *ol,
                         cp_progress_fn progress, void *ctx, char *err, size_t errlen) {
    if (mkdir_p(o->out_dir)) { seterr(err, errlen, "can't create %s", o->out_dir); return -1; }
    int n = 0; for (int c = 0; c < ncards; c++) n += cards[c].ntakes;
    span *sp = calloc((size_t)n + 1, sizeof *sp); if (!sp) { seterr(err, errlen, "out of memory%s", NULL); return -1; }
    int k = 0;
    for (int c = 0; c < ncards; c++) for (int i = 0; i < cards[c].ntakes; i++) {
        const cp_take *t = cards[c].takes[i]; int dy = ub_day(t->userbits);
        double s = cp__trx_start_seconds(t) + 86400.0 * (dy < 0 ? 0 : dy);
        sp[k].s = s; sp[k].e = s + (double)t->samples / (t->sample_rate ? t->sample_rate : 32000); k++;
    }
    qsort(sp, (size_t)k, sizeof *sp, cmp_span);
    /* merge overlapping spans into stretches */
    int m = 0;
    for (int i = 0; i < k; i++) {
        if (m && sp[i].s <= sp[m - 1].e) { if (sp[i].e > sp[m - 1].e) sp[m - 1].e = sp[i].e; }
        else sp[m++] = sp[i];
    }
    const uint32_t rate = o->out_rate ? o->out_rate : 48000;
    const int bits = o->bits ? o->bits : 24;
    uint64_t total = 0, done = 0;
    for (int i = 0; i < m; i++) total += (uint64_t)((sp[i].e - sp[i].s) * rate);
    int files = 0;
    if (!cards[0].ntakes) { free(sp); seterr(err, errlen, "no transmitter takes to merge%s", NULL); return -1; }
    const cp_take *t0 = cards[0].takes[0];
    for (int i = 0; i < m; i++) {
        double s = sp[i].s;
        outfmt of; memset(&of, 0, sizeof of);
        of.bits = bits; of.fmt_tag = bits == 32 ? 3 : 1; of.rate = rate; of.frames = (uint64_t)((sp[i].e - s) * rate);
        of.nch = ncards;
        for (int c = 0; c < ncards; c++) snprintf(of.names[c], sizeof of.names[0], "TX %s", cards[c].unit);
        piece pcs[MAX_TX * 8]; int np = 0, dest[MAX_TX * 8];
        const cp_take *first = NULL;
        for (int c = 0; c < ncards; c++) {
            int day = (int)floor(s / 86400.0);
            int got = find_pieces(&cards[c], day, s - 86400.0 * day, rate, of.frames, pcs + np, MAX_TX * 8 - np);
            for (int q = 0; q < got; q++) {
                dest[np + q] = c;
                pcs[np + q].fit.c0 = o->offset_ms * rate / 1000.0;
                if (!first || cp__trx_start_seconds(pcs[np + q].t) < cp__trx_start_seconds(first)) first = pcs[np + q].t;
            }
            np += got;
        }
        if (!first) first = t0;
        /* timecode at the stretch start, in the card's timecode domain */
        double tcs = fmod(s, 86400.0); if ((first->fps_index == 0 || first->fps_index == 3)) tcs /= 1.001;
        char tc[32]; cp_timecode_string(tc, (uint64_t)(tcs * 32000.0 + 0.5), 32000, first->fps_index, ':');
        char name[128], out[1500];
        snprintf(name, sizeof name, "%08X_%c%c%c%c%c%c_TX.WAV", first->userbits, tc[0], tc[1], tc[3], tc[4], tc[6], tc[7]);
        snprintf(out, sizeof out, "%s/%s", o->out_dir, name);
        char speed[256]; fps_speed_xml(speed, sizeof speed, first->fps_index);
        char desc[160]; snprintf(desc, sizeof desc, "dTC=%s\r\ndUBITS=$%08X\r\n", tc, first->userbits);
        uint64_t tref = (uint64_t)(fmod(s, 86400.0) * rate + 0.5);
        (void)out;
        outset *os = calloc(1, sizeof *os);
        if (!os || outset_open(os, o->out_dir, name, o->layout == CP_MONO, &of, NULL, cards[0].unit, speed, desc, tref, err, errlen)) {
            free(os); free(sp); if (!os) seterr(err, errlen, "out of memory%s", NULL);
            return -1;
        }
        int map[1] = {0};
        int rc = render(os, &of, NULL, map, pcs, np, 0, dest, NULL, 0, progress, ctx, &done, total);
        outset_close(os, rc == 0);
        char setlist[MAX_CH * 640] = ""; outset_list(os, setlist, sizeof setlist);
        for (int q = 0; q < np; q++) {
            fprintf(rep, "\"%s\",\"%s\",\"%s\",%d,,,%.3f,%.3f,,,\"merged by timecode\",,,\"%s\"\n", tc, os->mono ? os->name[dest[q]] : name, pcs[q].tc->unit, pcs[q].t->slot,
                    o->offset_ms, o->offset_ms, setlist);
            txsrc_close(&pcs[q].src);
        }
        if (rc) { free(os); free(sp); seterr(err, errlen, rc == -2 ? "cancelled%s" : "write failed (disk full?)%s", NULL); return -1; }
        logf_(o, "%s: %s, %.1f min, %d transmitter take(s)", name, tc, (sp[i].e - s) / 60.0, np);
        files++; for (int q = 0; q < os->n; q++) outlist_add(ol, os->name[q], files);
        free(os);
    }
    free(sp);
    return files;
}

/* ------------------------------------------------ sound report for transmitter files */

/* Text between <tag> and </tag> in buf. */
static void xml_value(const char *buf, size_t len, const char *tag, char *out, size_t n) {
    out[0] = 0;
    if (!buf) return;
    char open[64], close[64];
    snprintf(open, sizeof open, "<%s>", tag); snprintf(close, sizeof close, "</%s>", tag);
    const char *a = memmem(buf, len, open, strlen(open));
    if (!a) return;
    a += strlen(open);
    const char *b = memmem(a, len - (size_t)(a - buf), close, strlen(close));
    if (!b) return;
    size_t k = (size_t)(b - a); if (k >= n) k = n - 1;
    memcpy(out, a, k); out[k] = 0;
}

/* "dSCENE=101\r\n" style value from the bext description. */
static void bext_value(const wavin *w, const char *key, char *out, size_t n) {
    out[0] = 0;
    if (!w->bext || w->bext_len < 256) return;
    char d[257]; memcpy(d, w->bext, 256); d[256] = 0;
    char k[32]; snprintf(k, sizeof k, "%s=", key);
    const char *p = d;
    while ((p = strstr(p, k))) {
        if (p == d || p[-1] == '\n' || p[-1] == '\r') break;
        p++;
    }
    if (!p) return;
    p += strlen(k);
    size_t i = 0;
    while (p[i] && p[i] != '\r' && p[i] != '\n' && i + 1 < n) { out[i] = p[i]; i++; }
    out[i] = 0;
}

/* Frame-rate index (as cp_fps_label) from iXML SPEED, else the bext dFRAMERATE; -1 if unknown. */
static int file_fps(const wavin *w) {
    char rate[32], flag[16];
    xml_value(w->ixml, w->ixml_len, "TIMECODE_RATE", rate, sizeof rate);
    xml_value(w->ixml, w->ixml_len, "TIMECODE_FLAG", flag, sizeof flag);
    int df = !strcmp(flag, "DF");
    if (!strcmp(rate, "24000/1001")) return 0;
    if (!strcmp(rate, "24/1") || !strcmp(rate, "24")) return 1;
    if (!strcmp(rate, "25/1") || !strcmp(rate, "25")) return 2;
    if (!strcmp(rate, "30000/1001")) return df ? 4 : 3;
    if (!strcmp(rate, "30/1") || !strcmp(rate, "30")) return df ? 6 : 5;
    char fr[32]; bext_value(w, "dFRAMERATE", fr, sizeof fr);
    if (!strncmp(fr, "23.97", 5) || !strncmp(fr, "23.98", 5)) return 0;
    if (!strncmp(fr, "29.97", 5)) return strstr(fr, "DF") && !strstr(fr, "NDF") ? 4 : 3;
    if (!strncmp(fr, "24", 2)) return 1;
    if (!strncmp(fr, "25", 2)) return 2;
    if (!strncmp(fr, "30", 2)) return strstr(fr, "DF") && !strstr(fr, "NDF") ? 6 : 5;
    return -1;
}

typedef struct { int id; const char *name; } repent;
static int cmp_repent(const void *a, const void *b) {
    const repent *x = a, *y = b;
    if (x->id != y->id) return x->id < y->id ? -1 : 1;
    return strcmp(x->name, y->name);
}

/* SoundReport_<output folder>.csv in the same layout as a converted folder's sound report,
   read back from the files just written (scene, take and note come from the recorder file). */
static void write_tx_sound_report(const cp_conform_options *o, const outlist *ol) {
    const char *folder = strrchr(o->out_dir, '/');
    folder = folder && folder[1] ? folder + 1 : o->out_dir;
    char path[1500];
    snprintf(path, sizeof path, "%s/SoundReport_%s.csv", o->out_dir, folder);
    repent *e = malloc(sizeof *e * (size_t)ol->n);
    FILE *f = e ? fopen(path, "w") : NULL;
    if (!f) { free(e); logf_(o, "couldn't write %s", path); return; }
    for (int i = 0; i < ol->n; i++) { e[i].id = ol->id[i] ? ol->id[i] : 100000 + i; e[i].name = ol->name[i]; }
    qsort(e, (size_t)ol->n, sizeof *e, cmp_repent);
    fprintf(f, "Sound Report created by Card Pull conform     FolderName = %s\n", folder);
    fputs("FileID    ,FileName  ,Tracks    ,FrameRate ,TimeCode  ,UserBits  ,Duration  ,SampleRate,"
          "Scene     ,Take      ,Note      ,", f);
    for (int i = 1; i <= CP_MAX_TRACKS; i++) fprintf(f, "Track%d,", i);
    fputc('\n', f);
    for (int i = 0; i < ol->n; i++) {
        char p[1700]; snprintf(p, sizeof p, "%s/%s", o->out_dir, e[i].name);
        wavin w; memset(&w, 0, sizeof w); char e2[256];
        if (wav_open(&w, p, e2, sizeof e2)) continue;
        int fps = file_fps(&w);
        char tc[32] = "", scene[64], take[64], note[128];
        /* The time reference counts real-time samples; 23.976 and 29.97 timecode runs 0.1% slow. */
        uint64_t tcs = (fps == 0 || fps == 3) ? (uint64_t)llround((double)w.tref / 1.001) : w.tref;
        if (w.rate) cp_timecode_string(tc, tcs, w.rate, fps >= 0 ? fps : 0, ':');
        bext_value(&w, "dSCENE", scene, sizeof scene);
        bext_value(&w, "dTAKE", take, sizeof take);
        bext_value(&w, "dNOTE", note, sizeof note);
        int64_t secs = w.rate ? (int64_t)(((w.frames >> 5) * 32) / w.rate) : 0;
        char ub[16] = ""; if (w.has_ub) snprintf(ub, sizeof ub, "%08X", w.ub);
        fprintf(f, "%d,\"%s\",%d,%s,%s,\"%s\",\"%1.1fm\",%u,%s,%s,%s,",
                e[i].id < 100000 ? e[i].id : i + 1, e[i].name, w.ch, fps >= 0 ? cp_fps_label(fps) : "", tc, ub,
                (double)((float)secs / 60.0f), w.rate, scene, take, note);
        for (int c = 0; c < CP_MAX_TRACKS; c++) fprintf(f, "%s,", c < w.ch ? w.names[c] : "");
        fputc('\n', f);
        wav_close(&w);
    }
    fclose(f);
    free(e);
    logf_(o, "Sound report: %s", path);
}

int cp_conform(cp_card *const *tx_cards, int ncards, const cp_conform_options *o,
               cp_progress_fn progress, void *ctx, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    int with_others = o->nother > 0 && o->other_dirs && o->mode != CP_CONFORM_MERGE_TX;
    if (ncards < 0 || ncards > MAX_TX || (ncards == 0 && !with_others)) {
        seterr(err, errlen, "choose 1 to 16 transmitter cards%s", with_others || o->mode == CP_CONFORM_MERGE_TX ? "" : " or another recorder's files"); return -1;
    }
    if (!o->out_dir || !o->out_dir[0]) { seterr(err, errlen, "no output folder%s", NULL); return -1; }
    if (o->mode != CP_CONFORM_MERGE_TX && (!o->report_csv || !o->report_csv[0]) && (!o->recorder_dir || !o->recorder_dir[0])) {
        seterr(err, errlen, "no sound report CSV or recorder folder%s", NULL); return -1;
    }
    kern_init();
    if (!g_kern) { seterr(err, errlen, "out of memory%s", NULL); return -1; }
    txcard cards[MAX_TX]; memset(cards, 0, sizeof cards);
    for (int c = 0; c < ncards; c++) {
        if (!cp_card_is_transmitter(tx_cards[c])) { seterr(err, errlen, "%s is not a transmitter card", cp_card_label(tx_cards[c])); return -1; }
        cards[c].card = tx_cards[c];
        snprintf(cards[c].unit, sizeof cards[c].unit, "%s", cp_card_label(tx_cards[c]));
        int n = cp_card_take_count(tx_cards[c]);
        cards[c].takes = calloc((size_t)n + 1, sizeof *cards[c].takes);
        uint32_t want = 0;
        if (o->only_date && o->only_date[0]) want = (uint32_t)strtoul(o->only_date, NULL, 16);
        for (int i = 0; i < n && cards[c].takes; i++) {
            const cp_take *t = cp_card_take(tx_cards[c], i);
            if (want && (t->userbits >> 8) != want) continue;
            cards[c].takes[cards[c].ntakes++] = t;
        }
    }
    char rp[1500]; snprintf(rp, sizeof rp, "%s/ConformReport.csv", o->out_dir);
    mkdir_p(o->out_dir);
    FILE *rep = fopen(rp, "w");
    int r;
    if (!rep) { seterr(err, errlen, "can't create %s", rp); r = -1; }
    else {
        fprintf(rep, "RecorderFile,OutputFile,Transmitter,TransmitterTake,MatchedTrack,Correlation,LatencyStartMs,LatencyEndMs,DriftPpm,GainDb,Notes,RecorderPath,Method,OutputFiles\n");
        outlist ol; memset(&ol, 0, sizeof ol);
        olist others; memset(&others, 0, sizeof others);
        if (with_others) scan_others(o, &others);
        int want = o->mode == CP_CONFORM_MERGE_TX || o->mode == CP_CONFORM_TX_ONLY;
        r = o->mode == CP_CONFORM_MERGE_TX ? conform_merge(cards, ncards, o, rep, want ? &ol : NULL, progress, ctx, err, errlen)
                                           : conform_recorder(cards, ncards, with_others ? &others : NULL, o, rep, want ? &ol : NULL, progress, ctx, err, errlen);
        fclose(rep);
        if (r > 0 && ol.n > 0) write_tx_sound_report(o, &ol);
        free(others.f);
        free(ol.name); free(ol.id);
    }
    for (int c = 0; c < ncards; c++) free(cards[c].takes);
    return r;
}

/* ========================================================== sync view */

static int sync_channel(const wavin *w, const char *track) {
    if (!track || !track[0]) return 0;
    for (int c = 0; c < w->ch; c++) if (!strcmp(w->names[c], track)) return c;
    char *e; long n = strtol(track, &e, 10);
    if (!*e && n >= 1 && n <= w->ch) return (int)n - 1;
    return -1;
}

/* One channel, frames [start, start+n) (start may be negative), scaled to ±1. */
static int sync_read(wavin *w, int ch, int64_t start, int n, float *out) {
    memset(out, 0, sizeof(float) * (size_t)n);
    const int B = 16384;
    float *buf = malloc(sizeof(float) * (size_t)B * (size_t)w->ch);
    uint8_t *scr = malloc((size_t)B * (size_t)w->ch * 4);
    if (!buf || !scr) { free(buf); free(scr); return -1; }
    int64_t i = start < 0 ? -start : 0;
    while (i < n) {
        int64_t f = start + i;
        if ((uint64_t)f >= w->frames) break;
        int k = (int)((n - i) < B ? (n - i) : B);
        int got = wav_read(w, (uint64_t)f, (size_t)k, buf, scr);
        if (got <= 0) break;
        for (int j = 0; j < got; j++) out[i + j] = buf[(size_t)j * (size_t)w->ch + (size_t)ch] / 2147483648.0f;
        i += got;
    }
    free(buf); free(scr);
    return 0;
}

void cp_sync_free(cp_sync_view *v) {
    if (!v) return;
    free(v->rec); free(v->conf); free(v->tx); free(v->cc);
    v->rec = v->conf = v->tx = v->cc = NULL;
}

/* Cross-correlation of the excerpts (whole excerpt, by FFT): the plain curve for the
   picture, and the peak from GCC-PHAT (every frequency from 100 Hz to 8 kHz weighed
   equally, to a fraction of a sample), which a strong low end or one loud pitch can't
   pull off. cc[l + L] matches rec[i] with tx[i + tx_margin - l]. */
static void sync_correlate(cp_sync_view *v, uint32_t rate) {
    int n = v->n, m = v->tx_margin, L = (int)llround(0.04 * rate);
    int N = 1; while (N < n + 2 * m + L) N <<= 1;
    double *ar = calloc((size_t)N, sizeof(double)), *ai = calloc((size_t)N, sizeof(double));
    double *br = calloc((size_t)N, sizeof(double)), *bi = calloc((size_t)N, sizeof(double));
    double *pr = malloc(sizeof(double) * (size_t)N), *pi = malloc(sizeof(double) * (size_t)N);
    v->ncc = 2 * L + 1;
    v->cc = calloc((size_t)v->ncc, sizeof(float));
    if (!ar || !ai || !br || !bi || !pr || !pi || !v->cc) { free(v->cc); v->cc = NULL; goto out; }
    for (int i = 0; i < n; i++) ar[i] = v->rec[i];
    for (int i = 0; i < n + 2 * m; i++) br[i] = v->tx[i];
    fft(ar, ai, N, 0); fft(br, bi, N, 0);
    double flo = 100.0 * N / rate, fhi = 8000.0 * N / rate;
    for (int i = 0; i < N; i++) {                         /* A * conj(B) */
        double x = ar[i] * br[i] + ai[i] * bi[i], y = ai[i] * br[i] - ar[i] * bi[i];
        ar[i] = x; ai[i] = y;
        int k = i <= N / 2 ? i : N - i;
        double mg = sqrt(x * x + y * y);
        if (k < flo || k > fhi || mg <= 0) { pr[i] = pi[i] = 0; } else { pr[i] = x / mg; pi[i] = y / mg; }
    }
    fft(ar, ai, N, 1); fft(pr, pi, N, 1);
    /* c[k] = sum rec[i + k] tx[i]; lag l (transmitter early by l) is k = l - m */
    double cm = 0, best = -1e300; int bl = 0;
    for (int l = -L; l <= L; l++) {
        int k = ((l - m) % N + N) % N;
        v->cc[l + L] = (float)ar[k];
        if (fabs(ar[k]) > cm) cm = fabs(ar[k]);
        if (pr[k] > best) { best = pr[k]; bl = l; }
    }
    if (cm > 0) for (int i = 0; i < v->ncc; i++) v->cc[i] /= (float)cm;
    double frac = 0;
    if (bl > -L && bl < L) {
        double y0 = pr[((bl - 1 - m) % N + N) % N], y1 = best, y2 = pr[((bl + 1 - m) % N + N) % N], den = y0 - 2 * y1 + y2;
        if (den != 0) frac = 0.5 * (y0 - y2) / den;
    }
    v->peak_ms = (bl + frac) * 1000.0 / rate;
out:
    free(ar); free(ai); free(br); free(bi); free(pr); free(pi);
}

int cp_sync_load(const char *rec_path, const char *rec_track, const char *conf_path, const char *conf_track,
                 cp_card *tx_card, int tx_slot, double center_sec, double half_sec,
                 cp_sync_view *v, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    memset(v, 0, sizeof *v);
    wavin w; memset(&w, 0, sizeof w);
    if (wav_open(&w, rec_path, err, errlen)) return -1;
    int ch = sync_channel(&w, rec_track);
    if (ch < 0) ch = 0;
    v->rate = w.rate; v->length_sec = (double)w.frames / w.rate;
    if (half_sec <= 0) half_sec = 2.0;

    /* Where the transmitter take covers the recorder file. */
    txcard tc; memset(&tc, 0, sizeof tc);
    piece pc[4]; int np = 0;
    const cp_take *take = NULL;
    if (tx_card && cp_card_is_transmitter(tx_card)) {
        for (int i = 0; i < cp_card_take_count(tx_card); i++) {
            const cp_take *t = cp_card_take(tx_card, i);
            if (t->slot == tx_slot) take = t;
        }
        if (take) {
            tc.card = tx_card; snprintf(tc.unit, sizeof tc.unit, "%s", cp_card_label(tx_card));
            tc.takes = &take; tc.ntakes = 1;
            np = find_pieces(&tc, recorder_day(&w, rec_path), (double)w.tref / w.rate, w.rate, w.frames, pc, 4);
        }
    }
    int64_t cov0 = 0, cov1 = (int64_t)w.frames;
    if (np > 0) { cov0 = pc[0].k0; cov1 = pc[0].k1; }

    /* Overview and loudest onset: |x| averaged over 240-frame blocks; onset = biggest
       rise over 10 blocks, at least a second inside the covered part. */
    const int BL = 240;
    int64_t nb = (int64_t)(w.frames / BL);
    float *env = calloc((size_t)(nb > 0 ? nb : 1), sizeof(float));
    float *buf = malloc(sizeof(float) * 65536 * (size_t)w.ch);
    uint8_t *scr = malloc((size_t)65536 * (size_t)w.ch * 4);
    if (!env || !buf || !scr) { free(env); free(buf); free(scr); wav_close(&w); seterr(err, errlen, "out of memory%s", NULL); return -1; }
    double acc = 0; int64_t blk = 0; int cnt = 0;
    for (uint64_t f = 0; f < w.frames && blk < nb; ) {
        int got = wav_read(&w, f, 65536, buf, scr);
        if (got <= 0) break;
        for (int j = 0; j < got && blk < nb; j++) {
            float x = fabsf(buf[(size_t)j * (size_t)w.ch + (size_t)ch]) / 2147483648.0f;
            acc += x; cnt++;
            int ob = (int)((double)(f + (uint64_t)j) / (double)w.frames * 400.0); if (ob > 399) ob = 399;
            if (x > v->overview[ob]) v->overview[ob] = x;
            if (cnt == BL) { env[blk++] = (float)(acc / BL); acc = 0; cnt = 0; }
        }
        f += (uint64_t)got;
    }
    free(buf); free(scr);
    float omax = 0; for (int i = 0; i < 400; i++) if (v->overview[i] > omax) omax = v->overview[i];
    if (omax > 0) for (int i = 0; i < 400; i++) v->overview[i] /= omax;
    int64_t center;
    if (center_sec >= 0) center = (int64_t)llround(center_sec * w.rate);
    else {
        int64_t lo = (cov0 + w.rate) / BL, hi = (cov1 - w.rate) / BL;
        if (lo < 10) lo = 10;
        if (hi > nb - 1) hi = nb - 1;
        if (hi <= lo) { lo = 10; hi = nb - 1; }
        int64_t best = lo; float bd = -1;
        for (int64_t j = lo; j <= hi && j >= 10; j++) { float d = env[j] - env[j - 10]; if (d > bd) { bd = d; best = j; } }
        center = nb > 10 ? best * BL : (int64_t)w.frames / 2;
    }
    free(env);
    if (center < 0) center = 0;
    if (center > (int64_t)w.frames) center = (int64_t)w.frames;
    v->onset_sec = (double)center / w.rate;

    int half = (int)llround(half_sec * w.rate);
    int n = 2 * half;
    int64_t s0 = center - half;
    v->n = n;
    v->rec = malloc(sizeof(float) * (size_t)n);
    if (!v->rec || sync_read(&w, ch, s0, n, v->rec)) { wav_close(&w); cp_sync_free(v); seterr(err, errlen, "out of memory%s", NULL); return -1; }

    /* Transmitter track in the conformed file: same timeline as the recorder file. */
    if (conf_path && conf_path[0]) {
        wavin cw; memset(&cw, 0, sizeof cw); char e2[256];
        if (!wav_open(&cw, conf_path, e2, sizeof e2)) {
            int cc = sync_channel(&cw, conf_track);
            if (cc < 0) cc = sync_channel(&cw, rec_track);           /* replace mode keeps the track name */
            if (cc >= 0) {
                int64_t shift = (int64_t)cw.tref - (int64_t)w.tref;   /* normally 0 */
                v->conf = malloc(sizeof(float) * (size_t)n);
                if (v->conf) sync_read(&cw, cc, s0 - shift, n, v->conf);
            }
            wav_close(&cw);
        }
    }

    /* Transmitter take at its stamped timecode, resampled to the recorder rate, with a margin
       each side, and its cross-correlation with the recorder around the centre. */
    if (np > 0) {
        kern_init();
        int m = (int)llround(0.15 * w.rate);
        v->tx_margin = m;
        v->tx = malloc(sizeof(float) * (size_t)(n + 2 * m));
        piece *p = &pc[0];
        if (!g_kern || !v->tx || txsrc_render(&p->src, p->a + p->b * (double)(s0 - m), p->b, n + 2 * m, v->tx)) {
            free(v->tx); v->tx = NULL;
        } else {
            for (int i = 0; i < n + 2 * m; i++) v->tx[i] /= 2147483648.0f;
            sync_correlate(v, w.rate);
        }
        txsrc_close(&p->src);
    }
    wav_close(&w);
    return 0;
}

/* ======================================================= WAV metadata */

void cp_wav_info_apply_edit(cp_wav_info *w, const cp_take_edit *e) {
    if (e->set & CP_EDIT_SCENE) snprintf(w->scene, sizeof w->scene, "%s", e->scene);
    if (e->set & CP_EDIT_TAKE) snprintf(w->take, sizeof w->take, "%s", e->take);
    if (e->set & CP_EDIT_NOTE) snprintf(w->note, sizeof w->note, "%s", e->note);
    if (e->set & CP_EDIT_CIRCLED) w->circled = e->circled;
    if (e->set & CP_EDIT_UB) { w->userbits = e->userbits; w->has_ub = 1; }
    for (int i = 0; i < CP_MAX_TRACKS && i < w->channels; i++) if ((e->names_set >> i) & 1) snprintf(w->names[i], sizeof w->names[i], "%s", e->track_names[i]);
}

int cp_wav_info_read(const char *path, cp_wav_info *info, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    memset(info, 0, sizeof *info);
    wavin w; memset(&w, 0, sizeof w);
    if (wav_open(&w, path, err, errlen)) return -1;
    info->rate = w.rate; info->channels = w.ch; info->bits = w.bits; info->frames = w.frames;
    info->tref = w.tref; info->has_ub = w.has_ub; info->userbits = w.ub;
    info->fps_index = file_fps(&w);
    info->tc_samples = (info->fps_index == 0 || info->fps_index == 3) ? (uint64_t)llround((double)w.tref / 1.001) : w.tref;
    bext_value(&w, "dSCENE", info->scene, sizeof info->scene);
    bext_value(&w, "dTAKE", info->take, sizeof info->take);
    bext_value(&w, "dNOTE", info->note, sizeof info->note);
    bext_value(&w, "dTAPE", info->tape, sizeof info->tape);
    if (!info->scene[0]) xml_value(w.ixml, w.ixml_len, "SCENE", info->scene, sizeof info->scene);
    if (!info->take[0]) xml_value(w.ixml, w.ixml_len, "TAKE", info->take, sizeof info->take);
    if (!info->note[0]) xml_value(w.ixml, w.ixml_len, "NOTE", info->note, sizeof info->note);
    if (!info->tape[0]) xml_value(w.ixml, w.ixml_len, "TAPE", info->tape, sizeof info->tape);
    { char c[16] = ""; xml_value(w.ixml, w.ixml_len, "CIRCLED", c, sizeof c); info->circled = !strcasecmp(c, "TRUE"); }
    if (w.bext && w.bext_len >= 330) {                       /* OriginationDate at offset 320 */
        char d[11]; memcpy(d, w.bext + 320, 10); d[10] = 0;
        if (isdigit((unsigned char)d[0]) && isdigit((unsigned char)d[5]) && isdigit((unsigned char)d[8])) snprintf(info->date, sizeof info->date, "%s", d);
    }
    for (int c = 0; c < w.ch && c < CP_MAX_TRACKS; c++) snprintf(info->names[c], sizeof info->names[c], "%s", w.names[c]);
    wav_close(&w);
    return 0;
}

/* ======================================================= WAV reader (playback) */

struct cp_wav_reader { wavin w; uint8_t *scratch; size_t cap; };

cp_wav_reader *cp_wav_reader_open(const char *path, cp_wav_info *info, char *err, size_t errlen) {
    if (info && cp_wav_info_read(path, info, err, errlen)) return NULL;
    cp_wav_reader *r = calloc(1, sizeof *r);
    if (!r) { seterr(err, errlen, "%s", "out of memory"); return NULL; }
    if (wav_open(&r->w, path, err, errlen)) { free(r); return NULL; }
    return r;
}

long cp_wav_reader_read(cp_wav_reader *r, uint64_t start, size_t n, float *out) {
    if (!r || !n) return 0;
    size_t need = n * (size_t)r->w.ch * (size_t)(r->w.bits / 8);
    if (need > r->cap) {
        uint8_t *p = realloc(r->scratch, need); if (!p) return -1;
        r->scratch = p; r->cap = need;
    }
    int got = wav_read(&r->w, start, n, out, r->scratch);
    if (got < 0) return -1;
    size_t m = n * (size_t)r->w.ch;
    for (size_t i = 0; i < m; i++) out[i] *= (float)(1.0 / 2147483648.0);
    return got;
}

void cp_wav_reader_close(cp_wav_reader *r) {
    if (!r) return;
    wav_close(&r->w); free(r->scratch); free(r);
}

/* ======================================================= RF dropout check */

typedef struct {
    float    prev;
    int32_t  iprev;                  /* the same sample as stored (integer PCM) */
    uint64_t run_start, run_len;     /* current run of identical samples */
    uint64_t dead;                   /* frames inside long runs (silence, dropouts) */
    int      have_last; uint64_t last_end;
} dropstate;

static void drop_event(cp_dropout_track *t, dropstate *d, uint64_t start, uint64_t len, uint64_t merge) {
    if (d->have_last && start <= d->last_end + merge && t->count > 0) {   /* close to the last one: same dropout */
        int k = t->count - 1;
        if (k < CP_DROPOUT_EVENTS) t->ev[k].frames = start + len - t->ev[k].start;
    } else {
        if (t->count < CP_DROPOUT_EVENTS) { t->ev[t->count].start = start; t->ev[t->count].frames = len; }
        t->count++;
    }
    d->have_last = 1; d->last_end = start + len;
}

static void drop_run_end(cp_dropout_track *t, dropstate *d, uint64_t total, uint64_t min_run, uint64_t merge, uint64_t *dead_len) {
    if (d->run_len >= min_run) {
        d->dead += d->run_len;
        int edge = d->run_start == 0 || d->run_start + d->run_len >= total;
        int clipped = fabsf(d->prev) >= 0.99f * 2147483648.0f;
        if (!edge && !clipped) { drop_event(t, d, d->run_start, d->run_len, merge); *dead_len += d->run_len; }
    }
}

int cp_dropouts_scan(const char *path, double min_ms, cp_dropout_report *rep,
                     cp_progress_fn progress, void *ctx, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    memset(rep, 0, sizeof *rep);
    wavin w;
    if (wav_open(&w, path, err, errlen)) return -1;
    if (min_ms <= 0) min_ms = 3;
    int nch = w.ch < CP_MAX_TRACKS ? w.ch : CP_MAX_TRACKS;
    rep->rate = w.rate; rep->channels = nch; rep->frames = w.frames;
    uint64_t min_run = (uint64_t)(min_ms * w.rate / 1000.0); if (min_run < 8) min_run = 8;
    uint64_t merge = w.rate / 20;                       /* 50 ms */
    const size_t B = 65536;
    float *buf = malloc(B * (size_t)w.ch * sizeof(float));
    uint8_t *scratch = malloc(B * (size_t)w.ch * 4);
    dropstate *ds = calloc((size_t)nch, sizeof *ds);
    uint64_t lost[CP_MAX_TRACKS] = {0};
    if (!buf || !scratch || !ds) { free(buf); free(scratch); free(ds); wav_close(&w); seterr(err, errlen, "%s", "out of memory"); return -1; }
    int rc = 0;
    const int bps = w.bits / 8;
    const size_t fb = (size_t)w.ch * (size_t)bps;
    const int raw_int = w.fmt_tag != 3 && (bps == 2 || bps == 3 || bps == 4);
    for (uint64_t pos = 0; pos < w.frames; pos += B) {
        size_t n = (size_t)(w.frames - pos < B ? w.frames - pos : B);
        if (raw_int) {
            /* Integer PCM: compare the samples as they are stored, a channel at a time, with
               the current run kept in registers; only a long run (a possible dropout) takes
               the slow path. Equal integers <=> equal floats, so results are unchanged. */
            if (cp_fseek(w.f, w.data_off + pos * fb, SEEK_SET) != 0) { seterr(err, errlen, "%s: read error", path); rc = -1; break; }
            size_t got = fread(scratch, 1, n * fb, w.f) / fb;
            if (got < n) memset(scratch + got * fb, 0, (n - got) * fb);
            for (int c = 0; c < nch; c++) {
                dropstate *d = &ds[c]; cp_dropout_track *t = &rep->track[c];
                const uint8_t *p = scratch + (size_t)c * (size_t)bps;
                int32_t prev = d->iprev; uint64_t rs = d->run_start, rl = d->run_len;
                #define SCAN(GET)                                                                    \
                    for (size_t i = 0; i < n; i++, p += fb) {                                        \
                        int32_t v = GET;                                                             \
                        if (v == prev && (pos | i)) { rl++; continue; }                              \
                        if (rl >= min_run) {                                                         \
                            d->prev = (float)prev; d->run_start = rs; d->run_len = rl;              \
                            drop_run_end(t, d, w.frames, min_run, merge, &lost[c]);                 \
                        }                                                                            \
                        prev = v; rs = pos + i; rl = 1;                                              \
                    }
                if (bps == 2) { SCAN((int32_t)((uint32_t)(p[0] | (p[1] << 8)) << 16)) }
                else if (bps == 3) { SCAN((int32_t)(((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24))) }
                else { SCAN((int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24))) }
                #undef SCAN
                d->iprev = prev; d->prev = (float)prev; d->run_start = rs; d->run_len = rl;
            }
        } else {
            if (wav_read(&w, pos, n, buf, scratch) < 0) { seterr(err, errlen, "%s: read error", path); rc = -1; break; }
            for (int c = 0; c < nch; c++) {
                dropstate *d = &ds[c]; cp_dropout_track *t = &rep->track[c];
                for (size_t i = 0; i < n; i++) {
                    float v = buf[i * (size_t)w.ch + (size_t)c];
                    if (pos + i > 0 && v == d->prev) { d->run_len++; continue; }
                    drop_run_end(t, d, w.frames, min_run, merge, &lost[c]);
                    d->prev = v; d->run_start = pos + i; d->run_len = 1;
                }
            }
        }
        if (progress && progress(ctx, pos + n, w.frames, path)) { rc = 1; break; }
    }
    for (int c = 0; c < nch && rc == 0; c++) {
        dropstate *d = &ds[c]; cp_dropout_track *t = &rep->track[c];
        drop_run_end(t, d, w.frames, min_run, merge, &lost[c]);
        /* A track that's silent, or silent for a good part of the file (unused, gated, or
           only switched on for part of the take), can't be judged this way. */
        t->checked = w.frames > 0 && d->dead < w.frames / 5;
        if (!t->checked) { memset(t, 0, sizeof *t); continue; }
        double frames = 0;
        int k = t->count < CP_DROPOUT_EVENTS ? t->count : CP_DROPOUT_EVENTS;
        for (int i = 0; i < k; i++) frames += (double)t->ev[i].frames;
        if (t->count > k) frames = (double)lost[c];
        t->seconds = frames / w.rate;
    }
    free(buf); free(scratch); free(ds); wav_close(&w);
    return rc;
}

/* ======================================================= waveform peaks */

int cp_wav_peaks(const char *path, int bins, int max_ch, float *out,
                 cp_progress_fn progress, void *ctx, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    if (bins <= 0 || max_ch <= 0) { seterr(err, errlen, "%s", "bad request"); return -1; }
    wavin w;
    if (wav_open(&w, path, err, errlen)) return -1;
    int nch = w.ch < max_ch ? w.ch : max_ch;
    memset(out, 0, sizeof(float) * (size_t)nch * (size_t)bins);
    const size_t B = 65536;
    float *buf = malloc(B * (size_t)w.ch * sizeof(float));
    uint8_t *scratch = malloc(B * (size_t)w.ch * 4);
    if (!buf || !scratch) { free(buf); free(scratch); wav_close(&w); seterr(err, errlen, "%s", "out of memory"); return -1; }
    int rc = 0;
    const float scale = (float)(1.0 / 2147483648.0);
    for (uint64_t pos = 0; pos < w.frames; pos += B) {
        size_t n = (size_t)(w.frames - pos < B ? w.frames - pos : B);
        if (wav_read(&w, pos, n, buf, scratch) < 0) { seterr(err, errlen, "%s: read error", path); rc = -1; break; }
        for (size_t i = 0; i < n; i++) {
            size_t bin = (size_t)((pos + i) * (uint64_t)bins / w.frames);
            const float *f = buf + i * (size_t)w.ch;
            for (int c = 0; c < nch; c++) {
                float v = fabsf(f[c]) * scale;
                if (v > out[(size_t)c * (size_t)bins + bin]) out[(size_t)c * (size_t)bins + bin] = v;
            }
        }
        if (progress && progress(ctx, pos + n, w.frames, path)) { rc = 1; break; }
    }
    free(buf); free(scratch); wav_close(&w);
    return rc;
}

/* ===================================================== conform one file again */

/* Split one CSV line into fields (quotes removed). Returns the field count. */
static int csv_fields(const char *line, char f[][1100], int max) {
    int n = 0; const char *p = line;
    while (n < max) {
        size_t o = 0;
        if (*p == '"') {
            p++;
            while (*p && !(*p == '"' && p[1] != '"')) { if (*p == '"') p++; if (o < 1099) f[n][o++] = *p; p++; }
            if (*p == '"') p++;
        } else while (*p && *p != ',' && *p != '\n' && *p != '\r') { if (o < 1099) f[n][o++] = *p; p++; }
        f[n][o] = 0; n++;
        if (*p != ',') break;
        p++;
    }
    return n;
}

static void dir_of(const char *path, char *out, size_t n) {
    snprintf(out, n, "%s", path);
    char *s1 = strrchr(out, '/'), *s2 = strrchr(out, '\\'), *s = s1 > s2 ? s1 : s2;
    if (s) *s = 0; else snprintf(out, n, ".");
}
static const char *base_of(const char *path) {
    const char *s1 = strrchr(path, '/'), *s2 = strrchr(path, '\\'), *s = s1 > s2 ? s1 : s2;
    return s ? s + 1 : path;
}

int cp_conform_redo(cp_card *const *tx_cards, int ncards, const char *report_csv, const char *recorder_path,
                    const char *unit, double latency_ms, cp_progress_fn progress, void *ctx,
                    char *err, size_t errlen) {
    return cp_conform_redo_ex(tx_cards, ncards, report_csv, recorder_path, unit, latency_ms, NULL, progress, ctx, err, errlen);
}

int cp_conform_redo_ex(cp_card *const *tx_cards, int ncards, const char *report_csv, const char *recorder_path,
                       const char *unit, double latency_ms, const cp_conform_options *extra,
                       cp_progress_fn progress, void *ctx, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    static char f[16][1100];
    static char sets[4096];
    char outdir[1100], outfile[1100] = "", track[1100] = "", line[8192];
    int level = 1, found = 0;
    sets[0] = 0;
    dir_of(report_csv, outdir, sizeof outdir);
    FILE *in = fopen(report_csv, "r");
    if (!in) { seterr(err, errlen, "can't open %s", report_csv); return -1; }
    while (fgets(line, sizeof line, in)) {
        if (!strncmp(line, "RecorderFile", 12)) continue;
        int nf = csv_fields(line, f, 16);
        if (nf < 12 || strcmp(f[11], recorder_path)) continue;
        if (f[1][0] && !outfile[0]) snprintf(outfile, sizeof outfile, "%s", f[1]);
        if (nf >= 14 && strchr(f[13], ';') && !sets[0]) snprintf(sets, sizeof sets, "%s", f[13]);
        if (!strcmp(f[2], unit)) { found = 1; snprintf(track, sizeof track, "%s", f[4]); level = atof(f[9]) != 0; }
    }
    fclose(in);
    if (!found || !outfile[0]) {
        char m[700]; snprintf(m, sizeof m, "%s isn't conformed with %s in this report", base_of(recorder_path), unit);
        seterr(err, errlen, "%s", m); return -1;
    }

    /* A mono conform: its files, and the name its poly file would have (NAME_1.WAV -> NAME.WAV). */
    static char setf[MAX_CH][620]; int nset = 0;
    char polyname[1100]; snprintf(polyname, sizeof polyname, "%s", outfile);
    for (char *p = sets; sets[0] && p && *p && nset < MAX_CH; ) {
        char *sc = strchr(p, ';'); size_t l = sc ? (size_t)(sc - p) : strlen(p);
        snprintf(setf[nset++], sizeof setf[0], "%.*s", (int)l, p);
        p = sc ? sc + 1 : NULL;
    }
    if (nset) {
        snprintf(polyname, sizeof polyname, "%s", setf[0]);
        char *u = strrchr(polyname, '_'), *d = strrchr(polyname, '.');
        if (u && d && d > u) memmove(u, d, strlen(d) + 1);
    }
    /* The mode it was conformed in: _TX file = transmitters only; a "TX <unit>" track = added; else replaced. */
    cp_conform_options o; cp_conform_options_default(&o);
    if (extra) {   /* what the caller still has: other recorders, edits */
        o.other_dirs = extra->other_dirs; o.other_labels = extra->other_labels; o.nother = extra->nother;
        o.wav_edits = extra->wav_edits; o.nwav_edits = extra->nwav_edits;
    }
    o.layout = nset ? CP_MONO : CP_POLY;
    char outpath[1700], rdir[1100], tmp[1200], want[300];
    snprintf(outpath, sizeof outpath, "%s/%s", outdir, outfile);
    size_t ol = strlen(polyname);
    if (ol > 7 && !strcasecmp(polyname + ol - 7, "_TX.WAV")) o.mode = CP_CONFORM_TX_ONLY;
    else {
        snprintf(want, sizeof want, "TX %s", unit);
        o.mode = CP_CONFORM_REPLACE_TRACK;
        for (int k = 0; k < (nset ? nset : 1); k++) {
            char p[1800]; snprintf(p, sizeof p, "%.1000s/%.600s", outdir, nset ? setf[k] : outfile);
            wavin w; memset(&w, 0, sizeof w);
            if (wav_open(&w, p, err, errlen)) return -1;
            for (int c = 0; c < w.ch; c++) if (!strcmp(w.names[c], want)) o.mode = CP_CONFORM_ADD_TRACKS;
            wav_close(&w);
        }
    }
    dir_of(recorder_path, rdir, sizeof rdir);
    snprintf(tmp, sizeof tmp, "%s/.cardpull-redo", outdir);
    o.recorder_dir = rdir; o.only_file = base_of(recorder_path); o.out_dir = tmp;
    o.replace_track = o.mode == CP_CONFORM_REPLACE_TRACK ? track : NULL;
    o.match_level = level;
    o.set_unit = unit; o.set_latency_ms = latency_ms;
    int r = cp_conform(tx_cards, ncards, &o, progress, ctx, err, errlen);

    char tmprep[1300], newout[1800];
    snprintf(tmprep, sizeof tmprep, "%s/ConformReport.csv", tmp);
    snprintf(newout, sizeof newout, "%.1100s/%.600s", tmp, nset ? setf[0] : outfile);
    if (r >= 1) {
        FILE *nf = fopen(newout, "rb");
        if (!nf) { seterr(err, errlen, "the new %s wasn't written", nset ? setf[0] : outfile); r = -1; }
        else fclose(nf);
    } else if (r == 0) { if (!err[0]) seterr(err, errlen, "nothing was written for %s", base_of(recorder_path)); r = -1; }
    if (r >= 1 && !nset) {
        /* Replace the conformed file, then that file's rows in the report. */
        remove(outpath);
        if (rename(newout, outpath)) { seterr(err, errlen, "can't replace %s", outpath); r = -1; }
    } else if (r >= 1) {
        /* A mono set: the old files out, every new one in (the set can have changed size). */
        for (int k = 0; k < nset; k++) { char p[1800]; snprintf(p, sizeof p, "%.1000s/%.600s", outdir, setf[k]); remove(p); }
        char stem_[1100]; snprintf(stem_, sizeof stem_, "%s", polyname); { char *d = strrchr(stem_, '.'); if (d) *d = 0; }
        size_t sl = strlen(stem_);
        DIR *d = opendir(tmp);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                if (strncmp(e->d_name, stem_, sl) || e->d_name[sl] != '_' || !isdigit((unsigned char)e->d_name[sl + 1])) continue;
                char a[1800], b[1800]; snprintf(a, sizeof a, "%s/%s", tmp, e->d_name); snprintf(b, sizeof b, "%s/%s", outdir, e->d_name);
                if (rename(a, b)) { seterr(err, errlen, "can't replace %s", b); r = -1; }
            }
            closedir(d);
        }
    }
    if (r >= 1) {
        char repl[1300]; snprintf(repl, sizeof repl, "%s.new", report_csv);
        FILE *a = fopen(report_csv, "r"), *b = fopen(tmprep, "r"), *c = fopen(repl, "w");
        if (!a || !b || !c) { seterr(err, errlen, "can't update %s", report_csv); r = -1; }
        else {
            int done = 0;
            while (fgets(line, sizeof line, a)) {
                int mine = 0;
                if (strncmp(line, "RecorderFile", 12)) { int nf = csv_fields(line, f, 16); mine = nf >= 12 && !strcmp(f[11], recorder_path); }
                if (!mine) { fputs(line, c); continue; }
                if (done) continue;
                char l2[8192];
                while (fgets(l2, sizeof l2, b)) if (strncmp(l2, "RecorderFile", 12)) fputs(l2, c);
                done = 1;
            }
        }
        if (a) fclose(a);
        if (b) fclose(b);
        if (c && fclose(c)) r = -1;
        if (r >= 1) { remove(report_csv); if (rename(repl, report_csv)) { seterr(err, errlen, "can't update %s", report_csv); r = -1; } }
        else remove(repl);
    }
    /* Clean up the working folder (only files Card Pull wrote there). */
    DIR *d = opendir(tmp);
    if (d) {
        struct dirent *e; char p[1500];
        while ((e = readdir(d))) { if (e->d_name[0] == '.') continue; snprintf(p, sizeof p, "%s/%s", tmp, e->d_name); remove(p); }
        closedir(d);
        rmdir(tmp);
    }
    return r < 0 ? r : 1;
}
