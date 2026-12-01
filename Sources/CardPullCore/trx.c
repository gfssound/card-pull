/*
 * CardPull core — Zaxcom transmitter cards (TRX / ZFR "mirror" recordings).
 *
 * Card layout (big-endian):
 *   ZDIR.ZZZ   rec 0                 disk info (magic 0x8899)
 *              rec (folderLBA-base)+1 folder (magic 0x6677)
 *              rec (dirLBA-base)+n   segment n (magic 0xBCDE), n = 1..nmax
 *   ZBLK####.ZAX  a circular audio area of `wrap` sectors starting at the
 *              audio base. Every 512th sector is a copy of the segment record;
 *              the others carry a 6-byte header (format, 32 kHz timecode) and
 *              506 bytes of sub-band coded audio.
 *
 * The decoder, the 32 kHz → 48 kHz converter and the file layout reproduce
 * ZaxConvert's output exactly, so files are interchangeable with its own.
 */
#define _FILE_OFFSET_BITS 64
#include "cp_internal.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/stat.h>

#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

#if defined(__aarch64__) || defined(__arm64__)
int cp__trx_fma = 1;
#else
int cp__trx_fma = 0;
#endif

#define SECTOR    512
#define TRX_HDR   0x1000

static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void wr16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }

static double mul_add(double a, double b, double c) {      /* a*b + c */
    if (cp__trx_fma) return fma(a, b, c);
    double p = a * b; return p + c;
}

/* =========================================================== card / directory */

typedef struct {
    uint8_t  raw[SECTOR];
    int      valid;          /* flag word (0 = unused) */
    int      slot;
    uint32_t rate, mask, tc, ub, blocks, seq, uid, date, time;
    int64_t  start, size;
    uint16_t blk_sector, blk_group, chan;
    uint8_t  ntracks, bits, fps, type;
    char     scene[17], take[9], note[33], name[33];
} trx_dir;

static int64_t wrap_lba(const cp_card *c, int64_t lba) {
    int64_t base = c->audio_base, w = c->trx_wrap;
    for (int i = 0; i < 4; i++) {
        if (lba < base) lba += w;
        else if (lba >= base + w) lba -= w;
    }
    return lba;
}
static int64_t skip_dir_sector(const cp_card *c, int64_t lba) {
    int64_t rel = lba - c->audio_base;
    return (rel % c->trx_group) == 0 ? lba + 1 : lba;
}
static int64_t ceil_dir_sector(const cp_card *c, int64_t lba) {
    int64_t g = c->trx_group, rel = lba - c->audio_base;
    int64_t r = ((rel + g - 1) / g) * g + c->audio_base;
    return wrap_lba(c, r);
}

/* Replace characters ZaxConvert treats as corrupt (not alphanumeric, space or
   '_') with 'x'. Works in place on the raw record, like the original. */
static void fix_string(uint8_t *r, int off) {
    for (int i = 0; i < 100 && off + i < SECTOR; i++) {
        uint8_t ch = r[off + i];
        if (!ch) break;
        if (ch & 0x80) { r[off + i] = 'x'; continue; }
        int ok = (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == ' ' || ch == '_';
        if (!ok) r[off + i] = 'x';
    }
}

static void parse_dir(trx_dir *d, const uint8_t *src) {
    memset(d, 0, sizeof *d);
    memcpy(d->raw, src, SECTOR);
    uint8_t *r = d->raw;
    if (be16(r) != 0xBCDE) return;
    d->valid = be16(r + 0x06);
    d->slot = be16(r + 0x08);
    d->type = r[0x0b]; d->bits = r[0x0d]; d->ntracks = r[0x0f]; d->fps = r[0x11];
    d->rate = be32(r + 0x14);
    d->mask = be32(r + 0x18);
    d->tc = be32(r + 0x20);
    d->ub = be32(r + 0x24);
    d->start = (int32_t)be32(r + 0x28);
    d->size = (int32_t)be32(r + 0x2c);
    d->blocks = be32(r + 0x30);
    d->date = be32(r + 0x3c);
    d->time = be32(r + 0x40);
    d->chan = be16(r + 0x44);
    d->uid = be32(r + 0x48);
    d->blk_sector = be16(r + 0x50);
    d->blk_group = be16(r + 0x52);
    d->seq = be32(r + 0x54);
    static const int fix[] = { 0x64, 0x74, 0x7c, 0x9c, 0xc4, 0xa4 };
    for (int i = 0; i < 6; i++) fix_string(r, fix[i]);
    copy_str(d->scene, r + 0x64, 16);
    copy_str(d->take, r + 0x74, 8);
    copy_str(d->note, r + 0x7c, 32);
    copy_str(d->name, r + 0xc4, 16);
    size_t n = strlen(d->name);
    while (n > 0 && d->name[n - 1] == '_') d->name[--n] = 0;
}

static int read_zdir(cp_card *c, int64_t rec, uint8_t *buf) {
    if (rec < 0 || cp_fseek(c->dirf, rec * SECTOR, SEEK_SET) != 0) return -1;
    return fread(buf, 1, SECTOR, c->dirf) == SECTOR ? 0 : -1;
}

/* Timecode (32 kHz samples since midnight) of the first audio sector at or
   after `lba`, and the user bits from the segment copy in front of it. */
static int tc_from_stream(cp_card *c, int64_t lba, uint32_t *tc, uint32_t *ub) {
    int64_t rel = lba - c->audio_base;
    int64_t floor_lba = (rel % c->trx_group) == 0 ? lba : (rel / c->trx_group) * c->trx_group + c->audio_base;
    uint8_t s[SECTOR];
    if (read_audio(c, (uint64_t)floor_lba, 1, s) == 1 && be16(s) == 0xBCDE) *ub = be32(s + 0x24);
    int64_t a = wrap_lba(c, floor_lba == lba ? lba + 1 : lba);
    if (read_audio(c, (uint64_t)a, 1, s) != 1) return 0;
    uint16_t h = be16(s);
    *tc = ((h & 0xf0ff) == 0x5000) ? be32(s + 2) : 0x9994c386u;
    return 1;
}

/* A segment whose record was never closed (transmitter switched off or the
   battery died while recording): find where its audio stops. */
static void recover_open(cp_card *c, trx_dir *d, int64_t limit_sectors) {
    uint8_t s[SECTOR];
    int64_t lba = d->start, n = 0;
    uint32_t prev = 0; int have = 0;
    uint32_t per = (uint32_t)d->blk_sector * 16u;
    if (per == 0) per = 800;
    while (n < limit_sectors) {
        int64_t rel = lba - c->audio_base;
        if ((rel % c->trx_group) != 0) {
            if (read_audio(c, (uint64_t)lba, 1, s) != 1) break;
            uint16_t h = be16(s);
            if ((h & 0xf0ff) != 0x5000) break;
            uint32_t tc = be32(s + 2);
            if (have) {
                int64_t dt = (int64_t)tc - (int64_t)prev;
                if (dt < 0) dt += 86400LL * 32000;
                if (dt != per) break;
            }
            prev = tc; have = 1;
        }
        n++;
        lba = wrap_lba(c, lba + 1);
    }
    d->size = n;
    d->blocks = (uint32_t)((n - n / c->trx_group) * (d->blk_sector ? d->blk_sector : 50));
    d->valid = 1;
}

int cp__trx_open(cp_card *c, const uint8_t *r, char *err, size_t errlen) {
    c->kind = CP_KIND_TRX;
    uint32_t dir_base = be32(r + 0x14);
    uint32_t folder_lba = be32(r + 0x1c);
    c->capacity_sectors = be32(r + 0x10);
    c->audio_base = be32(r + 0x24);
    c->trx_wrap = be32(r + 0x28);
    c->trx_nmax = (int16_t)be16(r + 0x46);
    c->trx_group = be16(r + 0x50);
    if (c->trx_group <= 0) c->trx_group = 512;
    if (c->trx_nmax <= 0 || c->trx_nmax > 4096 || c->trx_wrap == 0) {
        seterr(err, errlen, "%s: unrecognised transmitter card layout", c->zdir); return -1;
    }
    uint8_t fr[SECTOR];
    if (folder_lba < dir_base || read_zdir(c, (int64_t)(folder_lba - dir_base) + 1, fr) != 0 || be16(fr) != 0x6677) {
        seterr(err, errlen, "%s: can't read the transmitter folder record", c->zdir); return -1;
    }
    uint32_t dir_lba = be32(fr + 0x08);
    int fnewest = be16(fr + 0x1e);
    int nmax = c->trx_nmax;

    trx_dir *D = calloc((size_t)nmax + 1, sizeof *D);
    if (!D) { seterr(err, errlen, "out of memory%s", NULL); return -1; }
    for (int i = 1; i <= nmax; i++) {
        uint8_t s[SECTOR];
        if (read_zdir(c, (int64_t)(dir_lba - dir_base) + i, s) != 0) break;
        parse_dir(&D[i], s);
    }
    /* Timecode and user bits come from the audio stream itself. */
    for (int i = 1; i <= nmax; i++) {
        trx_dir *d = &D[i];
        if (!d->valid || d->slot != i) continue;
        if (d->start < (int64_t)c->audio_base || d->start >= (int64_t)c->audio_base + c->trx_wrap) continue;
        uint32_t tc = d->tc, ub = d->ub;
        if (tc_from_stream(c, d->start, &tc, &ub)) { d->tc = tc; d->ub = ub; }
    }

    /* Newest segment = highest sequence number. */
    int newest = 0;
    if (fnewest != 0) {
        uint32_t best = 0;
        for (int i = 1; i <= nmax; i++) {
            if (D[i].seq > best) { best = D[i].seq; newest = i; }
        }
    }
    if (newest) {
        trx_dir *n = &D[newest];
        if (n->valid == 0x7b) {
            /* open segment: it may run up to the start of the oldest one */
            recover_open(c, n, (int64_t)c->trx_wrap - SECTOR);
            uint32_t tc = n->tc, ub = n->ub;
            if (tc_from_stream(c, n->start, &tc, &ub)) { n->tc = tc; n->ub = ub; }
            n->raw[0] = 0; /* not re-used */
            n->valid = 0x7b;
        }

        /* Legacy loop-record cards: keep only the segments that still fit, walking back
           from the newest, and trim the oldest one that was partly recorded over. Current
           transmitters don't loop (max 500 segments), so this changes nothing there. */
        int64_t W = c->trx_wrap;
        int count = 0, cur = newest, wrapped = 0;
        if (n->size > W - SECTOR) {
            n->valid |= 0x8000; count = 1; wrapped = 1;
        } else {
            int64_t acc = 0; int idx = newest;
            while (D[idx].valid) {
                count++;
                D[idx].valid |= 0x8000;
                acc += D[idx].size;
                cur = idx;
                if (!(acc < W && count < nmax)) { wrapped = 1; break; }
                idx = idx - 1; if (idx == 0) idx = nmax;
            }
        }
        if (wrapped) {
            for (int i = 1; i <= nmax; i++) D[i].valid &= 0x8000;
            if (cur != newest) {
                int nxt = cur + 1 > nmax ? 1 : cur + 1;
                int64_t st = ceil_dir_sector(c, wrap_lba(c, n->start + n->size));
                trx_dir *o = &D[cur];
                o->start = st;
                o->size = wrap_lba(c, D[nxt].start - st);
                uint32_t tc = o->tc, ub = o->ub;
                if (tc_from_stream(c, o->start, &tc, &ub)) { o->tc = tc; o->ub = ub; }
                o->blocks = (uint32_t)((o->size - (o->size >> 9)) * o->blk_sector);
                o->tc = tc; o->ub = ub;
            }
        }
    }

    char folder_name[33] = "TRX";
    if (newest && D[newest].name[0]) snprintf(folder_name, sizeof folder_name, "%s", D[newest].name);
    snprintf(c->label, sizeof c->label, "%s", folder_name);

    for (int i = 1; i <= nmax; i++) {
        trx_dir *d = &D[i];
        if (!d->valid || d->slot != i || d->rate == 0 || d->size < 1) continue;
        cp_take t;
        memset(&t, 0, sizeof t);
        t.source = CP_SOURCE_TRANSMITTER;
        t.folder = 1;
        t.slot = d->slot;
        snprintf(t.folder_name, sizeof t.folder_name, "%s", folder_name);
        snprintf(t.scene, sizeof t.scene, "%s", d->scene);
        snprintf(t.take, sizeof t.take, "%s", d->take);
        snprintf(t.note, sizeof t.note, "%s", d->note);
        t.sample_rate = d->rate;
        t.bits = d->bits ? d->bits : 24;
        t.file_type = d->type;
        t.ntracks = d->ntracks ? d->ntracks : 1;
        t.fps_index = d->fps;
        t.track_mask = d->mask & 0xffffff;
        if (!t.track_mask) t.track_mask = 1;
        snprintf(t.track_names[0], sizeof t.track_names[0], "%s", d->name);
        if (t.ntracks > 1) snprintf(t.track_names[1], sizeof t.track_names[1], "%s", d->name);
        t.tc_samples = d->tc;
        t.userbits = d->ub;
        t.start_lba = (uint64_t)d->start;
        t.size_lba = (uint64_t)d->size;
        t.samples = (uint64_t)d->blocks * 16u;
        t.date_raw = d->date;
        t.time_raw = d->time;
        t.uid3 = d->uid;
        t.trx_channel = (uint8_t)(d->chan <= 255 ? d->chan : 0);
        t.trx_recovered = (d->valid & 0x7fff) == 0x7b;
        t.trx_blk_sector = d->blk_sector;
        t.trx_blk_group = d->blk_group;
        t.trx_seq = d->seq;
        if (add_take(c, &t) != 0) { free(D); seterr(err, errlen, "out of memory%s", NULL); return -1; }
    }
    free(D);
    return 0;
}

/* ============================================================ sub-band codec */

typedef union { uint8_t b[0x7b0]; uint16_t h[0x7b0 / 2]; uint32_t w[0x7b0 / 4]; } trx_codec;

#define CW(o)  (st->w[(o) >> 2])
#define CH(o)  (st->h[(o) >> 1])

static const int16_t QMF_COEF[24] = { 3, -11, -11, 53, 12, -156, 32, 362, -210, -805, 951, 3876,
                                      3876, 951, -805, -210, 362, 32, -156, 12, 53, -11, -11, 3 };

static void unpack_bits(trx_codec *st, int n) {
    uint32_t acc = CH(0x230), avail = 16;
    int idx = 1;
    for (int i = 0; i < n; i++) {
        uint32_t nb = CH(0x27c + 2 * i);
        avail &= 0xffff;
        while (avail < nb) {
            acc = (acc << 16) | CH(0x230 + 2 * (int16_t)idx);
            idx++;
            avail = (avail + 16) & 0xffff;
        }
        avail -= nb;
        uint32_t mask = nb >= 32 ? 0xffffffffu : ((1u << nb) - 1u);
        CW(4 * i) = (acc >> (avail & 31)) & mask;
    }
}

static void calc_qbits(trx_codec *st, int qb_off, int sc_off, int base_off, int16_t total) {
    uint16_t cur[4]; int16_t sc[4];
    for (int j = 0; j < 4; j++) { cur[j] = CH(base_off + 2 * j); sc[j] = (int16_t)CW(sc_off + 4 * j); }
    uint16_t cnt = (uint16_t)(total - cur[0] - cur[1] - cur[2] - cur[3]);
    if (cnt == 0 || cnt > 4096) {   /* never seen on real cards; the original bit-at-a-time loop */
        do {
            int16_t m = 99; int idx = 0;
            for (int j = 0; j < 4; j++) if (sc[j] < m) { m = sc[j]; idx = j; }
            sc[idx]++; cur[idx]++; cnt--;
        } while (cnt != 0);
    } else {
        /* Same result a level at a time: the bit always goes to the lowest band
         * score below 99 (first band on a tie), so the lowest bands are raised
         * together, round-robin in band order, up to the next score; once none
         * is below 99 the rest go to band 0. */
        int s4[4] = { sc[0], sc[1], sc[2], sc[3] }, c = cnt;
        while (c > 0) {
            int m = 99, m2 = 99, k = 0;
            for (int j = 0; j < 4; j++) if (s4[j] < m) m = s4[j];
            if (m == 99) { cur[0] = (uint16_t)(cur[0] + c); break; }
            for (int j = 0; j < 4; j++) { if (s4[j] == m) k++; else if (s4[j] > m && s4[j] < m2) m2 = s4[j]; }
            int need = k * (m2 - m);
            if (c >= need) {
                for (int j = 0; j < 4; j++) if (s4[j] == m) { cur[j] = (uint16_t)(cur[j] + (m2 - m)); s4[j] = m2; }
                c -= need;
            } else {
                int full = c / k, rem = c % k;
                for (int j = 0; j < 4; j++) if (s4[j] == m) { int inc = full + (rem > 0); rem -= rem > 0; cur[j] = (uint16_t)(cur[j] + inc); }
                c = 0;
            }
        }
    }
    for (int k = 0; k < 16; k++) CH(qb_off + 2 * k) = cur[k >> 2];
}

static void unquantize(trx_codec *st, int q_off, int qb_off, int sh_off) {
    for (int b = 0; b < 4; b++)
        for (int k = 0; k < 4; k++) {
            uint32_t v = CW(q_off + 16 * b + 4 * k);
            uint32_t s = (uint32_t)(-(int32_t)(int16_t)CH(qb_off + 8 * b + 2 * k)) & 31;
            v <<= s;
            int32_t r = (int32_t)v >> ((CW(sh_off + 4 * b) + 8) & 31);
            CW(0x4d0 + 0x40 + 16 * b + 4 * k) = (uint32_t)r;
        }
}

static void qmf_merge(trx_codec *st, int qs, int32_t a, int32_t b, int32_t *o1, int32_t *o2) {
    int p = (int16_t)CH(qs + 0x60);
    CW(qs + 4 * p) = (uint32_t)((int32_t)((uint32_t)a + (uint32_t)b) >> 4);
    CW(qs + 4 * (p + 1)) = (uint32_t)((int32_t)((uint32_t)a - (uint32_t)b) >> 4);
    p += 2; if (p == 24) p = 0;
    uint32_t ae = 0, ao = 0;
    const uint32_t *ring = &CW(qs);           /* 24 words; p is always even */
    const int split = (24 - p) / 2;           /* taps before the ring wraps */
    for (int k = 0; k < split; k++) {
        ae += ring[p + 2 * k] * (uint32_t)(int32_t)QMF_COEF[2 * k];
        ao += ring[p + 2 * k + 1] * (uint32_t)(int32_t)QMF_COEF[2 * k + 1];
    }
    for (int k = split; k < 12; k++) {
        ae += ring[p + 2 * k - 24] * (uint32_t)(int32_t)QMF_COEF[2 * k];
        ao += ring[p + 2 * k - 23] * (uint32_t)(int32_t)QMF_COEF[2 * k + 1];
    }
    CH(qs + 0x60) = (uint16_t)p;
    *o1 = (int32_t)ao >> 8;
    *o2 = (int32_t)ae >> 8;
}

static void qmf_merge4(trx_codec *st, int32_t *out, int qa, int qb, int qc) {
    const int sb = 0x4d0;
    int32_t o1, o2;
    for (int j = 0; j < 4; j++) {
        qmf_merge(st, qa, (int32_t)CW(sb + 0x40 + 4 * j), (int32_t)CW(sb + 0x50 + 4 * j), &o1, &o2);
        CW(sb + 8 * j) = (uint32_t)o1; CW(sb + 8 * j + 4) = (uint32_t)o2;
    }
    for (int j = 0; j < 4; j++) {
        qmf_merge(st, qb, (int32_t)CW(sb + 0x70 + 4 * j), (int32_t)CW(sb + 0x60 + 4 * j), &o1, &o2);
        CW(sb + 0x20 + 8 * j) = (uint32_t)o1; CW(sb + 0x20 + 8 * j + 4) = (uint32_t)o2;
    }
    for (int j = 0; j < 8; j++) {
        qmf_merge(st, qc, (int32_t)CW(sb + 4 * j), (int32_t)CW(sb + 0x20 + 4 * j), &o1, &o2);
        out[2 * j] = o1; out[2 * j + 1] = o2;
    }
}

static void decode_us(trx_codec *st, int32_t *out) {
    unpack_bits(st, 19);
    int n = (int16_t)CH(0x3a0);
    uint32_t g = CW(8);
    for (int i = 0; i < n; i++) {
        uint32_t v = CW(0xc + 4 * i);
        int32_t m = (int32_t)((v >> 1) & 0x1ff);
        int32_t s = (v & 1) ? -m : m;
        out[i] = (int32_t)(g * (uint32_t)s) >> 1;
    }
}

static void decode_eu(trx_codec *st, int32_t *out) {
    unpack_bits(st, 6);
    calc_qbits(st, 0x288, 0x8, 0x394, 24);
    unpack_bits(st, 22);
    unquantize(st, 0x18, 0x288, 0x8);
    qmf_merge4(st, out, 0x67c, 0x6e0, 0x744);
}

static void decode_st(trx_codec *st, int32_t *o1, int32_t *o2) {
    unpack_bits(st, 10);
    int16_t tot = (int16_t)CH(0x39e);
    int16_t half = (int16_t)((int16_t)(tot + (int16_t)((uint16_t)tot >> 15)) >> 1);
    calc_qbits(st, 0x290, 0x8, 0x394, half);
    calc_qbits(st, 0x2b0, 0x18, 0x394, half);
    unpack_bits(st, (int16_t)CH(0x39c));
    unquantize(st, 0x28, 0x290, 0x8);
    qmf_merge4(st, o1, 0x67c, 0x6e0, 0x744);
    if (CH(0x3aa) == 2) {
        unquantize(st, 0x68, 0x2b0, 0x18);
        qmf_merge4(st, o2, 0x550, 0x5b4, 0x618);
    }
}

static void init_us(trx_codec *st) {
    CH(0x27c) = 4; CH(0x27e) = 12; CH(0x280) = 16;
    for (int i = 0; i < 16; i++) CH(0x282 + 2 * i) = 10;
    CH(0x3a8) = 0x2de9;
    CH(0x3a0) = 16; CH(0x3a2) = 12; CH(0x3a4) = 192; CH(0x3a6) = 23;
}
static void init_eu(trx_codec *st) {
    CH(0x27c) = 4; CH(0x27e) = 12; CH(0x280) = 4; CH(0x282) = 4; CH(0x284) = 4; CH(0x286) = 4;
    for (int i = 0; i < 4; i++) CH(0x394 + 2 * i) = 2;
    CH(0x3a8) = 0x47dc;
    CH(0x3a0) = 16; CH(0x3a2) = 8; CH(0x3a4) = 128; CH(0x3a6) = 36;
}
static void init_st(trx_codec *st) {
    CH(0x27c) = 4; CH(0x27e) = 12;
    for (int i = 0; i < 8; i++) CH(0x280 + 2 * i) = 4;
    for (int i = 0; i < 4; i++) CH(0x394 + 2 * i) = 2;
    CH(0x3a0) = 16; CH(0x3a4) = 0xc0; CH(0x39c) = 42; CH(0x39e) = 36;
    int nw;
    if (CH(0x3aa) == 6) {
        for (int i = 0; i < 4; i++) { CH(0x288 + 2 * i) = 0; CH(0x394 + 2 * i) = 0; }
        CH(0x3a4) = 0x60; CH(0x39c) = 26; CH(0x39e) = 32;
        nw = 6;
    } else nw = 12;
    CH(0x3a2) = (uint16_t)nw;
    uint16_t nblk = (uint16_t)(0x1fa / ((2 * nw - 2) & 0xfffe));
    CH(0x3a6) = nblk;
    CH(0x3a8) = (uint16_t)((nblk << 9) - nblk);
}

static void init_codecs(trx_codec *st) {
    uint16_t m = CH(0x3aa);
    memset(st->b + 0x4d0, 0, 0x7b0 - 0x4d0);
    memset(st->b, 0, 0x394);
    if (m == 0) init_us(st);
    else if (m == 1) init_eu(st);
    else if (m == 2 || m == 6) init_st(st);
    CH(0x3aa) = m;
}

static void decode_chunk(trx_codec *st, int32_t *o1, int32_t *o2) {
    if (CH(0x3aa) == 0) decode_us(st, o1);
    if (CH(0x3aa) == 1) decode_eu(st, o1);
    if (CH(0x3aa) == 2) decode_st(st, o1, o2);
    if (CH(0x3aa) == 6) decode_st(st, o1, o2);
}

/* Decode one 512-byte audio sector. Returns samples per channel. */
static int zax2pcm(trx_codec *st, const uint8_t *in, int32_t *o1, int32_t *o2) {
    uint16_t hdr = be16(in);
    uint16_t mode = (hdr >> 8) & 0xf;
    if (mode >= 7) {
        int n = CH(0x3a6) * 16;
        memset(o1, 0, (size_t)n * 4); memset(o2, 0, (size_t)n * 4);
        return n;
    }
    if (CH(0x3aa) != mode) { CH(0x3aa) = mode; init_codecs(st); }
    int nblk = CH(0x3a6);
    if (nblk == 0) return 0;
    int nw = CH(0x3a2);
    const uint8_t *p = in + 6 + (int)(0x1fa - ((nblk * (nw - 1)) << 1));
    for (int b = 0; b < nblk; b++) {
        memcpy(st->b + 0x232, p, (size_t)nw * 2);
        for (int i = 0; i < nw; i++) {
            uint8_t *q = st->b + 0x230 + 2 * i; uint8_t t = q[0]; q[0] = q[1]; q[1] = t;
        }
        decode_chunk(st, o1 + 16 * b, o2 + 16 * b);
        p += 2 * nw - 2;
    }
    return nblk * 16;
}

/* ========================================== ZaxConvert's 32 kHz rate converter */

typedef struct {
    int L, T, M, wpos, rpos;
    int64_t phase;
    float *coef;
    float ring[256 + 2048];   /* sample k at [256 + k]; the last 256 also mirrored at [k - 1792] */
} zsrc;

static int zsrc_supported(uint32_t rate) {
    return rate == 48000 || rate == 44100 || rate == 48048 || rate == 96000;
}

static int zsrc_init(zsrc *s, uint32_t rate) {
    memset(s, 0, sizeof *s);
    int N, M, L;
    switch (rate) {
    case 48000: N = 0x400;  M = 0x22;  L = 0x33;  break;
    case 96000: N = 0x2000; M = 0x11;  L = 0x33;  break;
    case 44100: N = 0x4000; M = 0x140; L = 0x1b9; break;
    case 48048: N = 0x4000; M = 0x7d0; L = 0xbbb; break;
    default: return -1;
    }
    s->M = M; s->L = L;
    s->T = (int)ceil((double)(N - 1) / (double)L);
    s->coef = calloc((size_t)(L + N), sizeof(float));
    if (!s->coef) return -1;
    const double tp = 6.283185307, pi = 3.141592654;
    const double den = (double)(N - 1) + -1.0;
    for (int i = 0; i <= N - 2; i++) {
        double a1 = ((double)i * tp) / den;
        double a2 = (((double)i + (double)i) * tp) / den;
        double c1 = cos(a1), c2 = cos(a2);
        double w = mul_add(-0.5, c1, 0.42);
        w = mul_add(0.08, c2, w);
        s->coef[i] = (float)w;
    }
    const double dl = (double)L, inv = 1.0 / dl;
    const int c = N / 2 - 1;
    for (int k = 1; k <= N / 2 - 2; k++) {
        double x = (double)k * pi;
        double v = sin(inv * x) * dl / x;
        s->coef[c + k] = (float)(v * (double)s->coef[c + k]);
        s->coef[c - k] = (float)(v * (double)s->coef[c - k]);
    }
    return 0;
}

static void zsrc_free(zsrc *s) { free(s->coef); s->coef = NULL; }

static inline float mac(float acc, float c, float x) {
    if (cp__trx_fma) return fmaf(c, x, acc);
    float p = c * x; return acc + p;
}

static int32_t f2i(float v) {
    if (v != v) return 0;
    if (v >= 2147483648.0f) return cp__trx_fma ? INT32_MAX : INT32_MIN;
    if (v < -2147483648.0f) return INT32_MIN;
    return (int32_t)v;
}

/* Up to 4 outputs at once.  Each output's taps are still summed one after
 * another in the original order, so the result is bit-for-bit the same; the
 * four independent sums just let the CPU overlap their multiply-add latency.
 * The ring keeps a mirrored copy of its end in front of its start, so reading
 * back up to 256 samples never has to wrap (the longest filter has 161 taps). */
#define ZSRC_TAPS(MAC)                                                                         \
    if (nb == 4) {                                                                             \
        const float *x0 = base + rr[0], *x1 = base + rr[1], *x2 = base + rr[2], *x3 = base + rr[3]; \
        const float *c0 = s->coef + pp[0], *c1 = s->coef + pp[1], *c2 = s->coef + pp[2], *c3 = s->coef + pp[3]; \
        float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;                                     \
        for (int t = 0, k = 0; t < T; t++, k += L) {                                           \
            a0 = MAC(a0, c0[k], x0[-t]); a1 = MAC(a1, c1[k], x1[-t]);                          \
            a2 = MAC(a2, c2[k], x2[-t]); a3 = MAC(a3, c3[k], x3[-t]);                          \
        }                                                                                      \
        out[cnt] = f2i(a0); out[cnt + 1] = f2i(a1); out[cnt + 2] = f2i(a2); out[cnt + 3] = f2i(a3); \
    } else for (int o = 0; o < nb; o++) {                                                      \
        const float *x = base + rr[o], *c = s->coef + pp[o];                                   \
        float a = 0.0f;                                                                        \
        for (int t = 0, k = 0; t < T; t++, k += L) a = MAC(a, c[k], x[-t]);                    \
        out[cnt + o] = f2i(a);                                                                 \
    }
static inline float mac_fma(float acc, float c, float x) { return fmaf(c, x, acc); }
static inline float mac_mul(float acc, float c, float x) { float p = c * x; return acc + p; }

static int zsrc_process(zsrc *s, int n, const int32_t *in, int32_t *out) {
    for (int i = 0; i < n; i++) {
        int k = (s->wpos + i) & 0x7ff;
        float v = (float)in[i];
        s->ring[256 + k] = v;
        if (k >= 2048 - 256) s->ring[k - (2048 - 256)] = v;
    }
    s->wpos = (s->wpos + n) & 0x7ff;
    const float *base = s->ring + 256;
    int64_t phase = s->phase;
    int r = s->rpos;
    const int L = s->L, T = s->T, M = s->M, fused = cp__trx_fma;
    int cnt = 0;
    while (cnt < 0x800) {
        int rr[4]; int64_t pp[4]; int nb = 0, stop = 0;
        while (nb < 4 && cnt + nb < 0x800) {     /* where the next outputs read from */
            rr[nb] = r; pp[nb] = phase; nb++;
            int64_t np = phase + M, adv = np - L;
            if (adv >= 0) {
                int last = r == s->wpos;
                r = (r + 1) & 0x7ff; np = adv;
                if (last) { phase = np; stop = 1; break; }
            }
            phase = np;
        }
        if (fused) { ZSRC_TAPS(mac_fma) } else { ZSRC_TAPS(mac_mul) }
        cnt += nb;
        if (stop) break;
    }
    s->phase = phase;
    s->rpos = r;
    return cnt;
}
#undef ZSRC_TAPS

/* ===================================================== timecode helpers */

static uint64_t tc_add(uint64_t a, uint64_t b, uint32_t rate) {
    uint64_t day = (uint64_t)rate * 86400u;
    return day ? (a + b) % day : a + b;
}

static const float TRX_FPS[7] = { 23.976f, 24.0f, 25.0f, 29.97f, 29.97f, 30.0f, 30.0f };

/* "HH:MM:SS:FF" → samples since midnight (ZaxConvert's conversion). */
static int tcstr_to_spm(const char *str, uint32_t rate, int fps, uint64_t *out) {
    int h = 0, m = 0, s = 0, f = 0;
    if (!str || sscanf(str, "%d%*[:;.]%d%*[:;.]%d%*[:;.]%d", &h, &m, &s, &f) != 4) return -1;
    double fr, div;
    if (fps == 0) { fr = 24.0; div = 23.976023976023978; }
    else if (fps == 3) { fr = 30.0; div = 29.97002997002997; }
    else { fr = div = (double)TRX_FPS[(fps < 0 || fps > 6) ? 3 : fps]; }
    double secs = mul_add((double)h, 3600.0, (double)m * 60.0) + (double)s;
    double v = mul_add(secs, fr, (double)f) * (double)rate / div;
    v = v < 0.0 ? 0.5 : v + 0.5;
    *out = (uint64_t)v;
    return 0;
}

static uint64_t stored_tc_to_spm(uint64_t tc, int fps) {
    if (fps == 0 || fps == 3) return (uint64_t)((double)tc * 1001.0 / 1000.0 + 0.5);
    return tc;
}

static int std_rate(uint32_t r) {
    return r == 32000 || r == 44100 || r == 48000 || r == 88200 || r == 96000 || r == 192000;
}

static uint64_t trx_time_reference(uint64_t tc, uint32_t rate, int fps, const cp_options *o) {
    int std = std_rate(rate);
    int pd = o->pullup ? 1 : ((fps == 0 || fps == 3) && std);
    int up = pd || !std;
    int64_t t = (int64_t)tc;
    int64_t x9 = up ? (int64_t)((double)t * 1.001) : t;
    int64_t x8 = pd ? t : (int64_t)((double)x9 * 0.999000999000999);
    int64_t v = o->pulldown ? x8 : x9;
    uint64_t r = tc_add((uint64_t)v, 0, rate);
    if (o->tc_offset_ms) {
        int64_t off = (int64_t)(((double)o->tc_offset_ms / 1000.0) * (double)rate);
        r = tc_add(r, (uint64_t)off, rate);
    }
    return r;
}

/* ============================================================ BWF header */

typedef struct {
    int      nch, bits;
    uint64_t samples;        /* frames in the file */
    uint64_t tc;             /* start timecode at `rate` */
    uint32_t rate;
} trx_hdr;

static void trx_make_header(uint8_t *buf, const cp_take *t, const cp_options *o, const trx_hdr *h) {
    const char *orig = o->compat_zaxconvert ? "Zaxcom ZAXFILE" : (o->originator ? o->originator : "Card Pull");
    const char *tag  = o->compat_zaxconvert ? "ZAXFILE" : (o->history_tag ? o->history_tag : "Card Pull");
    const int pad = o->rf64 ? 36 : 0;
    const int bps = h->bits / 8;
    char *b = (char *)buf;
    memset(buf, 0, TRX_HDR);
    memcpy(buf, "RIFF\xbe\x8b\x1f\x00WAVEbext\x5a\x03\x00\x00" "BWF file    ", 32);
    memcpy(buf + 0x360, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0" "fmt \x10\0\0\0\x01\0\x02\0\x44\xac\0\0\x10\xb1\x02\0\x04\0\x10\0" "zfil\x6a\x04\0\0", 46);
    if (pad) {
        memmove(buf + 0x30, buf + 0x0c, TRX_HDR - 0x30);
        memset(buf + 0x0c, 0, 36);
    }
    const int ixml_size = 0x7f8 - pad;
    memset(buf + pad + 0x800, ' ', (size_t)ixml_size);
    memcpy(buf + pad + 0x7f8, "iXML", 4);
    wr32(buf + pad + 0x7fc, (uint32_t)ixml_size);

    char *d = b + pad + 0x14;
    char *x = b + pad + 0x800;
    static const char XHEAD[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r<BWFXML>\r<IXML_VERSION>1.27</IXML_VERSION>\r";
    memcpy(x, XHEAD, sizeof XHEAD - 1); x += sizeof XHEAD - 1;

    const int fps = t->fps_index;
    char tcs[32];
    cp_timecode_string(tcs, tc_add(h->tc, 0, h->rate), h->rate, fps, ':');
    d += sprintf(d, "dTC=%s\r\n", tcs);
    d += sprintf(d, "dUBITS=$%08X\r\n", t->userbits);
    if (t->scene[0]) { d += sprintf(d, "dSCENE=%s\r\n", t->scene); x += sprintf(x, "<SCENE>%s</SCENE>\r", t->scene); }
    if (t->take[0])  { d += sprintf(d, "dTAKE=%s\r\n", t->take);   x += sprintf(x, "<TAKE>%s</TAKE>\r", t->take); }
    if (t->note[0])  { d += sprintf(d, "dNOTE=%s\r\n", t->note);   x += sprintf(x, "<NOTE>%s</NOTE>\r", t->note); }
    x += sprintf(x, "<TAPE>%s</TAPE>\r", t->track_names[0]);
    x += sprintf(x, "<SPEED>\r");
    if (fps >= 0 && fps <= 6) {
        d += sprintf(d, "dFRAMERATE=%s\r\n", FPS_BEXT[fps]);
        x += sprintf(x, "<TIMECODE_RATE>%s</TIMECODE_RATE>\r", FPS_IXML[fps]);
    }
    x += sprintf(x, ((fps | 2) == 6) ? "<TIMECODE_FLAG>DF</TIMECODE_FLAG>\r" : "<TIMECODE_FLAG>NDF</TIMECODE_FLAG>\r");
    x += sprintf(x, "</SPEED>\r");
    x += sprintf(x, "<TRACK_LIST>\r<TRACK_COUNT>%d</TRACK_COUNT>\r", h->nch);
    int ci = (t->trx_channel >= 1 && t->trx_channel <= 100) ? t->trx_channel : 1;
    d += sprintf(d, "dTRK%d=%s\r\n", ci, t->track_names[0]);
    x += sprintf(x, "<TRACK>\r<CHANNEL_INDEX>%d</CHANNEL_INDEX>\r", ci);
    x += sprintf(x, "<INTERLEAVE_INDEX>1</INTERLEAVE_INDEX>\r");
    x += sprintf(x, "<NAME>%s</NAME>\r</TRACK>\r", t->track_names[0]);
    x += sprintf(x, "</TRACK_LIST>\r");

    snprintf(b + pad + 0x114, 32, "%s", orig);

    int year, mon, day;
    int hour = (int)((t->time_raw >> 24) & 0x1f), min = (int)((t->time_raw >> 16) & 0x3f), sec = (int)((t->time_raw >> 8) & 0x3f);
    if (!ub_date(t->userbits, o->compat_ub_date_bug, &year, &mon, &day)) {
        year = (int)((t->date_raw >> 16) & 0x1fff); mon = (int)((t->date_raw >> 8) & 0xf); day = (int)(t->date_raw & 0x1f);
    }
    sprintf(b + pad + 0x154, "%04d-%02d-%02d%02d-%02d-%02d", year, mon, day, hour, min, sec);
    const char *ctype = h->bits == 32 ? "FLOAT" : "PCM";
    sprintf(b + pad + 0x26e, "A=%s,F=%d,W=%d,M=%d,T=%s\r\n", ctype, (int)h->rate, h->bits, h->nch, tag);

    uint64_t tref = trx_time_reference(h->tc, h->rate, fps, o);

    x += sprintf(x, "<FILE_SET>\r");
    x += sprintf(x, "<TOTAL_FILES>%d</TOTAL_FILES>\r", 1);
    x += sprintf(x, "<FAMILY_NAME>%s%03d_%s_%s</FAMILY_NAME>\r", t->folder_name, t->slot, t->scene, t->take);
    x += sprintf(x, "<FAMILY_UID>%s%03d_0x%08X_0x%08X_0x%08X</FAMILY_UID>\r", t->folder_name, t->slot,
                 (uint32_t)h->tc, (uint32_t)tref, t->uid3);
    x += sprintf(x, "</FILE_SET>\r<BEXT>\r");
    x += sprintf(x, "<BWF_ORIGINATOR>%s</BWF_ORIGINATOR>\r", orig);
    x += sprintf(x, "<BWF_ORIGINATION_DATE>%04d-%02d-%02d</BWF_ORIGINATION_DATE>\r", year, mon, day);
    x += sprintf(x, "<BWF_ORIGINATION_TIME>%02d-%02d-%02d</BWF_ORIGINATION_TIME>\r", hour, min, sec);
    x += sprintf(x, "<BWF_TIME_REFERENCE_LOW>%u</BWF_TIME_REFERENCE_LOW>\r", (uint32_t)tref);
    x += sprintf(x, "<BWF_TIME_REFERENCE_HIGH>%u</BWF_TIME_REFERENCE_HIGH>\r", (uint32_t)((tref >> 32) & 0xffffff));
    x += sprintf(x, "<BWF_VERSION>1.0</BWF_VERSION>\r");
    x += sprintf(x, "<BWF_CODING_HISTORY>A=%s,F=%d,W=%d,M=%d,T=%s</BWF_CODING_HISTORY>\r", ctype, (int)h->rate, h->bits, h->nch, tag);
    x += sprintf(x, "</BEXT>\r</BWFXML>\r");
    *x = ' ';

    wr32(buf + pad + 0x166, (uint32_t)tref);
    buf[pad + 0x16a] = (uint8_t)(tref >> 32);

    memcpy(buf + 0xff8, "data", 4);
    uint32_t rate = h->rate;
    if (o->force48k) {
        if (rate == 48048 || rate == 47952) rate = 48000;
        else if (rate == 96096 || rate == 95904) rate = 96000;
    }
    uint8_t *fmt = buf + pad + 0x376;
    wr16(fmt + 0, h->bits == 32 ? 3 : 1);
    wr16(fmt + 2, (uint32_t)h->nch);
    wr32(fmt + 4, rate);
    wr32(fmt + 8, (uint32_t)(h->nch * bps) * h->rate);
    wr16(fmt + 12, (uint32_t)(h->nch * bps));
    wr16(fmt + 14, (uint32_t)h->bits);

    uint64_t data = h->samples * (uint64_t)bps * (uint64_t)h->nch;
    if (o->rf64) {
        memcpy(buf, "RF64\xff\xff\xff\xff" "WAVEds64", 16);
        wr32(buf + 0x10, 0x1c);
        wr64(buf + 0x14, data + TRX_HDR - 8);
        wr64(buf + 0x1c, data);
        wr64(buf + 0x24, h->samples);
        wr32(buf + 0x2c, 0);
        wr32(buf + 0xffc, 0xffffffffu);
    } else {
        wr32(buf + 0xffc, (uint32_t)data);
        wr32(buf + 4, (uint32_t)data + 0xff8);
    }
}

/* ============================================================ conversion */

/* "UUUUUUUU_HHMMSS_NAME_###.WAV" — ZaxConvert's transmitter file name. */
static void trx_fname(char *dst, size_t n, const cp_take *t, uint32_t tc32, uint32_t ub, const char *ext) {
    char tcs[32];
    cp_timecode_string(tcs, tc_add(tc32, 0, t->sample_rate), t->sample_rate, t->fps_index, ':');
    char hms[7] = { tcs[0], tcs[1], tcs[3], tcs[4], tcs[6], tcs[7], 0 };
    snprintf(dst, n, "%08X_%s_%s_%03d%s", ub, hms, t->track_names[0], t->slot, ext);
}

void cp__trx_report_name(char *dst, size_t n, const cp_take *t, const cp_options *o) {
    trx_fname(dst, n, t, (uint32_t)t->tc_samples, t->userbits, cp__ext(o));
}

typedef struct {
    FILE    *f;
    uint64_t frames;         /* frames written to this file */
    uint64_t bytes;
    uint64_t tc;             /* stream timecode (32 kHz) of the file start */
    uint64_t skip;           /* 32 kHz samples skipped at the start (timecode range) */
    char     path[1400];
    cp_enc  *enc;            /* MP3/AAC instead of WAV */
} trx_out;

static int trx_close(trx_out *w, const cp_take *t, const cp_options *o, int nch, uint32_t rate, uint8_t *hdr) {
    if (w->enc) { int r = cp__enc_close(w->enc, 1); w->enc = NULL; return r; }
    if (!w->f) return 0;
    trx_hdr h = { nch, o->bits, w->frames, (w->tc + w->skip) * rate / t->sample_rate, rate };
    trx_make_header(hdr, t, o, &h);
    int ok = cp_fseek(w->f, 0, SEEK_SET) == 0 && fwrite(hdr, 1, TRX_HDR, w->f) == TRX_HDR;
    ok = (fclose(w->f) == 0) && ok;
    w->f = NULL;
    return ok ? 0 : -1;
}

static int trx_open_file(trx_out *w, const char *dir, const cp_take *t, uint32_t tc32, uint32_t ub, uint8_t *hdr,
                         const cp_options *o, uint32_t enc_rate, int nch, char *err, size_t errlen) {
    char name[256];
    trx_fname(name, sizeof name, t, tc32, ub, cp__ext(o));
    snprintf(w->path, sizeof w->path, "%s/%s", dir, name);
    w->frames = 0; w->bytes = 0;
    if (o->format != CP_FORMAT_WAV) {
        char title[256]; snprintf(title, sizeof title, "%s", name);
        char *dot = strrchr(title, '.'); if (dot) *dot = 0;
        w->enc = cp__enc_open(w->path, o, enc_rate, nch, t, title, t->track_names[0], err, errlen);
        return w->enc ? 0 : -1;
    }
    w->f = fopen(w->path, "w+b");
    if (!w->f) { seterr(err, errlen, "can't create %s", w->path); return -1; }
    memset(hdr, 0, TRX_HDR);
    if (fwrite(hdr, 1, TRX_HDR, w->f) != TRX_HDR) { seterr(err, errlen, "write failed (disk full?)%s", NULL); return -1; }
    w->frames = 0; w->bytes = 0;
    return 0;
}

/* ZaxConvert scales by the float nearest 1.192093e-7 (one ulp above 2^-23). */
static const union { uint32_t u; float f; } TRX_SCALE_U = { 0x34000001u };
#define TRX_FLOAT_SCALE (TRX_SCALE_U.f)

static void pack24(uint8_t *dst, int stride, const int32_t *src, int n, int bits) {
    for (int i = 0; i < n; i++, dst += stride) {
        uint32_t v = (uint32_t)src[i];
        if (bits == 16) { uint32_t s = v >> 8; dst[0] = (uint8_t)s; dst[1] = (uint8_t)(s >> 8); }
        else if (bits == 24) { dst[0] = (uint8_t)v; dst[1] = (uint8_t)(v >> 8); dst[2] = (uint8_t)(v >> 16); }
        else { float f = (float)src[i] * TRX_FLOAT_SCALE; memcpy(dst, &f, 4); }
    }
}

int cp__trx_convert(cp_card *c, const cp_take *t, const cp_options *o,
                    cp_progress_fn progress, void *ctx, char *err, size_t errlen) {
    if (o->bits != 16 && o->bits != 24 && o->bits != 32) { seterr(err, errlen, "unsupported bit depth%s", NULL); return -1; }
    { const char *e = getenv("CARDPULL_TRX_FMA"); if (e && *e) cp__trx_fma = atoi(e) != 0; }   /* testing */
    const uint32_t in_rate = t->sample_rate ? t->sample_rate : 32000;
    uint32_t out_rate = o->out_rate ? o->out_rate : 48000;
    const int comp = o->format != CP_FORMAT_WAV;
    if (comp && out_rate != 32000 && out_rate != 44100 && out_rate != 48000 && out_rate != 48048) out_rate = 48000;
    uint32_t enc_rate = out_rate == 48048 ? 48000 : out_rate;
    const int fps = t->fps_index;
    int64_t W = c->trx_wrap;

    /* Timecode range. */
    int ranged = (o->tc_start && o->tc_start[0]) || (o->tc_end && o->tc_end[0]);
    uint64_t tcs = 0, tce = 17280000000ull;
    if (o->tc_start && o->tc_start[0] && tcstr_to_spm(o->tc_start, in_rate, fps, &tcs)) { seterr(err, errlen, "bad start timecode '%s'", o->tc_start); return -1; }
    if (o->tc_end && o->tc_end[0] && tcstr_to_spm(o->tc_end, in_rate, fps, &tce)) { seterr(err, errlen, "bad end timecode '%s'", o->tc_end); return -1; }
    uint64_t tc0 = ranged ? stored_tc_to_spm(t->tc_samples, fps) : t->tc_samples;
    uint64_t tend = tc0 + t->samples;
    if ((int64_t)tcs > (int64_t)tend || (int64_t)tce < (int64_t)tc0) return 0;
    int64_t start = (int64_t)t->start_lba, size = (int64_t)t->size_lba;
    uint64_t skip = 0;
    const int64_t grp = c->trx_group, bpg = t->trx_blk_group ? t->trx_blk_group : 25550;
    if ((int64_t)tcs >= (int64_t)tc0) {
        tcs += 384;
        skip = tcs - tc0;
        int64_t secs = ((int64_t)skip / 16) * grp / bpg;
        start = wrap_lba(c, start + secs);
        size -= secs;
    }
    int64_t over = (int64_t)tend - (int64_t)tce;
    if (over >= 0) size -= (over / 16) * grp / bpg;
    if (size < 11) return 0;

    int64_t lba = skip_dir_sector(c, start);
    uint8_t sec[SECTOR + 2] = {0};        /* zax2pcm reads 2 bytes past the sector */
    if (read_audio(c, (uint64_t)lba, 1, sec) != 1) { seterr(err, errlen, "can't read transmitter audio (card files missing?)%s", NULL); return -1; }
    int stereo = (be16(sec) & 0xf00) == 0x200;
    cp_take tt = *t;
    if (stereo) { tt.ntracks = 2; tt.track_mask = 3; }
    const int nch = stereo ? 2 : 1;
    const int bps = o->bits / 8, frame = bps * nch;

    uint32_t tc32 = 0, ub = t->userbits;
    tc_from_stream(c, lba, &tc32, &ub);

    char dir[1100];
    snprintf(dir, sizeof dir, "%s/%s", o->out_dir ? o->out_dir : ".", t->folder_name);
    if (mkdir_p(dir) != 0) { seterr(err, errlen, "can't create folder %s", dir); return -1; }
    {
        char name[256], path[1400];
        trx_fname(name, sizeof name, &tt, tc32, ub, cp__ext(o));
        snprintf(path, sizeof path, "%s/%s", dir, name);
        cp_stat_t stt;
        if (o->skip_existing && cp_stat(path, &stt) == 0) return 0;
    }

    uint8_t *hdr = calloc(1, TRX_HDR);
    int32_t *pcm1 = calloc(0x1000, 4), *pcm2 = calloc(0x1000, 4), *out1 = calloc(0x1000, 4), *out2 = calloc(0x1000, 4);
    uint8_t *pack = malloc((size_t)0x1000 * 8);
    trx_codec *st = calloc(1, sizeof *st);
    zsrc *src1 = NULL, *src2 = NULL;
    trx_out w; memset(&w, 0, sizeof w);
    int files = 0, rc = -1;
    if (!hdr || !pcm1 || !pcm2 || !out1 || !out2 || !pack || !st) { seterr(err, errlen, "out of memory%s", NULL); goto done; }
    int use_src = out_rate != in_rate;
    if (use_src && !zsrc_supported(out_rate)) { seterr(err, errlen, "transmitter audio converts to 44.1, 48, 48.048 or 96 kHz only%s", NULL); goto done; }
    if (use_src) {
        src1 = calloc(1, sizeof *src1); src2 = calloc(1, sizeof *src2);
        if (!src1 || !src2 || zsrc_init(src1, out_rate) || zsrc_init(src2, out_rate)) { seterr(err, errlen, "out of memory%s", NULL); goto done; }
    }
    init_codecs(st);

    uint64_t maxb = o->max_file_bytes ? o->max_file_bytes : CP_SIZE_4GB;
    if (trx_open_file(&w, dir, &tt, tc32, ub, hdr, o, enc_rate, nch, err, errlen)) goto done;
    files++;
    w.tc = t->tc_samples; w.skip = skip;

    int64_t budget = size - 16, cnt = 0;
    while (cnt < budget) {
        int64_t rel = lba - (int64_t)c->audio_base;
        if ((rel % grp) == 0) {
            /* segment copy: start a new file here once this one is full */
            if (!o->rf64 && !comp && w.bytes >= maxb) {
                if (trx_close(&w, &tt, o, nch, out_rate, hdr)) { seterr(err, errlen, "write failed (disk full?)%s", NULL); goto done; }
                uint32_t ntc = 0, nub = ub;
                if (!tc_from_stream(c, lba, &ntc, &nub)) break;
                if (trx_open_file(&w, dir, &tt, ntc, nub, hdr, o, enc_rate, nch, err, errlen)) goto done;
                files++;
                w.tc = ntc; w.skip = 0;
            }
            lba = wrap_lba(c, lba + 1);
            cnt++;
        }
        if (read_audio(c, (uint64_t)lba, 1, sec) != 1) break;
        int n = zax2pcm(st, sec, pcm1, pcm2), m;
        const int32_t *a = pcm1, *b = pcm2;
        if (!use_src) m = n;
        else {
            m = zsrc_process(src1, n, pcm1, out1);
            if (CH(0x3aa) == 2) m = zsrc_process(src2, n, pcm2, out2);
            a = out1; b = out2;
        }
        if (m > 0 && w.enc) {
            int32_t *lj = (int32_t *)(void *)pack;        /* left-justified, interleaved */
            for (int i = 0; i < m; i++) {
                lj[i * nch] = (int32_t)((uint32_t)a[i] << 8);
                if (stereo) lj[i * nch + 1] = (int32_t)((uint32_t)b[i] << 8);
            }
            if (cp__enc_write(w.enc, lj, nch, 0, (size_t)m)) { seterr(err, errlen, "encoding failed (disk full?)%s", NULL); goto done; }
            w.frames += (uint64_t)m;
        } else if (m > 0) {
            pack24(pack, frame, a, m, o->bits);
            if (stereo) pack24(pack + bps, frame, b, m, o->bits);
            size_t nb = (size_t)m * (size_t)frame;
            if (fwrite(pack, 1, nb, w.f) != nb) { seterr(err, errlen, "write failed (disk full?)%s", NULL); goto done; }
            w.bytes += nb; w.frames += (uint64_t)m;
        }
        lba = wrap_lba(c, lba + 1);
        cnt++;
        if (progress && (cnt & 255) == 0 && progress(ctx, (uint64_t)cnt, (uint64_t)budget, t->track_names[0])) {
            seterr(err, errlen, "cancelled%s", NULL); goto done;
        }
    }
    (void)W;
    if (trx_close(&w, &tt, o, nch, out_rate, hdr)) { seterr(err, errlen, "write failed (disk full?)%s", NULL); goto done; }
    if (progress) progress(ctx, (uint64_t)budget, (uint64_t)budget, t->track_names[0]);
    rc = files;
done:
    if (w.f) { fclose(w.f); remove(w.path); }
    if (w.enc) { cp__enc_close(w.enc, 0); remove(w.path); }
    if (src1) { zsrc_free(src1); free(src1); }
    if (src2) { zsrc_free(src2); free(src2); }
    free(hdr); free(pcm1); free(pcm2); free(out1); free(out2); free(pack); free(st);
    return rc;
}

/* ======================================================== sequential reader */
/* Decoded 32 kHz samples of a transmitter take, from any sample position.
   Used by conform. Positions count real samples from the take's first audio
   sector (sector timecodes advance 799.2 per 800 samples at 23.976). */

struct cp_trx_reader {
    cp_card *c;
    cp_take  t;
    trx_codec st;
    int64_t  rel0;          /* first sector of the take, relative to the audio base */
    int64_t  asec;          /* next audio sector index to decode */
    int      spb;           /* samples per audio sector */
    int64_t  pos;           /* sample index of buf[bi] */
    int32_t  b1[0x1000], b2[0x1000];
    int      bn, bi;
};

static int64_t trx_audio_lba(const cp_trx_reader *r, int64_t a) {
    int64_t g0 = r->rel0 / 512, o0 = r->rel0 % 512;
    if (o0 == 0) o0 = 1;
    int64_t idx = (o0 - 1) + a;
    int64_t rel = (g0 + idx / 511) * 512 + 1 + idx % 511;
    return wrap_lba(r->c, rel + (int64_t)r->c->audio_base);
}

static int trx_reader_fill(cp_trx_reader *r) {
    uint8_t sec[SECTOR + 2] = {0};        /* zax2pcm reads 2 bytes past the sector */
    if (read_audio(r->c, (uint64_t)trx_audio_lba(r, r->asec), 1, sec) != 1) return 0;
    r->bn = zax2pcm(&r->st, sec, r->b1, r->b2);
    r->bi = 0;
    r->asec++;
    return r->bn;
}

cp_trx_reader *cp__trx_reader_open(cp_card *c, const cp_take *t, int64_t start) {
    cp_trx_reader *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->c = c; r->t = *t;
    r->rel0 = (int64_t)t->start_lba - (int64_t)c->audio_base;
    r->spb = (t->trx_blk_sector ? t->trx_blk_sector : 50) * 16;
    init_codecs(&r->st);
    if (start < 0) start = 0;
    int64_t a = start / r->spb, warm = a >= 4 ? 4 : a;   /* let the filter banks settle */
    r->asec = a - warm;
    for (int64_t i = 0; i < warm; i++) trx_reader_fill(r);
    if (!trx_reader_fill(r)) { r->bn = 0; }
    r->pos = a * r->spb;
    int skip = (int)(start - r->pos);
    if (skip > r->bn) skip = r->bn;
    r->bi = skip; r->pos += skip;
    return r;
}

/* Reads up to n samples per channel (ch2 may be NULL). Returns samples read. */
int cp__trx_reader_read(cp_trx_reader *r, float *ch1, float *ch2, int n) {
    int got = 0;
    while (got < n && (uint64_t)r->pos < r->t.samples) {
        if (r->bi >= r->bn && !trx_reader_fill(r)) break;
        int k = r->bn - r->bi;
        if (k > n - got) k = n - got;
        if ((uint64_t)(r->pos + k) > r->t.samples) k = (int)(r->t.samples - (uint64_t)r->pos);
        for (int i = 0; i < k; i++) {
            ch1[got + i] = (float)r->b1[r->bi + i];
            if (ch2) ch2[got + i] = (float)r->b2[r->bi + i];
        }
        r->bi += k; r->pos += k; got += k;
    }
    return got;
}

int64_t cp__trx_reader_pos(const cp_trx_reader *r) { return r->pos; }
void cp__trx_reader_close(cp_trx_reader *r) { free(r); }

/* Start of a transmitter take in real seconds since midnight (pull-down applied
   the way ZaxConvert's time reference does). */
double cp__trx_start_seconds(const cp_take *t) {
    double tc = (double)t->tc_samples, rate = t->sample_rate ? (double)t->sample_rate : 32000.0;
    if ((t->fps_index == 0 || t->fps_index == 3) && std_rate(t->sample_rate)) tc *= 1.001;
    return tc / rate;
}
