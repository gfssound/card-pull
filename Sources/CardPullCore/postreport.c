/* Post report: one report for post production after a Conform run, from the run's
   ConformReport.csv files and the conformed WAVs' own metadata (the sound report's columns
   plus the conform's), as CSV and PDF, with a write-up of the transmitter-card workflow
   (in the report and/or as its own PDF). Also: putting the run's other reports away. */
#include "cp_internal.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdarg.h>
#include <math.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ------------------------------------------------------------------ columns */

typedef struct { const char *id, *label, *desc; int group, on; } pcol;   /* group 0 sound report, 1 conform */
static const pcol COLS[] = {
    { "fileid",     "FileID",           "Row number",                                   0, 1 },
    { "file",       "FileName",         "Conformed file (the recorder file if none)",   0, 1 },
    { "tracks",     "Tracks",           "Number of tracks",                             0, 1 },
    { "fps",        "FrameRate",        "Timecode frame rate",                          0, 1 },
    { "tc",         "TimeCode",         "Start timecode",                               0, 1 },
    { "tcend",      "EndTimeCode",      "End timecode",                                 0, 0 },
    { "ub",         "UserBits",         "User bits (the date)",                         0, 1 },
    { "dur",        "Duration",         "Length, HH:MM:SS",                             0, 1 },
    { "rate",       "SampleRate",       "Sample rate",                                  0, 1 },
    { "bits",       "BitDepth",         "Bit depth",                                    0, 0 },
    { "scene",      "Scene",            "Scene",                                        0, 1 },
    { "take",       "Take",             "Take",                                         0, 1 },
    { "note",       "Note",             "Note",                                         0, 1 },
    { "tape",       "Tape",             "Tape / roll name",                             0, 0 },
    { "date",       "Date",             "Recording date",                               0, 0 },
    { "tracknames", "TrackNames",       "Track names (Track1, Track2… in the CSV)",     0, 1 },
    { "recfile",    "RecorderFile",     "Recorder file it was made from",               1, 0 },
    { "recpath",    "RecorderPath",     "Where that recorder file is",                  1, 0 },
    { "folder",     "Folder",           "Folder the conformed file is in",              1, 0 },
    { "tx",         "Transmitters",     "Transmitters conformed into the file",         1, 1 },
    { "txtake",     "TransmitterTakes", "Transmitter take numbers",                     1, 0 },
    { "matched",    "MatchedTracks",    "Recorder track each transmitter matched",      1, 1 },
    { "corr",       "Correlation",      "How closely each match fit (0–1)",             1, 0 },
    { "latency",    "LatencyMs",        "Wireless latency removed, start → end (ms)",   1, 1 },
    { "drift",      "DriftPpm",         "Transmitter clock drift corrected (ppm)",      1, 1 },
    { "gain",       "GainDb",           "Level change applied (Replace a Track)",       1, 0 },
    { "method",     "Method",           "How the latency was measured",                 1, 0 },
    { "notes",      "ConformNotes",     "Notes (e.g. no transmitter at that timecode)", 1, 1 },
};
#define NCOLS ((int)(sizeof COLS / sizeof COLS[0]))

int cp_post_column_count(void) { return NCOLS; }
const char *cp_post_column_id(int i) { return i >= 0 && i < NCOLS ? COLS[i].id : ""; }
const char *cp_post_column_label(int i) { return i >= 0 && i < NCOLS ? COLS[i].label : ""; }
const char *cp_post_column_desc(int i) { return i >= 0 && i < NCOLS ? COLS[i].desc : ""; }
int cp_post_column_group(int i) { return i >= 0 && i < NCOLS ? COLS[i].group : 0; }
int cp_post_column_default(int i) { return i >= 0 && i < NCOLS ? COLS[i].on : 0; }

void cp_post_report_options_default(cp_post_report_options *o) {
    memset(o, 0, sizeof *o);
    o->csv = 1; o->pdf = 1; o->workflow_in_report = 1; o->workflow_file = 1;
    o->mode = CP_CONFORM_ADD_TRACKS; o->auto_align = 1;
}

/* ------------------------------------------------------------- small helpers */

typedef struct { char *p; size_t n, cap; } sbuf;
static void sb_put(sbuf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap * 2 : 4096; while (c < b->n + n + 1) c *= 2;
        char *q = realloc(b->p, c); if (!q) return; b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void sb_printf(sbuf *b, const char *fmt, ...) {
    char tmp[4096]; va_list ap; va_start(ap, fmt);
    int k = vsnprintf(tmp, sizeof tmp, fmt, ap); va_end(ap);
    if (k > 0) sb_put(b, tmp, (size_t)k < sizeof tmp ? (size_t)k : sizeof tmp - 1);
}

static void field(const char *line, int want, char *out, size_t n) {
    int col = 0, q = 0; size_t k = 0; out[0] = 0;
    for (const char *p = line; *p && *p != '\n' && *p != '\r'; p++) {
        if (*p == '"') { if (q && p[1] == '"') { if (col == want && k + 1 < n) out[k++] = '"'; p++; } else q = !q; continue; }
        if (*p == ',' && !q) { if (col == want) break; col++; continue; }
        if (col == want && k + 1 < n) out[k++] = *p;
    }
    out[k] = 0;
    while (k && isspace((unsigned char)out[k - 1])) out[--k] = 0;
}

static void join(char *dst, size_t n, const char *add) {        /* "a; b", skipping repeats */
    if (!add[0]) return;
    size_t al = strlen(add);
    for (const char *p = dst; (p = strstr(p, add)); p += al)
        if ((p == dst || (p >= dst + 2 && p[-2] == ';')) && (p[al] == 0 || p[al] == ';')) return;
    size_t l = strlen(dst);
    snprintf(dst + l, n - l, "%s%s", l ? "; " : "", add);
}

static const char *base_name(const char *p) {
    const char *s = strrchr(p, '/');
#ifdef _WIN32
    const char *t = strrchr(p, '\\'); if (t > s) s = t;
#endif
    return s ? s + 1 : p;
}

/* ------------------------------------------------------------------ the rows */

typedef struct {
    char key[1300];            /* recorder path, or the output file for Merge */
    char recfile[256], recpath[1024], outfile[256], folder[256], outpath[1400];
    char tx[256], txtake[128], matched[256], corr[128], latency[256], drift[128], gain[128], method[128], notes[512];
    int  has_info;
    cp_wav_info info;
} prow;

typedef struct {                /* per transmitter, for the workflow */
    char unit[64];
    int files, other;           /* other: another recorder, lined up by timecode */
    double lat_min, lat_max, drift_min, drift_max;
    int nlat, ndrift;
} txsum;

typedef struct {
    prow  *r; int n, cap;
    txsum  t[64]; int nt;
    char   folders[16][256]; int nfolders;
    int    written, unmatched;
} pdata;

static prow *row_for(pdata *d, const char *key) {
    for (int i = 0; i < d->n; i++) if (!strcmp(d->r[i].key, key)) return &d->r[i];
    if (d->n == d->cap) {
        int c = d->cap ? d->cap * 2 : 64;
        prow *q = realloc(d->r, (size_t)c * sizeof *q); if (!q) return NULL;
        d->r = q; d->cap = c;
    }
    prow *r = &d->r[d->n++]; memset(r, 0, sizeof *r);
    snprintf(r->key, sizeof r->key, "%s", key);
    return r;
}

static txsum *tx_for(pdata *d, const char *unit) {
    for (int i = 0; i < d->nt; i++) if (!strcmp(d->t[i].unit, unit)) return &d->t[i];
    if (d->nt == 64) return NULL;
    txsum *t = &d->t[d->nt++]; memset(t, 0, sizeof *t);
    snprintf(t->unit, sizeof t->unit, "%s", unit);
    return t;
}

static int load_dir(pdata *d, const char *dir) {
    char path[1200]; snprintf(path, sizeof path, "%s/ConformReport.csv", dir);
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(path, sizeof path, "%s/.ConformReport.csv", dir); f = fopen(path, "r"); }
    if (!f) return 0;
    const char *folder = base_name(dir);
    if (d->nfolders < 16) snprintf(d->folders[d->nfolders++], sizeof d->folders[0], "%s", folder);
    char line[8192];
    if (!fgets(line, sizeof line, f)) { fclose(f); return 0; }          /* header */
    while (fgets(line, sizeof line, f)) {
        char rec[256], out[256], tx[64], take[32], match[64], corr[32], l0[32], l1[32], dr[32], gain[32], notes[256], rpath[1024], meth[64];
        field(line, 0, rec, sizeof rec);   field(line, 1, out, sizeof out); field(line, 2, tx, sizeof tx);
        field(line, 3, take, sizeof take); field(line, 4, match, sizeof match); field(line, 5, corr, sizeof corr);
        field(line, 6, l0, sizeof l0);     field(line, 7, l1, sizeof l1);   field(line, 8, dr, sizeof dr);
        field(line, 9, gain, sizeof gain); field(line, 10, notes, sizeof notes); field(line, 11, rpath, sizeof rpath);
        field(line, 12, meth, sizeof meth);
        {   /* a mono conform: the row's own file in OutputFile, the set in OutputFiles; name the set by its first file */
            char outs[4096]; field(line, 13, outs, sizeof outs);
            if (out[0] && outs[0]) { char *sc = strchr(outs, ';'); if (sc) *sc = 0; snprintf(out, sizeof out, "%.255s", outs); }
        }
        if (!rec[0] && !out[0]) continue;
        if (!strcmp(dr, "-0.00")) snprintf(dr, sizeof dr, "0.00");         /* a zero that rounded from below */
        char key[1300];
        if (rpath[0]) snprintf(key, sizeof key, "%s", rpath);
        else snprintf(key, sizeof key, "%s/%s", dir, out[0] ? out : rec);
        prow *r = row_for(d, key);
        if (!r) break;
        if (!r->recfile[0] && rpath[0]) snprintf(r->recfile, sizeof r->recfile, "%s", rec);
        if (!r->recpath[0]) snprintf(r->recpath, sizeof r->recpath, "%s", rpath);
        if (out[0] && !r->outfile[0]) {
            snprintf(r->outfile, sizeof r->outfile, "%s", out);
            snprintf(r->folder, sizeof r->folder, "%s", folder);
            snprintf(r->outpath, sizeof r->outpath, "%s/%s", dir, out);
        }
        join(r->tx, sizeof r->tx, tx);
        join(r->txtake, sizeof r->txtake, take);
        if (match[0]) { char m[160]; snprintf(m, sizeof m, "%s → %s", tx, match); join(r->matched, sizeof r->matched, m); }
        if (corr[0]) join(r->corr, sizeof r->corr, corr);
        if (l0[0] && tx[0]) {
            char m[160];
            if (l1[0] && strcmp(l0, l1)) snprintf(m, sizeof m, "%s %s → %s", tx, l0, l1);
            else snprintf(m, sizeof m, "%s %s", tx, l0);
            join(r->latency, sizeof r->latency, m);
        }
        if (dr[0] && tx[0]) { char m[96]; snprintf(m, sizeof m, "%s %s", tx, dr); join(r->drift, sizeof r->drift, m); }
        if (gain[0] && tx[0]) { char m[96]; snprintf(m, sizeof m, "%s %s", tx, gain); join(r->gain, sizeof r->gain, m); }
        join(r->method, sizeof r->method, meth);
        join(r->notes, sizeof r->notes, notes);
        if (tx[0] && out[0]) {
            txsum *t = tx_for(d, tx);
            if (t && !strcmp(meth, "timecode")) { t->other = 1; t->files++; }
            else if (t) {
                t->files++;
                if (l0[0] && strcmp(l0, "0.000")) {
                    double a = atof(l0), b = l1[0] ? atof(l1) : a;
                    double lo = a < b ? a : b, hi = a < b ? b : a;
                    if (!t->nlat || lo < t->lat_min) t->lat_min = lo;
                    if (!t->nlat || hi > t->lat_max) t->lat_max = hi;
                    t->nlat++;
                }
                if (dr[0]) {
                    double v = atof(dr); if (fabs(v) < 0.005) v = 0;
                    if (!t->ndrift || v < t->drift_min) t->drift_min = v;
                    if (!t->ndrift || v > t->drift_max) t->drift_max = v;
                    t->ndrift++;
                }
            }
        }
    }
    fclose(f);
    return 1;
}

static void fill_info(pdata *d) {
    for (int i = 0; i < d->n; i++) {
        prow *r = &d->r[i]; char e[160];
        if (r->outpath[0] && !cp_wav_info_read(r->outpath, &r->info, e, sizeof e)) r->has_info = 1;
        else if (r->recpath[0] && !cp_wav_info_read(r->recpath, &r->info, e, sizeof e)) r->has_info = 1;
        if (r->outfile[0]) d->written++; else d->unmatched++;
    }
}

static int row_cmp(const void *a, const void *b) {
    const prow *x = a, *y = b;
    if (x->has_info && y->has_info) {
        if (x->info.userbits != y->info.userbits) return x->info.userbits < y->info.userbits ? -1 : 1;
        if (x->info.tc_samples != y->info.tc_samples) return x->info.tc_samples < y->info.tc_samples ? -1 : 1;
    }
    const char *p = x->outfile[0] ? x->outfile : x->recfile, *q = y->outfile[0] ? y->outfile : y->recfile;
    return strcmp(p, q);
}

/* The text of one cell. Track names come back joined ("MIX01, BOOM01"); the CSV splits them. */
static void cell(const prow *r, int row, const char *id, char *o, size_t n) {
    const cp_wav_info *w = r->has_info ? &r->info : NULL;
    o[0] = 0;
    if (!strcmp(id, "fileid")) snprintf(o, n, "%d", row + 1);
    else if (!strcmp(id, "file")) snprintf(o, n, "%s", r->outfile[0] ? r->outfile : r->recfile[0] ? r->recfile : base_name(r->key));
    else if (!strcmp(id, "recfile")) snprintf(o, n, "%s", r->recfile);
    else if (!strcmp(id, "recpath")) snprintf(o, n, "%s", r->recpath);
    else if (!strcmp(id, "folder")) snprintf(o, n, "%s", r->folder);
    else if (!strcmp(id, "tx")) snprintf(o, n, "%s", r->tx);
    else if (!strcmp(id, "txtake")) snprintf(o, n, "%s", r->txtake);
    else if (!strcmp(id, "matched")) snprintf(o, n, "%s", r->matched);
    else if (!strcmp(id, "corr")) snprintf(o, n, "%s", r->corr);
    else if (!strcmp(id, "latency")) snprintf(o, n, "%s", r->latency);
    else if (!strcmp(id, "drift")) snprintf(o, n, "%s", r->drift);
    else if (!strcmp(id, "gain")) snprintf(o, n, "%s", r->gain);
    else if (!strcmp(id, "method")) snprintf(o, n, "%s", r->method);
    else if (!strcmp(id, "notes")) snprintf(o, n, "%s", r->notes);
    else if (!w) return;
    else if (!strcmp(id, "tracks")) snprintf(o, n, "%d", w->channels);
    else if (!strcmp(id, "fps")) snprintf(o, n, "%s", w->fps_index >= 0 ? cp_fps_label(w->fps_index) : "");
    else if (!strcmp(id, "tc") || !strcmp(id, "tcend")) {
        if (w->fps_index < 0) return;
        uint64_t s = w->tc_samples;
        if (!strcmp(id, "tcend")) {
            double k = w->tref ? (double)w->tc_samples / (double)w->tref : 1.0;
            s += (uint64_t)((double)w->frames * k);
        }
        char tc[24]; cp_timecode_string(tc, s, w->rate, w->fps_index, ':'); snprintf(o, n, "%s", tc);
    }
    else if (!strcmp(id, "ub")) { if (w->has_ub) snprintf(o, n, "%08X", w->userbits); }
    else if (!strcmp(id, "dur")) {
        uint64_t s = w->rate ? w->frames / w->rate : 0;
        snprintf(o, n, "%02u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    }
    else if (!strcmp(id, "rate")) snprintf(o, n, "%u", (unsigned)w->rate);
    else if (!strcmp(id, "bits")) snprintf(o, n, "%d", w->bits);
    else if (!strcmp(id, "scene")) snprintf(o, n, "%s", w->scene);
    else if (!strcmp(id, "take")) snprintf(o, n, "%s", w->take);
    else if (!strcmp(id, "note")) snprintf(o, n, "%s", w->note);
    else if (!strcmp(id, "tape")) snprintf(o, n, "%s", w->tape);
    else if (!strcmp(id, "date")) snprintf(o, n, "%s", w->date);
    else if (!strcmp(id, "tracknames")) {
        size_t l = 0;
        for (int i = 0; i < w->channels && i < CP_MAX_TRACKS; i++) {
            const char *nm = w->names[i][0] ? w->names[i] : "";
            int k = snprintf(o + l, n - l, "%s%s", l ? ", " : "", nm[0] ? nm : "–");
            if (k < 0 || (size_t)k >= n - l) break;
            l += (size_t)k;
        }
    }
}

static int col_index(const char *id) {
    for (int i = 0; i < NCOLS; i++) if (!strcmp(COLS[i].id, id)) return i;
    return -1;
}

static int pick_columns(const char *list, int *ids) {
    int n = 0;
    if (list && *list) {
        char buf[1024]; snprintf(buf, sizeof buf, "%s", list);
        for (char *t = strtok(buf, ", "); t && n < NCOLS; t = strtok(NULL, ", ")) {
            int c = col_index(t);
            int dup = 0; for (int k = 0; k < n; k++) dup |= ids[k] == c;
            if (c >= 0 && !dup) ids[n++] = c;
        }
    }
    if (!n) for (int i = 0; i < NCOLS; i++) if (COLS[i].on) ids[n++] = i;
    return n;
}

/* --------------------------------------------------------------- the workflow */

typedef struct { char kind; char text[1024]; } witem;    /* 'H' heading, 'P' paragraph, 'B' bullet */
typedef struct { witem *v; int n, cap; } wdoc;
static void w_add(wdoc *w, char kind, const char *fmt, ...) {
    if (w->n == w->cap) { int c = w->cap ? w->cap * 2 : 32; witem *q = realloc(w->v, (size_t)c * sizeof *q); if (!q) return; w->v = q; w->cap = c; }
    witem *it = &w->v[w->n++]; it->kind = kind;
    va_list ap; va_start(ap, fmt); vsnprintf(it->text, sizeof it->text, fmt, ap); va_end(ap);
}

static void workflow(const pdata *d, const cp_post_report_options *o, const int *ids, int nid, wdoc *w) {
    int mode = o->mode;
    const char *mname = mode == CP_CONFORM_ADD_TRACKS ? "Add as New Tracks" : mode == CP_CONFORM_REPLACE_TRACK ? "Replace a Track"
                      : mode == CP_CONFORM_TX_ONLY ? "Transmitters Only" : "Merge Transmitters";
    int nother = 0, ntx = 0; const char *oname = "";
    for (int i = 0; i < d->nt; i++) { if (d->t[i].other) { if (!nother++) oname = d->t[i].unit; } else ntx++; }
    w_add(w, 'H', "What was done");
    if (!ntx && nother)
        w_add(w, 'P', "Card Pull added another recorder's tracks to the production audio (%s mode).", mname);
    else w_add(w, 'P', "Besides sending to the recorder, the wireless transmitters recorded their own audio on their own cards (Zaxcom ZFR/TRX). "
                  "Those recordings have no RF dropouts, so they were conformed to the production audio with Card Pull (%s mode).", mname);
    if (!ntx && nother) { /* the other-recorder paragraph below says it */ }
    else if (mode == CP_CONFORM_ADD_TRACKS)
        w_add(w, 'P', "Each recorder file was copied with one track added for each transmitter that was recording at the same date and timecode. "
                      "The recorder's own tracks come first and are unchanged; the transmitter tracks follow, named \"TX\" plus the transmitter's name (e.g. TX LAV02).");
    else if (mode == CP_CONFORM_REPLACE_TRACK)
        w_add(w, 'P', "In each recorder file, %s%s%s was replaced by the transmitter's own recording%s. All other tracks are unchanged.",
              o->replace_track && *o->replace_track ? "track " : "the track carrying the same mic as a transmitter",
              o->replace_track && *o->replace_track ? o->replace_track : "",
              o->replace_track && *o->replace_track ? " (as chosen)" : "",
              o->match_level ? ", set to the replaced track's level (see GainDb)" : "");
    else if (mode == CP_CONFORM_TX_ONLY)
        w_add(w, 'P', "For each recorder file, a new polyphonic WAV holds just the transmitter tracks that cover it, with the recorder file's name, "
                      "timecode and length, so it lines up with the recorder file in the edit. The recorder files themselves aren't in these files.");
    else
        w_add(w, 'P', "No recorder files were used. Transmitter recordings that overlap in timecode were combined into one polyphonic WAV "
                      "per stretch of shared timecode, one track per transmitter.");
    if (mode != CP_CONFORM_MERGE_TX && (ntx || !nother)) {
        if (o->auto_align)
            w_add(w, 'P', "Transmitters were matched to recorder files by date (user bits) and timecode. Each transmitter's wireless latency "
                          "(the delay of the radio link) was measured against the recorder track carrying the same mic, at the start and the end of the file, "
                          "and removed; the difference between the two is the transmitter's clock drift, which was corrected too. "
                          "The transmitter tracks are already in sync with the recorder tracks: don't slip them.");
        else
            w_add(w, 'P', "Transmitters were matched to recorder files by date (user bits) and timecode. Latency wasn't measured; "
                          "transmitter audio was delayed by a fixed %.1f ms.", o->offset_ms);
    }
    if (o->recorder_source && *o->recorder_source) w_add(w, 'P', "Recorder files: %s.", o->recorder_source);
    if (nother && mode != CP_CONFORM_MERGE_TX)
        w_add(w, 'P', "Another recorder's polyphonic WAVs were conformed too. They were matched to the recorder files by date (user bits) and timecode "
                      "and placed by timecode alone: nothing was measured, so they're as close as the two recorders' timecode (jam sync) was. "
                      "Every track of the other recorder's file was added, after the recorder's tracks%s; a track whose name was already used "
                      "has the other recorder's name added (e.g. \"Boom %s\").", ntx ? " and the transmitter tracks" : "", oname);

    if (o->ntx > 0) {
        w_add(w, 'H', "Transmitter cards");
        for (int i = 0; i < o->ntx; i++) w_add(w, 'B', "%s", o->tx_cards[i]);
    }
    if (ntx > 0) {
        w_add(w, 'H', "Results by transmitter");
        for (int i = 0; i < d->nt; i++) {
            const txsum *t = &d->t[i]; char lat[96] = "", dr[96] = "";
            if (t->other) continue;
            if (t->nlat) {
                if (fabs(t->lat_max - t->lat_min) < 0.05) snprintf(lat, sizeof lat, "; latency %.1f ms", t->lat_min);
                else snprintf(lat, sizeof lat, "; latency %.1f–%.1f ms", t->lat_min, t->lat_max);
            }
            if (t->ndrift) {
                if (fabs(t->drift_max - t->drift_min) < 0.05) snprintf(dr, sizeof dr, "; clock drift %+.2f ppm", t->drift_min);
                else snprintf(dr, sizeof dr, "; clock drift %+.2f to %+.2f ppm", t->drift_min, t->drift_max);
            }
            w_add(w, 'B', "%s: in %d file%s%s%s", t->unit, t->files, t->files == 1 ? "" : "s", lat, dr);
        }
    }
    if (nother > 0) {
        w_add(w, 'H', "Other recorders");
        for (int i = 0; i < d->nt; i++) if (d->t[i].other)
            w_add(w, 'B', "%s: in %d file%s, placed by timecode", d->t[i].unit, d->t[i].files, d->t[i].files == 1 ? "" : "s");
    }
    w_add(w, 'H', "Notes for post");
    if (mode != CP_CONFORM_MERGE_TX) w_add(w, 'B', "The recorder files were not changed. The conformed files are new files.");
    {
        char f[1024] = ""; size_t l = 0;
        for (int i = 0; i < d->nfolders; i++) { int k = snprintf(f + l, sizeof f - l, "%s%s", i ? ", " : "", d->folders[i]); if (k < 0 || (size_t)k >= sizeof f - l) break; l += (size_t)k; }
        w_add(w, 'B', "%d file%s conformed, in %s.", d->written, d->written == 1 ? "" : "s", f[0] ? f : "the output folder");
    }
    if (mode != CP_CONFORM_MERGE_TX) w_add(w, 'B', "Timecode, user bits, scene, take and note are the recorder file's.");
    if (d->unmatched) w_add(w, 'B', "%d recorder file%s had no %s at that date and timecode (or couldn't be read): "
                                    "%s listed with a note and no conformed file.", d->unmatched, d->unmatched == 1 ? "" : "s",
                                    !nother ? "transmitter recording" : ntx ? "transmitter or other-recorder audio" : "other-recorder audio", d->unmatched == 1 ? "it's" : "they're");
    int has_lat = 0; for (int i = 0; i < nid; i++) has_lat |= !strcmp(COLS[ids[i]].id, "latency");
    if (mode != CP_CONFORM_MERGE_TX && o->auto_align)
        w_add(w, 'B', "The latency and drift measured for each file are %s.", has_lat ? "in the report (LatencyMs, DriftPpm)" : "in the conform report");
}

/* ------------------------------------------------------------------- CSV */

static void csv_text(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) { if (*s == '"') fputc('"', f); fputc(*s, f); }
    fputc('"', f);
}

static void csv_line(FILE *f, const char *s) {           /* a preamble line: quoted if it has to be */
    if (strpbrk(s, ",\"")) csv_text(f, s); else fputs(s, f);
    fputc('\n', f);
}

static int write_csv(const char *path, const pdata *d, const cp_post_report_options *o, const int *ids, int nid,
                     const wdoc *w, const char *created) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    char l[1400];
    snprintf(l, sizeof l, "Post Production Report created by %s", o->app && *o->app ? o->app : "Card Pull"); csv_line(f, l);
    snprintf(l, sizeof l, "Created %s", created); csv_line(f, l);
    fputc('\n', f);
    const char *keys[] = { "Production", "Sound Mixer", "Tel", "Email", "Notes" };
    const char *vals[] = { o->production, o->mixer, o->phone, o->email, o->notes };
    int any = 0;
    for (int i = 0; i < 5; i++) if (vals[i] && *vals[i]) {
        snprintf(l, sizeof l, "%-16s%s", keys[i], vals[i]);
        for (char *c = l; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
        csv_line(f, l); any = 1;
    }
    if (any) fputc('\n', f);
    if (w && w->n) {
        csv_line(f, "TRANSMITTER WORKFLOW");
        for (int i = 0; i < w->n; i++) {
            if (w->v[i].kind == 'H') { fputc('\n', f); snprintf(l, sizeof l, "%s:", w->v[i].text); }
            else snprintf(l, sizeof l, "%s%s", w->v[i].kind == 'B' ? "- " : "", w->v[i].text);
            csv_line(f, l);
        }
        fputc('\n', f);
    }
    int maxtracks = 0;
    for (int i = 0; i < d->n; i++) if (d->r[i].has_info && d->r[i].info.channels > maxtracks) maxtracks = d->r[i].info.channels;
    if (maxtracks > CP_MAX_TRACKS) maxtracks = CP_MAX_TRACKS;
    for (int c = 0; c < nid; c++) {
        if (!strcmp(COLS[ids[c]].id, "tracknames")) { for (int t = 1; t <= (maxtracks ? maxtracks : 1); t++) fprintf(f, "%sTrack%d", c || t > 1 ? "," : "", t); }
        else fprintf(f, "%s%s", c ? "," : "", COLS[ids[c]].label);
    }
    fputc('\n', f);
    for (int i = 0; i < d->n; i++) {
        const prow *r = &d->r[i];
        for (int c = 0; c < nid; c++) {
            const char *id = COLS[ids[c]].id;
            if (!strcmp(id, "tracknames")) {
                int nt = maxtracks ? maxtracks : 1;
                for (int t = 0; t < nt; t++) {
                    if (c || t) fputc(',', f);
                    const char *nm = r->has_info && t < r->info.channels ? r->info.names[t] : "";
                    if (*nm) csv_text(f, nm);
                }
                continue;
            }
            char v[1400]; cell(r, i, id, v, sizeof v);
            if (c) fputc(',', f);
            if (!strcmp(id, "fileid") || !strcmp(id, "tracks") || !strcmp(id, "rate") || !strcmp(id, "bits")) fputs(v, f);
            else if (*v) csv_text(f, v);
        }
        fputc('\n', f);
    }
    return fclose(f) ? -1 : 0;
}

/* ------------------------------------------------------------------- PDF */
/* Text in Helvetica / Helvetica-Bold (built into every PDF reader: nothing to embed). */

static const short HELV[95] = {
    278,278,355,556,556,889,667,191,333,333,389,584,278,333,278,278,556,556,556,556,556,556,556,556,556,556,
    278,278,584,584,584,556,1015,667,667,722,722,667,611,778,722,278,500,667,556,833,722,778,667,778,722,667,
    611,722,667,944,667,667,611,278,278,278,469,556,333,556,556,500,556,556,278,556,556,222,222,500,222,833,
    556,556,556,556,333,500,278,556,500,722,500,500,500,334,260,334,584 };
static const short HELVB[95] = {
    278,333,474,556,556,889,722,238,333,333,389,584,278,333,278,278,556,556,556,556,556,556,556,556,556,556,
    333,333,584,584,584,611,975,722,722,722,722,667,611,778,722,278,556,722,611,833,722,778,667,778,722,667,
    611,722,667,944,667,667,611,333,278,333,584,556,333,556,611,556,611,556,333,611,611,278,278,556,278,889,
    611,611,611,611,389,556,333,611,556,778,556,556,500,389,280,389,584 };

/* UTF-8 → the PDF's WinAnsi bytes. */
static void to_ansi(const char *s, char *o, size_t n) {
    size_t k = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && k + 3 < n) {
        unsigned cp = *p++;
        if (cp >= 0x80) {
            int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
            cp &= more == 3 ? 0x07 : more == 2 ? 0x0F : 0x1F;
            while (more-- && (*p & 0xC0) == 0x80) cp = (cp << 6) | (*p++ & 0x3F);
        }
        unsigned char b;
        switch (cp) {
        case 0x2013: b = 0x96; break;  case 0x2014: b = 0x97; break;  case 0x2018: b = 0x91; break;
        case 0x2019: b = 0x92; break;  case 0x201C: b = 0x93; break;  case 0x201D: b = 0x94; break;
        case 0x2022: b = 0x95; break;  case 0x2026: b = 0x85; break;  case 0x2212: b = '-'; break;
        case 0x2192: o[k++] = '-'; b = '>'; break;
        default: b = cp < 256 ? (unsigned char)cp : '?';
        }
        o[k++] = (char)b;
    }
    o[k] = 0;
}

static double text_w(const char *ansi, int bold, double size) {
    double w = 0;
    for (const unsigned char *p = (const unsigned char *)ansi; *p; p++) {
        unsigned c = *p;
        w += c >= 32 && c < 127 ? (bold ? HELVB : HELV)[c - 32] : c == 0x95 ? 350 : c == 0x97 ? 1000 : 556;
    }
    return w * size / 1000.0;
}

#define PW 792.0          /* US Letter, landscape */
#define PH 612.0
#define PM 36.0

typedef struct {
    sbuf *pg; int n, cap;
    double y;
    const char *title;
} pdf;

static sbuf *cur(pdf *p) { return &p->pg[p->n - 1]; }
static void new_page(pdf *p) {
    if (p->n == p->cap) { int c = p->cap ? p->cap * 2 : 8; sbuf *q = realloc(p->pg, (size_t)c * sizeof *q); if (!q) return; p->pg = q; p->cap = c; }
    memset(&p->pg[p->n++], 0, sizeof(sbuf));
    p->y = PH - PM;
}

static void put_text(pdf *p, double x, double y, const char *ansi, int bold, double size, double grey) {
    sbuf *b = cur(p);
    sb_printf(b, "BT %.3f g /F%d %.1f Tf %.2f %.2f Td (", grey, bold ? 2 : 1, size, x, y);
    for (const char *c = ansi; *c; c++) {
        if (*c == '(' || *c == ')' || *c == '\\') sb_put(b, "\\", 1);
        sb_put(b, c, 1);
    }
    sb_put(b, ") Tj ET\n", 8);
}

static void fill_rect(pdf *p, double x, double y, double w, double h, double grey) {
    sb_printf(cur(p), "%.3f g %.2f %.2f %.2f %.2f re f\n", grey, x, y, w, h);
}
static void hline(pdf *p, double x0, double x1, double y, double grey, double width) {
    sb_printf(cur(p), "%.3f G %.2f w %.2f %.2f m %.2f %.2f l S\n", grey, width, x0, y, x1, y);
}

/* Word-wrap ansi text into lines no wider than w (a word too long for a line is cut).
   Returns the line count (at most maxl; the rest is dropped). */
static int wrap(const char *ansi, int bold, double size, double w, char lines[][512], int maxl) {
    int n = 0; const char *s = ansi;
    while (*s && n < maxl) {
        while (*s == ' ') s++;
        if (!*s) break;
        char line[512] = ""; size_t ll = 0;
        while (*s && *s != '\n') {
            const char *e = s; while (*e && *e != ' ' && *e != '\n') e++;
            size_t wl = (size_t)(e - s); if (wl > 400) wl = 400;
            char cand[512]; size_t cl = ll;
            memcpy(cand, line, ll);
            if (ll) cand[cl++] = ' ';
            memcpy(cand + cl, s, wl); cand[cl + wl] = 0;
            if (text_w(cand, bold, size) <= w) {
                memcpy(line, cand, cl + wl + 1); ll = cl + wl; s = e;
                while (*s == ' ') s++;
                continue;
            }
            if (!ll) {                                     /* one word wider than the line: cut it */
                size_t k = wl;
                while (k > 1) { cand[k] = 0; memcpy(cand, s, k); if (text_w(cand, bold, size) <= w) break; k--; }
                memcpy(line, s, k); line[k] = 0; ll = k; s += k;
            }
            break;
        }
        if (*s == '\n') s++;
        memcpy(lines[n], line, ll + 1); n++;
    }
    return n;
}

static void need(pdf *p, double h) { if (p->y - h < PM + 14) new_page(p); }

static void para(pdf *p, const char *utf8, int bold, double size, double indent, double grey, const char *bullet) {
    char a[2048], lines[24][512]; to_ansi(utf8, a, sizeof a);
    double lh = size * 1.32, x = PM + indent;
    int n = wrap(a, bold, size, PW - PM - x, lines, 24);
    for (int i = 0; i < n; i++) {
        need(p, lh);
        p->y -= lh;
        if (i == 0 && bullet) { char bb[8]; to_ansi(bullet, bb, sizeof bb); put_text(p, x - 9, p->y, bb, 0, size, grey); }
        put_text(p, x, p->y, lines[i], bold, size, grey);
    }
}

static void pdf_workflow(pdf *p, const wdoc *w, int big) {
    double fs = big ? 10.0 : 8.5;
    for (int i = 0; i < w->n; i++) {
        const witem *it = &w->v[i];
        if (it->kind == 'H') { need(p, fs * 4); p->y -= fs * 0.8; para(p, it->text, 1, fs + 1.5, 0, 0.1, NULL); p->y -= 2; }
        else if (it->kind == 'B') para(p, it->text, 0, fs, 14, 0.15, "•");
        else { para(p, it->text, 0, fs, 0, 0.15, NULL); p->y -= fs * 0.35; }
    }
}

static void pdf_header(pdf *p, const char *title, const cp_post_report_options *o, const char *created, const pdata *d) {
    char a[1024];
    to_ansi(title, a, sizeof a);
    p->y -= 18; put_text(p, PM, p->y, a, 1, 18, 0.08);
    snprintf(a, sizeof a, "Created %s by %s", created, o->app && *o->app ? o->app : "Card Pull");
    char b[1024]; to_ansi(a, b, sizeof b);
    put_text(p, PW - PM - text_w(b, 0, 8), p->y + 4, b, 0, 8, 0.45);
    p->y -= 8;
    hline(p, PM, PW - PM, p->y, 0.75, 0.6);
    p->y -= 4;
    const char *keys[] = { "Production", "Sound Mixer", "Tel", "Email", "Folders" };
    char folders[1024] = ""; size_t l = 0;
    for (int i = 0; i < d->nfolders; i++) { int k = snprintf(folders + l, sizeof folders - l, "%s%s", i ? ", " : "", d->folders[i]); if (k < 0 || (size_t)k >= sizeof folders - l) break; l += (size_t)k; }
    const char *vals[] = { o->production, o->mixer, o->phone, o->email, folders };
    for (int i = 0; i < 5; i++) if (vals[i] && *vals[i]) {
        char k[64], v[1024]; to_ansi(keys[i], k, sizeof k); to_ansi(vals[i], v, sizeof v);
        p->y -= 12; put_text(p, PM, p->y, k, 1, 8.5, 0.3); put_text(p, PM + 72, p->y, v, 0, 8.5, 0.1);
    }
    if (o->notes && *o->notes) {
        char k[16]; to_ansi("Notes", k, sizeof k);
        double y0 = p->y - 12; put_text(p, PM, y0, k, 1, 8.5, 0.3);
        char v[2048], lines[12][512]; to_ansi(o->notes, v, sizeof v);
        int n = wrap(v, 0, 8.5, PW - 2 * PM - 72, lines, 12);
        for (int i = 0; i < n; i++) { p->y -= 12; put_text(p, PM + 72, p->y, lines[i], 0, 8.5, 0.1); }
    }
    p->y -= 10;
}

typedef struct { int ids[64]; int n; double w[64]; double fs; } table;

static void table_header(pdf *p, const table *t) {
    double h = t->fs * 1.32 + 6, x = PM;
    need(p, h + t->fs * 2.6);
    p->y -= h;
    fill_rect(p, PM, p->y, PW - 2 * PM, h, 0.90);
    for (int c = 0; c < t->n; c++) {
        char a[128]; to_ansi(COLS[t->ids[c]].label, a, sizeof a);
        char lines[2][512]; int nl = wrap(a, 1, t->fs, t->w[c] - 4, lines, 1); (void)nl;
        put_text(p, x + 2, p->y + 3 + t->fs * 0.25, lines[0], 1, t->fs, 0.15);
        x += t->w[c];
    }
}

static void pdf_table(pdf *p, const pdata *d, const int *ids, int nid) {
    table t; t.n = nid < 64 ? nid : 64; memcpy(t.ids, ids, sizeof(int) * (size_t)t.n);
    double avail = PW - 2 * PM;
    for (t.fs = 7.5; ; t.fs -= 0.5) {                     /* natural widths, smaller type for many columns */
        double sum = 0;
        for (int c = 0; c < t.n; c++) {
            char a[1400], v[1400]; to_ansi(COLS[ids[c]].label, a, sizeof a);
            double w = text_w(a, 1, t.fs);
            for (int i = 0; i < d->n; i++) {
                cell(&d->r[i], i, COLS[ids[c]].id, v, sizeof v); to_ansi(v, a, sizeof a);
                double x = text_w(a, 0, t.fs); if (x > w) w = x;
            }
            t.w[c] = (w > 150 ? 150 : w) + 6;
            sum += t.w[c];
        }
        if (sum <= avail || t.fs <= 6.0) {
            if (sum > avail) {                             /* still too wide: narrow the widest columns, cells wrap */
                for (int it = 0; it < 200 && sum > avail; it++) {
                    int wi = 0; for (int c = 1; c < t.n; c++) if (t.w[c] > t.w[wi]) wi = c;
                    double cut = sum - avail; if (cut > t.w[wi] * 0.2) cut = t.w[wi] * 0.2;
                    if (t.w[wi] - cut < 24) cut = t.w[wi] - 24;
                    if (cut <= 0.01) break;
                    t.w[wi] -= cut; sum -= cut;
                }
            } else for (int c = 0; c < t.n; c++) t.w[c] *= avail / sum;
            break;
        }
    }
    table_header(p, &t);
    double lh = t.fs * 1.28;
    char (*cells)[6][512] = malloc(sizeof *cells * 64);
    if (!cells) return;
    for (int i = 0; i < d->n; i++) {
        int nl[64]; int maxl = 1;
        for (int c = 0; c < t.n; c++) {
            char v[1400], a[1400]; cell(&d->r[i], i, COLS[ids[c]].id, v, sizeof v); to_ansi(v, a, sizeof a);
            nl[c] = wrap(a, 0, t.fs, t.w[c] - 4, cells[c], 6);
            if (nl[c] > maxl) maxl = nl[c];
        }
        double h = maxl * lh + 4;
        if (p->y - h < PM + 14) { new_page(p); table_header(p, &t); }
        p->y -= h;
        if (i % 2) fill_rect(p, PM, p->y, PW - 2 * PM, h, 0.965);
        int unmatched = !d->r[i].outfile[0];
        double x = PM;
        for (int c = 0; c < t.n; c++) {
            for (int k = 0; k < nl[c]; k++) put_text(p, x + 2, p->y + h - 2 - lh * (k + 1) + t.fs * 0.22, cells[c][k], 0, t.fs, unmatched ? 0.5 : 0.1);
            x += t.w[c];
        }
    }
    hline(p, PM, PW - PM, p->y, 0.75, 0.5);
    free(cells);
}

static int pdf_write(const char *path, pdf *p, const char *title) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    long *off = calloc((size_t)(5 + 2 * p->n), sizeof *off);
    if (!off) { fclose(f); return -1; }
    int nobj = 4 + 2 * p->n + 1;                      /* catalog, pages, 2 fonts, page+content each, info */
    fputs("%PDF-1.4\n%\xE2\xE3\xCF\xD3\n", f);
    off[1] = ftell(f); fputs("1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n", f);
    off[2] = ftell(f); fprintf(f, "2 0 obj << /Type /Pages /Count %d /Kids [", p->n);
    for (int i = 0; i < p->n; i++) fprintf(f, " %d 0 R", 5 + 2 * i);
    fputs(" ] >> endobj\n", f);
    off[3] = ftell(f); fputs("3 0 obj << /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >> endobj\n", f);
    off[4] = ftell(f); fputs("4 0 obj << /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >> endobj\n", f);
    char t[512]; to_ansi(title, t, sizeof t);
    for (int i = 0; i < p->n; i++) {
        sbuf *b = &p->pg[i];
        char foot[600]; snprintf(foot, sizeof foot, "Page %d of %d", i + 1, p->n);
        sb_printf(b, "BT 0.5 g /F1 7 Tf %.2f %.2f Td (", PM, PM - 14.0);
        for (const char *c = t; *c; c++) { if (*c == '(' || *c == ')' || *c == '\\') sb_put(b, "\\", 1); sb_put(b, c, 1); }
        sb_put(b, ") Tj ET\n", 8);
        sb_printf(b, "BT 0.5 g /F1 7 Tf %.2f %.2f Td (%s) Tj ET\n", PW - PM - text_w(foot, 0, 7), PM - 14.0, foot);
        off[5 + 2 * i] = ftell(f);
        fprintf(f, "%d 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 %.0f %.0f] /Resources << /Font << /F1 3 0 R /F2 4 0 R >> >> /Contents %d 0 R >> endobj\n",
                5 + 2 * i, PW, PH, 6 + 2 * i);
        off[6 + 2 * i] = ftell(f);
        fprintf(f, "%d 0 obj << /Length %lu >> stream\n", 6 + 2 * i, (unsigned long)b->n);
        if (b->n) fwrite(b->p, 1, b->n, f);
        fputs("\nendstream endobj\n", f);
    }
    long info_off = ftell(f);
    fprintf(f, "%d 0 obj << /Title (", nobj);
    for (const char *c = t; *c; c++) { if (*c == '(' || *c == ')' || *c == '\\') fputc('\\', f); fputc(*c, f); }
    fputs(") /Producer (Card Pull) >> endobj\n", f);
    long xref = ftell(f);
    fprintf(f, "xref\n0 %d\n0000000000 65535 f \n", nobj + 1);
    for (int i = 1; i < nobj; i++) fprintf(f, "%010ld 00000 n \n", off[i]);
    fprintf(f, "%010ld 00000 n \n", info_off);
    fprintf(f, "trailer << /Size %d /Root 1 0 R /Info %d 0 R >>\nstartxref\n%ld\n%%%%EOF\n", nobj + 1, nobj, xref);
    free(off);
    return fclose(f) ? -1 : 0;
}

static void pdf_free(pdf *p) { for (int i = 0; i < p->n; i++) free(p->pg[i].p); free(p->pg); memset(p, 0, sizeof *p); }

/* --------------------------------------------------------------- the report */

static void report_name(const pdata *d, const cp_post_report_options *o, char *out, size_t n) {
    if (o->name && *o->name) { snprintf(out, n, "%s", o->name); }
    else if (d->nfolders == 1) {
        snprintf(out, n, "%s", d->folders[0]);
        char *s = strstr(out, "_Conformed"); if (s && !s[10]) *s = 0;
    } else {
        time_t now = time(NULL); struct tm tmv;
#ifdef _WIN32
        localtime_s(&tmv, &now);
#else
        localtime_r(&now, &tmv);
#endif
        strftime(out, n, "%Y-%m-%d", &tmv);
    }
    for (char *c = out; *c; c++) if (strchr("/\\:*?\"<>|", *c)) *c = '_';
}

int cp_write_post_report(const char *out_dir, const char *const *conform_dirs, int ndirs,
                         const cp_post_report_options *o, char *written, size_t wlen, char *err, size_t errlen) {
    if (written && wlen) written[0] = 0;
    pdata d; memset(&d, 0, sizeof d);
    for (int i = 0; i < ndirs; i++) load_dir(&d, conform_dirs[i]);
    if (!d.n) { if (err) snprintf(err, errlen, "no conform results to report"); free(d.r); return -1; }
    fill_info(&d);
    qsort(d.r, (size_t)d.n, sizeof *d.r, row_cmp);

    int ids[NCOLS]; int nid = pick_columns(o->columns, ids);
    wdoc w = { 0 };
    workflow(&d, o, ids, nid, &w);

    char name[256], created[64], path[1400];
    report_name(&d, o, name, sizeof name);
    {
        time_t now = time(NULL); struct tm tmv;
#ifdef _WIN32
        localtime_s(&tmv, &now);
#else
        localtime_r(&now, &tmv);
#endif
        strftime(created, sizeof created, "%Y-%m-%d %H:%M", &tmv);
    }
    int files = 0, rc = 0;
#define NOTE(p) do { if (written && wlen) { size_t l_ = strlen(written); snprintf(written + l_, wlen - l_, "%s%s", l_ ? "\n" : "", p); } files++; } while (0)
    if (o->csv) {
        snprintf(path, sizeof path, "%s/PostReport_%s.csv", out_dir, name);
        if (write_csv(path, &d, o, ids, nid, o->workflow_in_report ? &w : NULL, created)) { rc = -1; if (err) snprintf(err, errlen, "couldn't write %s", path); }
        else NOTE(path);
    }
    if (o->pdf) {
        pdf p = { 0 }; new_page(&p);
        char title[300]; snprintf(title, sizeof title, "Post Production Report%s%s", o->production && *o->production ? " – " : "", o->production ? o->production : "");
        pdf_header(&p, "Post Production Report", o, created, &d);
        if (o->workflow_in_report) {
            para(&p, "Transmitter Workflow", 1, 12, 0, 0.08, NULL); p.y -= 2;
            pdf_workflow(&p, &w, 0);
            p.y -= 10;
        }
        need(&p, 60);
        para(&p, "Files", 1, 12, 0, 0.08, NULL); p.y -= 4;
        pdf_table(&p, &d, ids, nid);
        snprintf(path, sizeof path, "%s/PostReport_%s.pdf", out_dir, name);
        if (pdf_write(path, &p, title)) { rc = -1; if (err) snprintf(err, errlen, "couldn't write %s", path); }
        else NOTE(path);
        pdf_free(&p);
    }
    if (o->workflow_file) {
        pdf p = { 0 }; new_page(&p);
        char title[300]; snprintf(title, sizeof title, "Transmitter Workflow%s%s", o->production && *o->production ? " – " : "", o->production ? o->production : "");
        pdf_header(&p, "Transmitter Workflow", o, created, &d);
        pdf_workflow(&p, &w, 1);
        snprintf(path, sizeof path, "%s/TransmitterWorkflow_%s.pdf", out_dir, name);
        if (pdf_write(path, &p, title)) { rc = -1; if (err) snprintf(err, errlen, "couldn't write %s", path); }
        else NOTE(path);
        pdf_free(&p);
    }
#undef NOTE
    free(w.v); free(d.r);
    return rc ? -1 : files;
}

/* Put a conform folder's own reports away: ConformReport.csv becomes the hidden .ConformReport.csv
   (the Sync tab still reads it), SoundReport_<folder>.csv is removed. */
void cp_conform_tidy_reports(const char *dir, int keep_conform_report, int keep_sound_report) {
    char a[1200], b[1200];
    if (!keep_conform_report) {
        snprintf(a, sizeof a, "%s/ConformReport.csv", dir);
        snprintf(b, sizeof b, "%s/.ConformReport.csv", dir);
        FILE *f = fopen(a, "r");
        if (f) {
            fclose(f); remove(b);
            if (!rename(a, b)) {
#ifdef _WIN32
                SetFileAttributesA(b, FILE_ATTRIBUTE_HIDDEN);
#endif
            }
        }
    }
    if (!keep_sound_report) {
        snprintf(a, sizeof a, "%s/SoundReport_%s.csv", dir, base_name(dir));
        remove(a);
    }
}
