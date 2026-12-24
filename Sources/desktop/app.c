/* Card Pull for Windows and Linux: application state and the JSON API used by ui.html. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include "desktop.h"
#include "cardpull.h"

#define MAX_CARDS 64
#define LOG_MAX   4000

typedef struct { int id; cp_card *c; char path[1024]; char label[64]; int tx; } card_t;

static card_t   g_cards[MAX_CARDS];
static int      g_ncards, g_next_id = 1, g_cards_version = 1;
static cp_mutex *g_lock;
static char     g_token[64];
static int      g_port;
static uint64_t g_last_request, g_quit_at;
static char     g_cfg[1024];
static char     g_last_crash[3000], g_crash_saved[1100];   /* what crash.log said, if the last run crashed */

/* job state (guarded by g_lock) */
static struct {
    int running, cancel;
    char phase[32];
    double base, share, progress;
    uint64_t phase_started;
    char label[160];
} g_job;

/* log ring */
static char    *g_log[LOG_MAX];
static long     g_log_seq;                /* sequence number of the newest line */

/* conform reports produced this session, for the Sync tab */
static char     g_reports[256][1024];
static int      g_nreports;

/* audio imported from outside a card (listed only) */
typedef struct {
    char path[1024]; cp_wav_info w; uint64_t bytes;
    cp_wav_info orig;               /* as read from the file (w has the user's edits) */
    char root[1024];                /* the folder imported (or mirror card): its row in the sidebar */
    char rootName[256];             /* what that row is called (a Windows drive's volume label) */
    int drop_state;                 /* RF dropout check: 0 queued, 1 checking, 2 done, -1 couldn't */
    cp_dropout_report drop;
    int drop_batch;                 /* which check it belongs to (files queued together) */
    double drop_frac;               /* how far through this file the check is */
    int drop_serial;                /* which scan is checking it (a removed file's scan stops) */
} imported_t;
static imported_t *g_imp;
static int      g_nimp, g_capimp;
static int      g_drop_running;     /* dropout-check threads working through the queue */
static int      g_drop_batch;       /* the current (or last) dropout check */
static int      g_drop_serial;      /* numbers each file's scan */
static int      g_drop_told;        /* the last check whose end was logged */
static long long g_drop_started;    /* when it began, ms */

/* playback: a card take converted to a temporary WAV, and the file being played */
static struct { char id[48]; char path[1100]; int state; char err[256]; } g_prep;   /* state 1 working, 2 ready, -1 failed */
static cp_wav_reader *g_play; static char g_play_path[1100];
static char     g_play_dir[1100];
static char     g_upd_dir[1100];     /* the in-place update's work folder */
/* Playback waveform: per-track peaks of the file being played, worked out in the background. */
static struct { char path[1100]; int state, bins, nch; float *data; } g_peaks;     /* state 1 working, 2 ready, -1 failed */

/* last sync excerpt */
static cp_sync_view g_sv;
static int      g_sv_ok;

/* ================================================================= log */

static void app_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void app_log(const char *fmt, ...) {
    char msg[2048]; va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    time_t t = time(NULL); struct tm *tm = localtime(&t);
    char line[2100]; snprintf(line, sizeof line, "%02d:%02d:%02d  %s", tm ? tm->tm_hour : 0, tm ? tm->tm_min : 0, tm ? tm->tm_sec : 0, msg);
    mutex_lock(g_lock);
    g_log_seq++;
    int slot = (int)(g_log_seq % LOG_MAX);
    free(g_log[slot]); g_log[slot] = strdup(line);
    mutex_unlock(g_lock);
}

/* =============================================================== cards */

static card_t *card_by_id(int id) { for (int i = 0; i < g_ncards; i++) if (g_cards[i].id == id) return &g_cards[i]; return NULL; }

static int file_exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static int dir_exists(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }

/* Opens a card if it isn't open yet. Returns 1 added, 0 already open, -1 error. */
static void edits_apply_card(card_t *k);
static void edits_apply_imp(imported_t *m);
static int add_card(const char *path_in, int quiet) {
    char path[1024]; snprintf(path, sizeof path, "%s", path_in); path_normalize(path);
    for (int i = 0; i < g_ncards; i++) if (!strcmp(g_cards[i].path, path)) return 0;
    if (g_ncards >= MAX_CARDS) { app_log("Too many cards open"); return -1; }
    char err[512] = "";
    cp_card *c = cp_card_open(path, err, sizeof err);
    if (!c) { if (!quiet) app_log("Couldn't open %s: %s", path, err); return -1; }
    mutex_lock(g_lock);
    card_t *k = &g_cards[g_ncards++];
    memset(k, 0, sizeof *k);
    k->id = g_next_id++; k->c = c; snprintf(k->path, sizeof k->path, "%s", path);
    snprintf(k->label, sizeof k->label, "%s", cp_card_label(c));
    k->tx = cp_card_is_transmitter(c);
    edits_apply_card(k);
    g_cards_version++;
    mutex_unlock(g_lock);
    app_log("Opened %s card %s (%d takes): %s", k->tx ? "transmitter" : "recorder", k->label, cp_card_take_count(c), path);
    return 1;
}

static void remove_card(int id) {
    mutex_lock(g_lock);
    for (int i = 0; i < g_ncards; i++) if (id == 0 || g_cards[i].id == id) {
        cp_card_close(g_cards[i].c);
        memmove(&g_cards[i], &g_cards[i + 1], sizeof g_cards[0] * (size_t)(g_ncards - i - 1));
        g_ncards--; i--;
    }
    g_cards_version++;
    mutex_unlock(g_lock);
}

/* A recorder's mirror card: Broadcast WAV files with Zaxcom metadata, a couple of folders deep. */
static int looks_zaxcom(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    static char b[65536]; size_t n = fread(b, 1, sizeof b, f); fclose(f);
    for (size_t i = 0; i + 7 <= n; i++)
        if ((b[i] == 'd' && !memcmp(b + i, "dUBITS=", 7)) || (b[i] == 'Z' && i + 6 <= n && !memcmp(b + i, "Zaxcom", 6))) return 1;
    return 0;
}
/* Card Pull's master output folder: Save To, holding Converted/ and Conformed/. A marker file
   in it tells Find Cards it's not a card. */
#define MASTER_MARK ".cardpull-output"
static void master_prepare(const char *master) {
    if (!master[0]) return;
    mkdirs(master);
    char p[1200]; snprintf(p, sizeof p, "%s/" MASTER_MARK, master);
    if (!file_exists(p)) { FILE *f = fopen(p, "w"); if (f) { fputs("Card Pull output folder (Converted, Conformed)\n", f); fclose(f); } }
}
static int mirror_scan(const char *dir, int depth, int *checked) {
    { char mk[1200]; snprintf(mk, sizeof mk, "%s/" MASTER_MARK, dir); if (file_exists(mk)) return 0; }
    DIR *d = opendir(dir); if (!d) return 0;
    struct dirent *e; int found = 0;
    while (!found && (e = readdir(d)) && *checked < 20) {
        if (e->d_name[0] == '.') continue;
        char p[1100]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        size_t l = strlen(e->d_name);
        if (dir_exists(p)) {
            if (depth < 2 && !(l > 10 && !strcmp(e->d_name + l - 10, "_Conformed"))) found = mirror_scan(p, depth + 1, checked);
        } else if (l > 4 && !strcasecmp(e->d_name + l - 4, ".wav")) {
            (*checked)++;
            if (looks_zaxcom(p)) found = 1;
        }
    }
    closedir(d);
    return found;
}

/* ========================================================== take edits
   The user's corrections to take info (Edit Info). Kept in <config>/edits.json, never written
   to cards; applied to the open cards' takes and to imported files' info, so the list, Convert,
   sound reports and Conform all use them. Keys (the same in the Mac app):
     take on a card  t:<card label>|<folder>|<slot>|<start tc samples>|<samples>
     WAV file        w:<file name>|<size>|<BWF time reference>                       */
typedef struct { char key[1200]; cp_take_edit e; } edit_t;
static edit_t *g_ed; static int g_ned, g_caped;

static void take_key(char *dst, size_t n, const card_t *k, int j) {
    const cp_take *t = cp_card_take_original(k->c, j);
    snprintf(dst, n, "t:%s|%s|%d|%llu|%llu", k->label, t ? t->folder_name : "", t ? t->slot : 0,
             t ? (unsigned long long)t->tc_samples : 0ull, t ? (unsigned long long)t->samples : 0ull);
}
static const char *base_of(const char *p) { const char *b = strrchr(p, '/'); return b ? b + 1 : p; }
static void wav_key(char *dst, size_t n, const imported_t *m) {
    snprintf(dst, n, "w:%s|%llu|%llu", base_of(m->path), (unsigned long long)m->bytes, (unsigned long long)m->orig.tref);
}
static edit_t *edit_find(const char *key) { for (int i = 0; i < g_ned; i++) if (!strcmp(g_ed[i].key, key)) return &g_ed[i]; return NULL; }
static edit_t *edit_get(const char *key) {
    edit_t *e = edit_find(key); if (e) return e;
    if (g_ned == g_caped) { int c = g_caped ? g_caped * 2 : 64; edit_t *q = realloc(g_ed, sizeof *q * (size_t)c); if (!q) return NULL; g_ed = q; g_caped = c; }
    e = &g_ed[g_ned++]; memset(e, 0, sizeof *e); snprintf(e->key, sizeof e->key, "%s", key);
    return e;
}
static void edit_drop(const char *key) {
    edit_t *e = edit_find(key); if (!e) return;
    int i = (int)(e - g_ed); memmove(&g_ed[i], &g_ed[i + 1], sizeof *g_ed * (size_t)(g_ned - i - 1)); g_ned--;
}
/* Fold `add` into `into`: the fields add sets replace into's. */
static void edit_merge(cp_take_edit *into, const cp_take_edit *add) {
    if (add->set & CP_EDIT_SCENE) snprintf(into->scene, sizeof into->scene, "%s", add->scene);
    if (add->set & CP_EDIT_TAKE) snprintf(into->take, sizeof into->take, "%s", add->take);
    if (add->set & CP_EDIT_NOTE) snprintf(into->note, sizeof into->note, "%s", add->note);
    if (add->set & CP_EDIT_CIRCLED) into->circled = add->circled;
    if (add->set & CP_EDIT_UB) into->userbits = add->userbits;
    into->set |= add->set;
    for (int i = 0; i < CP_MAX_TRACKS; i++) if ((add->names_set >> i) & 1) snprintf(into->track_names[i], sizeof into->track_names[i], "%s", add->track_names[i]);
    into->names_set |= add->names_set;
}

static void edits_path(char *dst, size_t n) { snprintf(dst, n, "%s/edits.json", g_cfg); }

static void edits_save(void) {
    buf b = {0};
    js_open(&b, '{'); js_kint(&b, "version", 1); js_key(&b, "takes"); js_open(&b, '{');
    for (int i = 0; i < g_ned; i++) {
        const cp_take_edit *e = &g_ed[i].e;
        js_comma(&b); js_str(&b, g_ed[i].key); buf_str(&b, ":"); js_open(&b, '{');
        if (e->set & CP_EDIT_SCENE) js_kstr(&b, "scene", e->scene);
        if (e->set & CP_EDIT_TAKE) js_kstr(&b, "take", e->take);
        if (e->set & CP_EDIT_NOTE) js_kstr(&b, "note", e->note);
        if (e->set & CP_EDIT_CIRCLED) js_kbool(&b, "circled", e->circled);
        if (e->set & CP_EDIT_UB) { char u[16]; snprintf(u, sizeof u, "%08X", e->userbits); js_kstr(&b, "ub", u); }
        if (e->names_set) {
            js_key(&b, "trk"); js_open(&b, '{');
            for (int k = 0; k < CP_MAX_TRACKS; k++) if ((e->names_set >> k) & 1) { char n[8]; snprintf(n, sizeof n, "%d", k + 1); js_kstr(&b, n, e->track_names[k]); }
            js_close(&b, '}');
        }
        js_close(&b, '}');
    }
    js_close(&b, '}'); js_close(&b, '}');
    char p[1100], tmp[1110]; edits_path(p, sizeof p); snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE *f = fopen(tmp, "wb");
    if (f) {
        int ok = fwrite(b.p ? b.p : "", 1, b.n, f) == b.n; if (fclose(f)) ok = 0;
        if (ok) { remove(p); if (rename(tmp, p)) app_log("Couldn't save the take edits (%s)", p); }
        else { remove(tmp); app_log("Couldn't save the take edits (%s)", p); }
    }
    free(b.p);
}

/* -- reading edits.json: just the shape edits_save writes */
static const char *jw(const char *p) { while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++; return p; }
static const char *jstr(const char *p, char *out, size_t n) {          /* p at '"'; returns after the closing quote */
    size_t o = 0; if (*p != '"') return NULL; p++;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\') {
            c = *p++;
            if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
            else if (c == 'u') {
                unsigned v = 0; for (int k = 0; k < 4 && isxdigit((unsigned char)*p); k++, p++) v = v * 16 + (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10));
                if (v < 0x80) c = (char)v;
                else if (v < 0x800) { if (o + 2 < n) { out[o++] = (char)(0xC0 | (v >> 6)); out[o++] = (char)(0x80 | (v & 63)); } continue; }
                else { if (o + 3 < n) { out[o++] = (char)(0xE0 | (v >> 12)); out[o++] = (char)(0x80 | ((v >> 6) & 63)); out[o++] = (char)(0x80 | (v & 63)); } continue; }
            } else if (!c) return NULL;
        }
        if (o + 1 < n) out[o++] = c;
    }
    if (*p != '"') return NULL;
    out[o] = 0;
    return p + 1;
}
static const char *jskip(const char *p) {                               /* any value */
    p = jw(p);
    if (*p == '"') { static char t[4096]; return jstr(p, t, sizeof t); }
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']'; p = jw(p + 1);
        while (p && *p && *p != close) {
            if (close == '}') { static char t[4096]; p = jstr(jw(p), t, sizeof t); if (!p) return NULL; p = jw(p); if (*p != ':') return NULL; p++; }
            p = jskip(p); if (!p) return NULL; p = jw(p); if (*p == ',') p = jw(p + 1);
        }
        return p && *p == close ? p + 1 : NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}
static void edits_load(void) {
    char path[1100]; edits_path(path, sizeof path);
    FILE *f = fopen(path, "rb"); if (!f) return;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *d = malloc((size_t)n + 1); if (!d) { fclose(f); return; }
    size_t got = fread(d, 1, (size_t)n, f); d[got] = 0; fclose(f);
    const char *p = strstr(d, "\"takes\"");
    if (p) p = jw(p + 7);
    if (p && *p == ':') p = jw(p + 1);
    if (!p || *p != '{') { app_log("Take edits: %s isn't readable, so it's not used", path); free(d); return; }
    p = jw(p + 1);
    while (p && *p == '"') {
        char key[1200]; p = jstr(p, key, sizeof key); if (!p) break;
        p = jw(p); if (*p != ':') break; p = jw(p + 1); if (*p != '{') break; p = jw(p + 1);
        cp_take_edit e; memset(&e, 0, sizeof e);
        while (p && *p == '"') {
            char k[64]; p = jstr(p, k, sizeof k); if (!p) break; p = jw(p); if (*p != ':') { p = NULL; break; } p = jw(p + 1);
            if (!strcmp(k, "trk") && *p == '{') {
                p = jw(p + 1);
                while (p && *p == '"') {
                    char nk[16], nv[64]; p = jstr(p, nk, sizeof nk); if (!p) break; p = jw(p); if (*p != ':') { p = NULL; break; }
                    p = jstr(jw(p + 1), nv, sizeof nv); if (!p) break;
                    int t = atoi(nk); if (t >= 1 && t <= CP_MAX_TRACKS) { e.names_set |= 1u << (t - 1); snprintf(e.track_names[t - 1], sizeof e.track_names[0], "%s", nv); }
                    p = jw(p); if (*p == ',') p = jw(p + 1);
                }
                if (p && *p == '}') p++;
            } else if (*p == '"') {
                char v[128]; p = jstr(p, v, sizeof v); if (!p) break;
                if (!strcmp(k, "scene")) { e.set |= CP_EDIT_SCENE; snprintf(e.scene, sizeof e.scene, "%s", v); }
                else if (!strcmp(k, "take")) { e.set |= CP_EDIT_TAKE; snprintf(e.take, sizeof e.take, "%s", v); }
                else if (!strcmp(k, "note")) { e.set |= CP_EDIT_NOTE; snprintf(e.note, sizeof e.note, "%s", v); }
                else if (!strcmp(k, "ub")) { e.set |= CP_EDIT_UB; e.userbits = (uint32_t)strtoul(v, NULL, 16); }
            } else if (!strncmp(p, "true", 4) || !strncmp(p, "false", 5)) {
                if (!strcmp(k, "circled")) { e.set |= CP_EDIT_CIRCLED; e.circled = *p == 't'; }
                p += *p == 't' ? 4 : 5;
            } else p = jskip(p);
            if (!p) break;
            p = jw(p); if (*p == ',') p = jw(p + 1);
        }
        if (!p || *p != '}') break;
        p = jw(p + 1); if (*p == ',') p = jw(p + 1);
        if (e.set || e.names_set) { edit_t *x = edit_get(key); if (x) x->e = e; }
    }
    free(d);
}

static void wav_info_apply(cp_wav_info *w, const cp_take_edit *e) {
    if (e->set & CP_EDIT_SCENE) snprintf(w->scene, sizeof w->scene, "%s", e->scene);
    if (e->set & CP_EDIT_TAKE) snprintf(w->take, sizeof w->take, "%s", e->take);
    if (e->set & CP_EDIT_NOTE) snprintf(w->note, sizeof w->note, "%s", e->note);
    if (e->set & CP_EDIT_CIRCLED) w->circled = e->circled;
    if (e->set & CP_EDIT_UB) { w->userbits = e->userbits; w->has_ub = 1; }
    for (int i = 0; i < CP_MAX_TRACKS && i < w->channels; i++) if ((e->names_set >> i) & 1) snprintf(w->names[i], sizeof w->names[i], "%s", e->track_names[i]);
}
/* An imported file's info: as read, with its edit. */
static void edits_apply_imp(imported_t *m) {
    m->w = m->orig;
    char k[1300]; wav_key(k, sizeof k, m);
    const edit_t *e = edit_find(k);
    if (e) wav_info_apply(&m->w, &e->e);
}
/* A card's takes: as read, with their edits. */
static void edits_apply_card(card_t *k) {
    int n = cp_card_take_count(k->c);
    for (int j = 0; j < n; j++) {
        char key[1300]; take_key(key, sizeof key, k, j);
        cp_card_revert_take(k->c, j);
        const edit_t *e = edit_find(key);
        if (e) cp_card_edit_take(k->c, j, &e->e);
    }
}
/* The fields an edit sets, as the takes JSON's "edited" list. */
static void edited_json(buf *b, const cp_take_edit *e) {
    js_key(b, "edited"); js_open(b, '[');
    if (e) {
        if (e->set & CP_EDIT_SCENE) { js_comma(b); js_str(b, "scene"); }
        if (e->set & CP_EDIT_TAKE) { js_comma(b); js_str(b, "take"); }
        if (e->set & CP_EDIT_NOTE) { js_comma(b); js_str(b, "note"); }
        if (e->set & CP_EDIT_CIRCLED) { js_comma(b); js_str(b, "circled"); }
        if (e->set & CP_EDIT_UB) { js_comma(b); js_str(b, "ub"); }
        if (e->names_set) { js_comma(b); js_str(b, "names"); }
    }
    js_close(b, ']');
}

static int import_one(const char *path, const char *root) {
    for (int i = 0; i < g_nimp; i++) if (!strcmp(g_imp[i].path, path)) return 0;
    cp_wav_info w; char err[256];
    if (cp_wav_info_read(path, &w, err, sizeof err)) return -1;
    if (g_nimp == g_capimp) {
        int c = g_capimp ? g_capimp * 2 : 64;
        imported_t *p = realloc(g_imp, sizeof *p * (size_t)c); if (!p) return -1;
        g_imp = p; g_capimp = c;
    }
    imported_t *m = &g_imp[g_nimp++];
    memset(m, 0, sizeof *m);
    snprintf(m->path, sizeof m->path, "%s", path); m->w = w; m->orig = w;
    snprintf(m->root, sizeof m->root, "%s", root);
    volume_name(root, m->rootName, sizeof m->rootName);
    struct stat st; m->bytes = stat(path, &st) == 0 ? (uint64_t)st.st_size : 0;
    edits_apply_imp(m);
    return 1;
}
static void import_scan(const char *path, const char *root, int depth, int *added, int *failed) {
    if (dir_exists(path)) {
        if (depth >= 4) return;
        DIR *d = opendir(path); if (!d) return;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char p[1100]; snprintf(p, sizeof p, "%s/%s", path, e->d_name);
            import_scan(p, root, depth + 1, added, failed);
        }
        closedir(d);
        return;
    }
    size_t l = strlen(path);
    if (l < 5 || strcasecmp(path + l - 4, ".wav")) return;
    int r = import_one(path, root);
    if (r > 0) (*added)++; else if (r < 0) (*failed)++;
}

static void find_cards(buf *out) {
    char roots[64][512]; int n = card_search_roots(roots, 64);
    int added = 0; char mirrors[8][512]; int nm = 0;
#ifdef _WIN32
    const char *sys = getenv("SystemDrive");
#endif
    for (int i = 0; i < n; i++) {
        char p[1100]; int here = 0;
        snprintf(p, sizeof p, "%s/ZFILES/ZDIR.ZZZ", roots[i]);
        char q[1100]; snprintf(q, sizeof q, "%s/ZDIR.ZZZ", roots[i]);
        if (file_exists(p) || file_exists(q)) { if (add_card(roots[i], 0) == 1) added++; continue; }
        DIR *d = opendir(roots[i]);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                if (e->d_name[0] == '.') continue;
                char sub[1100]; snprintf(sub, sizeof sub, "%s/%s/ZDIR.ZZZ", roots[i], e->d_name);
                if (file_exists(sub)) {
                    char cp[1100]; snprintf(cp, sizeof cp, "%s/%s", roots[i], e->d_name);
                    here++; if (add_card(cp, 0) == 1) added++;
                }
            }
            closedir(d);
        }
#ifdef _WIN32
        if (sys && !strncasecmp(roots[i], sys, 2)) continue;    /* don't wade through C:\ */
#endif
        int checked = 0;
        /* A Nova's mirror card is always named Nova_<size> (e.g. Nova_128): no need to look inside,
           and it's the one Conform takes its recorder files from. */
        char vn[256]; volume_name(roots[i], vn, sizeof vn);
        int nova = !strncasecmp(vn, "Nova_", 5);
        if (!here && nm < 8 && (nova || mirror_scan(roots[i], 0, &checked))) {
            if (nova) { memmove(mirrors[1], mirrors[0], sizeof mirrors[0] * (size_t)nm); snprintf(mirrors[0], 512, "%s", roots[i]); nm++; }
            else snprintf(mirrors[nm++], 512, "%s", roots[i]);
        }
    }
    if (!added && !nm) app_log("No Zaxcom cards found");
    js_open(out, '{'); js_kint(out, "added", added);
    js_key(out, "mirrors"); js_open(out, '[');
    for (int i = 0; i < nm; i++) { js_comma(out); js_str(out, mirrors[i]); }
    js_close(out, ']'); js_close(out, '}');
}

/* ========================================================== takes JSON */

static void tc_string(char *dst, uint64_t samples, uint32_t rate, int fps) { cp_timecode_string(dst, samples, rate, fps, ':'); }

static void takes_json(buf *b) {
    js_open(b, '{');
    js_kint(b, "version", g_cards_version);
    js_key(b, "cards"); js_open(b, '[');
    for (int i = 0; i < g_ncards; i++) {
        card_t *k = &g_cards[i];
        js_comma(b); js_open(b, '{');
        js_kint(b, "id", k->id); js_kstr(b, "path", k->path); js_kstr(b, "label", k->label); js_kbool(b, "tx", k->tx);
        js_knum(b, "capacity", (double)cp_card_capacity_bytes(k->c));
        js_close(b, '}');
    }
    if (g_nimp) { js_comma(b); buf_str(b, "{\"id\":-1,\"path\":\"\",\"label\":\"Imported Audio\",\"tx\":false,\"imported\":true,\"capacity\":0}"); }
    js_close(b, ']');
    js_key(b, "postColumns"); js_open(b, '[');           /* what the post report can have */
    for (int i = 0; i < cp_post_column_count(); i++) {
        js_comma(b); js_open(b, '{');
        js_kstr(b, "id", cp_post_column_id(i)); js_kstr(b, "label", cp_post_column_label(i));
        js_kstr(b, "desc", cp_post_column_desc(i)); js_kint(b, "group", cp_post_column_group(i));
        js_kbool(b, "def", cp_post_column_default(i));
        js_close(b, '}');
    }
    js_close(b, ']');
    js_key(b, "takes"); js_open(b, '[');
    for (int i = 0; i < g_ncards; i++) {
        card_t *k = &g_cards[i];
        int n = cp_card_take_count(k->c);
        for (int j = 0; j < n; j++) {
            const cp_take *t = cp_card_take(k->c, j);
            char tc[32], etc[32] = "";
            tc_string(tc, t->tc_samples, t->sample_rate, t->fps_index);
            double pull = (t->fps_index == 0 || t->fps_index == 3) ? 1.001 : 1.0;
            uint64_t day = (uint64_t)t->sample_rate * 86400u;
            if (day) tc_string(etc, (t->tc_samples + (uint64_t)llround((double)t->samples / pull)) % day, t->sample_rate, t->fps_index);
            js_comma(b); js_open(b, '{');
            js_kint(b, "card", k->id); js_kint(b, "index", j);
            js_kint(b, "folder", t->folder); js_kstr(b, "folderName", t->folder_name); js_kint(b, "slot", t->slot);
            js_kstr(b, "scene", t->scene); js_kstr(b, "take", t->take); js_kstr(b, "note", t->note);
            js_kint(b, "rate", t->sample_rate); js_kint(b, "tracks", t->ntracks); js_kint(b, "mask", t->track_mask);
            js_key(b, "names"); js_open(b, '[');
            for (int s = 0; s < CP_MAX_TRACKS; s++) if ((t->track_mask >> s) & 1) {
                char nm[48]; const char *x = cp_take_track_name(t, s);
                if (x && *x) snprintf(nm, sizeof nm, "%d:%s", s + 1, x); else snprintf(nm, sizeof nm, "%d", s + 1);
                js_comma(b); js_str(b, nm);
            }
            js_close(b, ']');
            js_kstr(b, "tc", tc); js_kstr(b, "tcEnd", etc); js_kstr(b, "fps", cp_fps_label(t->fps_index));
            js_knum(b, "seconds", t->sample_rate ? (double)t->samples / t->sample_rate : 0);
            js_knum(b, "bytes", (double)t->size_lba * 512.0);
            js_kbool(b, "tx", t->source == CP_SOURCE_TRANSMITTER);
            js_kstr(b, "unit", t->source == CP_SOURCE_TRANSMITTER ? k->label : "");
            char ub[16]; snprintf(ub, sizeof ub, "%08X", t->userbits); js_kstr(b, "ub", ub);
            js_knum(b, "startSec", t->sample_rate ? (double)t->tc_samples / t->sample_rate * pull : 0);
            js_kbool(b, "recovered", t->trx_recovered);
            js_kbool(b, "circled", t->circled);
            {   /* the user's edits: which fields, and what the card says */
                char key[1300]; take_key(key, sizeof key, k, j);
                const edit_t *e = edit_find(key);
                edited_json(b, e ? &e->e : NULL);
                if (e) {
                    const cp_take *o = cp_card_take_original(k->c, j);
                    js_key(b, "orig"); js_open(b, '{');
                    js_kstr(b, "scene", o->scene); js_kstr(b, "take", o->take); js_kstr(b, "note", o->note); js_kbool(b, "circled", o->circled);
                    char u[16]; snprintf(u, sizeof u, "%08X", o->userbits); js_kstr(b, "ub", u);
                    js_key(b, "names"); js_open(b, '[');
                    for (int s2 = 0; s2 < CP_MAX_TRACKS; s2++) if ((o->track_mask >> s2) & 1) {
                        char nm[48]; if (o->track_names[s2][0]) snprintf(nm, sizeof nm, "%d:%s", s2 + 1, o->track_names[s2]); else snprintf(nm, sizeof nm, "%d", s2 + 1);
                        js_comma(b); js_str(b, nm);
                    }
                    js_close(b, ']');
                    js_close(b, '}');
                }
            }
            js_close(b, '}');
        }
    }
    for (int i = 0; i < g_nimp; i++) {
        const cp_wav_info *w = &g_imp[i].w;
        int fps = w->fps_index < 0 ? 0 : w->fps_index;
        char tc[32], etc[32] = "", folder[256] = "";
        tc_string(tc, w->tc_samples, w->rate, fps);
        double pull = (fps == 0 || fps == 3) ? 1.001 : 1.0;
        uint64_t day = (uint64_t)w->rate * 86400u;
        if (day) tc_string(etc, (w->tc_samples + (uint64_t)llround((double)w->frames / pull)) % day, w->rate, fps);
        const char *end = strrchr(g_imp[i].path, '/');
        if (end) { const char *st = end; while (st > g_imp[i].path && st[-1] != '/') st--; snprintf(folder, sizeof folder, "%.*s", (int)(end - st), st); }
        js_comma(b); js_open(b, '{');
        js_kint(b, "card", -1); js_kint(b, "index", i); js_kint(b, "folder", 0); js_kstr(b, "folderName", folder);
        js_kint(b, "slot", i + 1); js_kstr(b, "scene", w->scene); js_kstr(b, "take", w->take); js_kstr(b, "note", w->note);
        js_kint(b, "rate", w->rate); js_kint(b, "tracks", w->channels); js_kint(b, "mask", 0);
        js_key(b, "names"); js_open(b, '[');
        for (int c = 0; c < w->channels && c < CP_MAX_TRACKS; c++) {
            char nm[64]; if (w->names[c][0]) snprintf(nm, sizeof nm, "%d:%s", c + 1, w->names[c]); else snprintf(nm, sizeof nm, "%d", c + 1);
            js_comma(b); js_str(b, nm);
        }
        js_close(b, ']');
        js_kstr(b, "tc", tc); js_kstr(b, "tcEnd", etc); js_kstr(b, "fps", w->fps_index < 0 ? "" : cp_fps_label(w->fps_index));
        js_knum(b, "seconds", w->rate ? (double)w->frames / w->rate : 0);
        js_knum(b, "bytes", (double)g_imp[i].bytes);
        js_kbool(b, "tx", 0); js_kstr(b, "unit", "");
        char ub[16] = ""; if (w->has_ub) snprintf(ub, sizeof ub, "%08X", w->userbits); js_kstr(b, "ub", ub);
        js_knum(b, "startSec", w->rate ? (double)w->tref / w->rate : 0);
        js_kbool(b, "imported", 1); js_kstr(b, "file", g_imp[i].path); js_kstr(b, "root", g_imp[i].root); js_kstr(b, "rootName", g_imp[i].rootName); js_kstr(b, "date", w->date);
        const imported_t *m = &g_imp[i];
        js_kbool(b, "circled", w->circled);
        {
            char key[1300]; wav_key(key, sizeof key, m);
            const edit_t *e = edit_find(key);
            edited_json(b, e ? &e->e : NULL);
            if (e) {
                const cp_wav_info *o = &m->orig;
                js_key(b, "orig"); js_open(b, '{');
                js_kstr(b, "scene", o->scene); js_kstr(b, "take", o->take); js_kstr(b, "note", o->note); js_kbool(b, "circled", o->circled);
                char u[16] = ""; if (o->has_ub) snprintf(u, sizeof u, "%08X", o->userbits); js_kstr(b, "ub", u);
                js_key(b, "names"); js_open(b, '[');
                for (int c = 0; c < o->channels && c < CP_MAX_TRACKS; c++) {
                    char nm[64]; if (o->names[c][0]) snprintf(nm, sizeof nm, "%d:%s", c + 1, o->names[c]); else snprintf(nm, sizeof nm, "%d", c + 1);
                    js_comma(b); js_str(b, nm);
                }
                js_close(b, ']');
                js_close(b, '}');
            }
        }
        js_kstr(b, "dropState", m->drop_state == 2 ? "done" : m->drop_state < 0 ? "failed" : "checking");
        js_key(b, "drops"); js_open(b, '[');
        int unchecked = 0;
        if (m->drop_state == 2)
            for (int c = 0; c < m->drop.channels; c++) {
                const cp_dropout_track *t = &m->drop.track[c];
                if (!t->checked) { unchecked++; continue; }
                if (!t->count) continue;
                js_comma(b); js_open(b, '{');
                js_kint(b, "track", c + 1); js_kint(b, "count", t->count); js_knum(b, "seconds", t->seconds);
                js_key(b, "at"); js_open(b, '[');
                for (int k = 0; k < t->count && k < CP_DROPOUT_EVENTS; k++) {
                    js_comma(b); buf_fmt(b, "[%.4f,%.2f]", (double)t->ev[k].start / m->drop.rate, t->ev[k].frames * 1000.0 / m->drop.rate);
                }
                js_close(b, ']'); js_close(b, '}');
            }
        js_close(b, ']');
        js_kint(b, "unchecked", unchecked);
        js_close(b, '}');
    }
    js_close(b, ']');
    js_close(b, '}');
}

/* ======================================================= RF dropout check */

typedef struct { char path[1024]; int serial; } drop_ctx;

/* The files dropout-check threads have open right now (eject waits for them). */
static char g_drop_open[16][1024];

static int drop_open_slot(const char *path) {
    mutex_lock(g_lock);
    int k = -1;
    for (int i = 0; i < 16; i++) if (!g_drop_open[i][0]) { snprintf(g_drop_open[i], sizeof g_drop_open[i], "%s", path); k = i; break; }
    mutex_unlock(g_lock);
    return k;
}
static void drop_close_slot(int k) { if (k >= 0) { mutex_lock(g_lock); g_drop_open[k][0] = 0; mutex_unlock(g_lock); } }

static int on_volume(const char *path, const char *root) {
    size_t l = strlen(root);
    while (l > 1 && (root[l - 1] == '/' || root[l - 1] == '\\')) l--;
    if (strncmp(path, root, l)) return 0;
    return !path[l] || path[l] == '/' || path[l] == '\\' || (l && (root[l - 1] == '/' || root[l - 1] == '\\'));
}

/* Also stops the scan when its file has been removed from the list. */
static int drop_progress(void *ctx, uint64_t done, uint64_t total, const char *what) {
    drop_ctx *d = ctx; (void)what;
    int found = 0;
    mutex_lock(g_lock);
    for (int i = 0; i < g_nimp; i++) if (g_imp[i].drop_serial == d->serial && g_imp[i].drop_state == 1) {
        g_imp[i].drop_frac = total ? (double)done / (double)total : 1; found = 1; break;
    }
    mutex_unlock(g_lock);
    return !found;
}

static void *drop_worker(void *arg) {
    (void)arg;
    for (;;) {
        char path[1024] = ""; int found = 0, serial = 0;
        mutex_lock(g_lock);
        for (int i = 0; i < g_nimp; i++) if (g_imp[i].drop_state == 0) {
            g_imp[i].drop_state = 1; g_imp[i].drop_serial = serial = ++g_drop_serial;
            snprintf(path, sizeof path, "%s", g_imp[i].path); found = 1; break;
        }
        if (!found) g_drop_running--;
        mutex_unlock(g_lock);
        if (!found) return NULL;
        cp_dropout_report *rep = calloc(1, sizeof *rep);
        char err[256] = "";
        drop_ctx dc; snprintf(dc.path, sizeof dc.path, "%s", path); dc.serial = serial;
        int slot = drop_open_slot(path);
        int rc = rep ? cp_dropouts_scan(path, 0, rep, drop_progress, &dc, err, sizeof err) : -1;
        drop_close_slot(slot);
        int tracks = 0, total = 0;
        int last = 0, nfiles = 0, nwith = 0, removed = 1;
        mutex_lock(g_lock);
        for (int i = 0; i < g_nimp; i++) if (g_imp[i].drop_serial == serial && g_imp[i].drop_state == 1) {   /* unless it was removed meanwhile */
            if (rc == 0) { g_imp[i].drop = *rep; g_imp[i].drop_state = 2; }
            else g_imp[i].drop_state = -1;
            g_imp[i].drop_frac = 1; removed = 0;
            break;
        }
        /* The last file of this check: say it's finished. */
        int pending = 0;
        for (int i = 0; i < g_nimp; i++) if (g_imp[i].drop_batch == g_drop_batch) {
            if (g_imp[i].drop_state == 0 || g_imp[i].drop_state == 1) pending++;
            else {
                nfiles++;
                int any = 0; for (int c = 0; c < g_imp[i].drop.channels; c++) any |= g_imp[i].drop.track[c].count > 0;
                nwith += g_imp[i].drop_state == 2 && any;
            }
        }
        last = pending == 0 && g_drop_told != g_drop_batch;    /* once, even if several scans stop together */
        if (last) g_drop_told = g_drop_batch;
        long long took = now_ms() - g_drop_started;
        g_cards_version++;
        mutex_unlock(g_lock);
        if (rc == 0) for (int c = 0; c < rep->channels; c++) if (rep->track[c].count) { tracks++; total += rep->track[c].count; }
        const char *name = strrchr(path, '/'); name = name ? name + 1 : path;
        if (removed) rc = 0, tracks = 0;          /* removed from the list: its scan just stops */
        if (rc) app_log("Dropout check: couldn't read %s (%s)", name, err);
        else if (tracks) app_log("Dropout check: %s has %d dropout%s on %d track%s", name, total, total == 1 ? "" : "s", tracks, tracks == 1 ? "" : "s");
        if (last && nfiles == 0) app_log("Dropout check stopped: its files were removed.");
        else if (last) {
            char t[64]; double sec = took / 1000.0;
            if (sec < 60) snprintf(t, sizeof t, "%.1f s", sec); else snprintf(t, sizeof t, "%d min %d s", (int)(sec / 60), (int)sec % 60);
            if (nwith) app_log("Dropout check finished: %d file%s in %s, dropouts in %d.", nfiles, nfiles == 1 ? "" : "s", t, nwith);
            else app_log("Dropout check finished: %d file%s in %s, no dropouts.", nfiles, nfiles == 1 ? "" : "s", t);
        }
        free(rep);
    }
}

/* Several files at once: up to one thread per CPU core (at most 6), each taking the next
   unchecked file. */
static void drop_check_start(void) {
    /* Files queued while a check is under way join it; otherwise this starts a new one. */
    mutex_lock(g_lock);
    int active = 0;
    for (int i = 0; i < g_nimp; i++)
        if (g_imp[i].drop_batch == g_drop_batch && g_drop_batch && (g_imp[i].drop_state == 0 || g_imp[i].drop_state == 1)) active = 1;
    int fresh = 0;
    for (int i = 0; i < g_nimp; i++) if (g_imp[i].drop_state == 0 && (!g_imp[i].drop_batch || g_imp[i].drop_batch != g_drop_batch)) fresh = 1;
    if (fresh && !active) { g_drop_batch++; g_drop_started = now_ms(); }
    for (int i = 0; i < g_nimp; i++) if (g_imp[i].drop_state == 0) { g_imp[i].drop_batch = g_drop_batch; g_imp[i].drop_frac = 0; }
    mutex_unlock(g_lock);
    int want = cpu_count(); if (want > 6) want = 6;
    for (;;) {
        mutex_lock(g_lock);
        int queued = 0;
        for (int i = 0; i < g_nimp; i++) queued += g_imp[i].drop_state == 0;
        int start = g_drop_running < want && queued > g_drop_running;
        if (start) g_drop_running++;
        mutex_unlock(g_lock);
        if (!start) break;
        if (thread_start(drop_worker, NULL)) { mutex_lock(g_lock); g_drop_running--; mutex_unlock(g_lock); break; }
    }
}

/* ======================================================= playback */

/* Deletes the temporary playback folder's contents (only ever inside g_play_dir). */
static void rm_tree(const char *dir, int depth) {
    if (depth > 3) return;
    DIR *d = opendir(dir); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[1400]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (dir_exists(p)) { rm_tree(p, depth + 1); rmdir(p); } else remove(p);
    }
    closedir(d);
}

typedef struct { int card, index; char dir[1200]; } prep_arg;

static void *prep_worker(void *arg) {
    prep_arg *a = arg;
    char err[256] = ""; int rc = -1;
    mutex_lock(g_lock);
    card_t *k = card_by_id(a->card);
    const cp_take *t = k ? cp_card_take(k->c, a->index) : NULL;
    cp_card *c = k ? k->c : NULL;
    mutex_unlock(g_lock);
    if (t) {
        cp_options o; cp_options_default(&o);
        o.out_dir = a->dir; o.layout = CP_POLY; o.rf64 = 1; o.bits = 24;
        rc = cp_convert_take(c, t, &o, NULL, NULL, err, sizeof err);
    } else snprintf(err, sizeof err, "That take is no longer loaded.");
    char found[1400] = "";
    if (rc > 0) {                         /* the take's WAV, wherever the naming put it */
        DIR *d = opendir(a->dir); struct dirent *e;
        while (d && (e = readdir(d))) {
            char p[1400]; snprintf(p, sizeof p, "%s/%s", a->dir, e->d_name);
            size_t l = strlen(e->d_name);
            if (l > 4 && !strcasecmp(e->d_name + l - 4, ".wav")) { snprintf(found, sizeof found, "%s", p); break; }
            if (e->d_name[0] != '.' && dir_exists(p)) {
                DIR *d2 = opendir(p); struct dirent *f;
                while (d2 && (f = readdir(d2))) { size_t m = strlen(f->d_name); if (m > 4 && !strcasecmp(f->d_name + m - 4, ".wav")) { snprintf(found, sizeof found, "%s/%s", p, f->d_name); break; } }
                if (d2) closedir(d2);
                if (found[0]) break;
            }
        }
        if (d) closedir(d);
    }
    mutex_lock(g_lock);
    if (found[0]) { snprintf(g_prep.path, sizeof g_prep.path, "%s", found); g_prep.state = 2; }
    else { g_prep.state = -1; snprintf(g_prep.err, sizeof g_prep.err, "%s", err[0] ? err : "Couldn't prepare that take for playback."); }
    mutex_unlock(g_lock);
    free(a);
    return NULL;
}

static void *peaks_worker(void *arg) {
    char *path = arg;
    int bins = 0, nch = 0;
    mutex_lock(g_lock); bins = g_peaks.bins; nch = g_peaks.nch; mutex_unlock(g_lock);
    float *data = calloc((size_t)bins * (size_t)nch, sizeof(float));
    char err[256];
    int rc = data ? cp_wav_peaks(path, bins, nch, data, NULL, NULL, err, sizeof err) : -1;
    mutex_lock(g_lock);
    if (!strcmp(g_peaks.path, path)) {
        free(g_peaks.data); g_peaks.data = rc == 0 ? data : NULL; g_peaks.state = rc == 0 ? 2 : -1;
        if (rc) free(data);
    } else free(data);                          /* another file was opened meanwhile */
    mutex_unlock(g_lock);
    free(path);
    return NULL;
}

static void play_info_json(buf *b, const char *path, const cp_wav_info *w) {
    js_open(b, '{');
    js_kstr(b, "path", path);
    js_kint(b, "rate", w->rate); js_kint(b, "channels", w->channels); js_knum(b, "frames", (double)w->frames);
    int fps = w->fps_index < 0 ? 0 : w->fps_index;
    char tc[32]; tc_string(tc, w->tc_samples, w->rate, fps);
    js_kstr(b, "tc", tc); js_kint(b, "fps", w->fps_index); js_knum(b, "tcSamples", (double)w->tc_samples);
    js_kstr(b, "scene", w->scene); js_kstr(b, "take", w->take);
    js_key(b, "names"); js_open(b, '[');
    for (int c = 0; c < w->channels && c < CP_MAX_TRACKS; c++) { js_comma(b); js_str(b, w->names[c]); }
    js_close(b, ']');
    js_close(b, '}');
}

/* POST play/open {path}: a WAV's details. POST play/prepare {take}: start (or check) turning a card take into a WAV. */
static void api_play(const char *what, request *r, response *s) {
    if (!strcmp(what, "open")) {
        const char *p = req_param(r, "path");
        cp_wav_info w; char err[256];
        if (!p || cp_wav_info_read(p, &w, err, sizeof err)) { resp_error(s, 400, p ? err : "no file"); return; }
        buf b = {0}; play_info_json(&b, p, &w); resp_json(s, &b); return;
    }
    if (!strcmp(what, "prepare")) {
        const char *id = req_param(r, "take");
        int card = 0, index = -1;
        if (!id || sscanf(id, "%d:%d", &card, &index) != 2 || card <= 0) { resp_error(s, 400, "bad take"); return; }
        mutex_lock(g_lock);
        int busy = g_job.running, same = !strcmp(g_prep.id, id), state = g_prep.state;
        char path[1100], err[256]; snprintf(path, sizeof path, "%s", g_prep.path); snprintf(err, sizeof err, "%s", g_prep.err);
        mutex_unlock(g_lock);
        buf b = {0}; js_open(&b, '{');
        if (same && state == 2) {
            cp_wav_info w; char e2[256];
            if (cp_wav_info_read(path, &w, e2, sizeof e2) == 0) { js_kstr(&b, "state", "ready"); js_key(&b, "info"); play_info_json(&b, path, &w); }
            else { js_kstr(&b, "state", "failed"); js_kstr(&b, "error", e2); }
        } else if (same && state == 1) js_kstr(&b, "state", "working");
        else if (same && state == -1) { js_kstr(&b, "state", "failed"); js_kstr(&b, "error", err); mutex_lock(g_lock); g_prep.id[0] = 0; mutex_unlock(g_lock); }
        else if (state == 1) js_kstr(&b, "state", "busy");
        else if (busy) { js_kstr(&b, "state", "failed"); js_kstr(&b, "error", "Wait for the current job to finish, then play this take."); }
        else {
            prep_arg *a = calloc(1, sizeof *a);
            if (a) {
                a->card = card; a->index = index;
                snprintf(a->dir, sizeof a->dir, "%s/take-%d-%d", g_play_dir, card, index);
                mutex_lock(g_lock);
                snprintf(g_prep.id, sizeof g_prep.id, "%s", id); g_prep.state = 1; g_prep.path[0] = g_prep.err[0] = 0;
                mutex_unlock(g_lock);
                if (thread_start(prep_worker, a)) { free(a); mutex_lock(g_lock); g_prep.state = -1; snprintf(g_prep.err, sizeof g_prep.err, "Couldn't start."); mutex_unlock(g_lock); }
            }
            js_kstr(&b, "state", "working");
        }
        js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(what, "peaks")) {             /* the waveform: {state, bins, tracks: [[0..255, …], …]} */
        const char *p = req_param(r, "path");
        int bins = (int)req_num(r, "bins", 800); if (bins < 50) bins = 50; if (bins > 4000) bins = 4000;
        cp_wav_info w; char err[256];
        if (!p || cp_wav_info_read(p, &w, err, sizeof err)) { resp_error(s, 404, p ? err : "no file"); return; }
        buf b = {0}; js_open(&b, '{');
        mutex_lock(g_lock);
        int same = !strcmp(g_peaks.path, p) && g_peaks.bins == bins;
        if (same && g_peaks.state == 2) {
            js_kstr(&b, "state", "ready"); js_kint(&b, "bins", bins);
            js_key(&b, "tracks"); js_open(&b, '[');
            for (int c = 0; c < g_peaks.nch; c++) {
                js_comma(&b); js_open(&b, '[');
                for (int k = 0; k < bins; k++) {
                    float v = g_peaks.data[(size_t)c * (size_t)bins + (size_t)k];
                    /* on a decibel scale (-60 dB to full scale), so quiet dialogue still shows */
                    float d = v > 0.001f ? (20.0f * log10f(v) + 60.0f) / 60.0f : 0;
                    js_comma(&b); buf_fmt(&b, "%d", (int)(d >= 1 ? 255 : d * 255 + 0.5f));
                }
                js_close(&b, ']');
            }
            js_close(&b, ']');
        } else if (same && g_peaks.state == 1) js_kstr(&b, "state", "working");
        else if (same && g_peaks.state == -1) js_kstr(&b, "state", "failed");
        else {
            snprintf(g_peaks.path, sizeof g_peaks.path, "%s", p);
            g_peaks.bins = bins; g_peaks.nch = w.channels < 32 ? w.channels : 32; g_peaks.state = 1;
            free(g_peaks.data); g_peaks.data = NULL;
            char *arg = malloc(strlen(p) + 1);
            if (arg) { strcpy(arg, p); if (thread_start(peaks_worker, arg)) { free(arg); g_peaks.state = -1; } }
            js_kstr(&b, "state", "working");
        }
        mutex_unlock(g_lock);
        js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(what, "pcm")) {               /* frames [start, start+n) interleaved float32 */
        const char *p = req_param(r, "path");
        double start = req_num(r, "start", 0), n = req_num(r, "n", 0);
        if (!p || n <= 0 || start < 0) { resp_error(s, 400, "bad request"); return; }
        if (!g_play || strcmp(g_play_path, p)) {
            cp_wav_reader_close(g_play); g_play = NULL;
            char err[256]; g_play = cp_wav_reader_open(p, NULL, err, sizeof err);
            if (!g_play) { resp_error(s, 404, err); return; }
            snprintf(g_play_path, sizeof g_play_path, "%s", p);
        }
        cp_wav_info w; char err[256];
        if (cp_wav_info_read(p, &w, err, sizeof err)) { resp_error(s, 404, err); return; }
        size_t frames = (size_t)n; if (frames > (size_t)w.rate * 10) frames = (size_t)w.rate * 10;
        float *out = malloc(frames * (size_t)w.channels * sizeof(float));
        if (!out) { resp_error(s, 500, "out of memory"); return; }
        long got = cp_wav_reader_read(g_play, (uint64_t)start, frames, out);
        if (got < 0) { free(out); resp_error(s, 500, "read error"); return; }
        buf_free(&s->body);
        buf_add(&s->body, out, frames * (size_t)w.channels * sizeof(float));
        free(out);
        s->status = 200; s->type = "application/octet-stream";
        return;
    }
    resp_error(s, 404, "unknown request");
}

/* ================================================================= jobs */

static void job_begin_phase(const char *name, double base, double share) {
    mutex_lock(g_lock);
    snprintf(g_job.phase, sizeof g_job.phase, "%s", name);
    g_job.base = base; g_job.share = share; g_job.phase_started = now_ms();
    mutex_unlock(g_lock);
}

typedef struct { double base, span; char label[160]; } prog_ctx;
static int on_progress(void *ctx, uint64_t done, uint64_t total, const char *what) {
    (void)what;
    prog_ctx *p = ctx;
    mutex_lock(g_lock);
    g_job.progress = p->base + p->span * (total ? (double)done / (double)total : 1.0);
    snprintf(g_job.label, sizeof g_job.label, "%s", p->label);
    int cancel = g_job.cancel;
    mutex_unlock(g_lock);
    return cancel;
}

typedef struct { int card, index; } take_ref;

typedef struct {
    cp_options o;
    char out[1024], from[32], to[32];
    char conv[1100];          /* <out>/Converted: where Convert writes */
    int report;
} conv_opts;

static int valid_tc(const char *s) {
    if (!s || !*s) return 1;
    int v[4], n = 0; const char *p = s;
    while (*p && n < 4) {
        if (!isdigit((unsigned char)*p)) return 0;
        v[n++] = (int)strtol(p, (char **)&p, 10);
        if (*p == ':' || *p == ';' || *p == '.') p++;
        else if (*p) return 0;
    }
    return n == 4 && !*p && v[0] < 24 && v[1] < 60 && v[2] < 60 && v[3] < 31;
}

static void read_conv_opts(request *r, conv_opts *c, int for_conform) {
    memset(c, 0, sizeof *c);
    cp_options_default(&c->o);
    const char *s;
    snprintf(c->out, sizeof c->out, "%s", (s = req_param(r, "out")) ? s : "");
    path_normalize(c->out);
    snprintf(c->conv, sizeof c->conv, "%s/Converted", c->out);
    c->o.out_dir = c->conv;
    s = req_param(r, "layout");
    c->o.layout = s && !strcmp(s, "mono") && !for_conform ? CP_MONO : CP_POLY;
    c->o.rf64 = s && !strcmp(s, "rf64") ? 1 : 0;
    c->o.bits = req_int(r, "bits", 24);
    unsigned m = (unsigned)req_num(r, "tracks", 0xFFFFFF) & 0xFFFFFFu;
    c->o.track_select = m == 0xFFFFFF ? 0 : m;
    c->o.scene_take_names = req_int(r, "sceneNames", 0);
    s = req_param(r, "tcmode");
    c->o.pullup = s && !strcmp(s, "pullup"); c->o.pulldown = s && !strcmp(s, "pulldown");
    c->o.tc_offset_ms = req_int(r, "tcOffset", 0);
    c->o.force48k = req_int(r, "force48k", 0);
    c->o.skip_existing = req_int(r, "skip", 0);
    c->o.out_rate = (uint32_t)req_int(r, "rate", 0);
    s = req_param(r, "maxBytes"); c->o.max_file_bytes = s ? strtoull(s, NULL, 10) : 0;
    snprintf(c->from, sizeof c->from, "%s", (s = req_param(r, "from")) ? s : "");
    snprintf(c->to, sizeof c->to, "%s", (s = req_param(r, "to")) ? s : "");
    c->o.tc_start = c->from[0] ? c->from : NULL;
    c->o.tc_end = c->to[0] ? c->to : NULL;
    s = req_param(r, "format");
    c->o.format = for_conform ? CP_FORMAT_WAV : (s && !strcmp(s, "mp3") ? CP_FORMAT_MP3 : s && !strcmp(s, "aac") ? CP_FORMAT_AAC : CP_FORMAT_WAV);
    c->o.bitrate_kbps = req_int(r, "bitrate", 256);
    c->report = for_conform ? 1 : req_int(r, "report", 1);
}

typedef struct {
    take_ref *refs; int n;
    prog_ctx p;
    int files, failed, finished;
    int *ok;
} conv_batch;

static int conv_batch_progress(void *ctx, uint64_t done, uint64_t total, const char *what) {
    conv_batch *b = ctx; (void)what;
    snprintf(b->p.label, sizeof b->p.label, "%d of %d takes", b->finished, b->n);
    return on_progress(&b->p, done, total, what);
}

static void conv_batch_done(void *ctx, int i, int r, const char *err) {   /* one at a time */
    conv_batch *b = ctx;
    card_t *k = card_by_id(b->refs[i].card);
    const cp_take *t = k ? cp_card_take(k->c, b->refs[i].index) : NULL;
    char label[64]; snprintf(label, sizeof label, "%s/%03d", t ? t->folder_name : "?", t ? t->slot : 0);
    b->finished++;
    if (r < 0) { b->failed++; app_log("%s: %s", label, err); }
    else if (r == 0) { app_log("%s: skipped (outside timecode range, no tracks selected, or files exist)", label); b->ok[i] = 1; }
    else { b->files += r; app_log("%s: %d file(s)", label, r); b->ok[i] = 1; }
}

/* Converts takes, several at once (one per CPU core); returns files written. Writes one
   sound report per folder converted and lists their paths in reports (if given). */
static int convert_refs(take_ref *refs, int n, conv_opts *co, double base, double span, char (*reports)[1024], int *nreports, int *failed) {
    int *ok = calloc((size_t)n + 1, sizeof *ok);
    cp_batch_item *items = calloc((size_t)n + 1, sizeof *items);
    take_ref *live = calloc((size_t)n + 1, sizeof *live);
    int m = 0;
    for (int i = 0; i < n; i++) {
        card_t *k = card_by_id(refs[i].card);
        if (!k || !cp_card_take(k->c, refs[i].index)) continue;
        items[m].card = k->c; items[m].index = refs[i].index; live[m] = refs[i]; m++;
    }
    conv_batch b; memset(&b, 0, sizeof b);
    b.refs = live; b.n = m; b.ok = ok; b.p.base = base; b.p.span = span;
    cp_convert_batch(items, m, &co->o, 0, conv_batch_progress, conv_batch_done, &b);
    free(items);
    int files = b.files;
    if (failed) *failed += b.failed;
    refs = live; n = m;
    if (co->report) {
        for (int i = 0; i < n; i++) {
            if (!ok[i]) continue;
            card_t *k = card_by_id(refs[i].card);
            const cp_take *t = cp_card_take(k->c, refs[i].index);
            int folder = t->folder, idx[4096], m = 0, dup = 0;
            for (int j = 0; j < i; j++) if (ok[j] && refs[j].card == refs[i].card && cp_card_take(k->c, refs[j].index)->folder == folder) dup = 1;
            if (dup) continue;
            for (int j = i; j < n && m < 4096; j++)
                if (ok[j] && refs[j].card == refs[i].card && cp_card_take(k->c, refs[j].index)->folder == folder) idx[m++] = refs[j].index;
            if (cp_write_sound_report(k->c, folder, idx, m, &co->o, "Card Pull V" CARD_PULL_VERSION) == 0 && reports && nreports && *nreports < 256)
                snprintf(reports[(*nreports)++], 1024, "%s/%s/SoundReport_%s.csv", co->o.out_dir, t->folder_name, t->folder_name);
        }
    }
    free(ok);
    free(live);
    return files;
}

typedef struct {
    int kind;                 /* 0 convert, 1 conform, 2 conform one file again (Sync view) */
    take_ref *refs; int nrefs;
    conv_opts co;
    /* conform */
    cp_conform_options cf;
    char report[1024], recdir[1024], replace[128], day[16];
    /* kind 2 */
    char rec[1024], unit[128];
    double latency_ms;
    /* conform: selected imported WAVs (a mirror card's, say), conformed as they are */
    char (*wavs)[1024]; int nwav;
    /* conform: other recorders' poly WAV folders, placed by timecode */
    char others[16][1024], olabels[16][256]; const char *optr[16], *olab[16]; int nother;
    /* conform: the user's edits of WAV files (by file name, size, time reference) */
    cp_wav_edit *wed; char (*wedname)[512]; int nwed;
    /* conform: the post report (see cp_write_post_report) */
    int  post_on, post_csv, post_pdf, post_wfin, post_wffile, post_keepcr, post_keepsr;
    char post_cols[1024], post_prod[256], post_mixer[256], post_phone[128], post_email[256], post_notes[2048], post_source[600];
} job_t;

static void job_free(job_t *j) { if (j) { free(j->refs); free(j->wavs); free(j->wed); free(j->wedname); free(j); } }

static void conform_log(void *ctx, const char *line) { (void)ctx; app_log("%s", line); }

static void *job_main(void *arg) {
    job_t *j = arg;
    if (j->kind != 2) master_prepare(j->co.out);
    if (j->kind == 2) {
        cp_card *tx[16]; int ntx = 0;
        for (int i = 0; i < g_ncards && ntx < 16; i++) if (g_cards[i].tx) tx[ntx++] = g_cards[i].c;
        const char *name = strrchr(j->rec, '/'); name = name ? name + 1 : j->rec;
        prog_ctx p; p.base = 0; p.span = 1; p.label[0] = 0;
        char err[512] = "";
        int r = cp_conform_redo(tx, ntx, j->report, j->rec, j->unit, j->latency_ms, on_progress, &p, err, sizeof err);
        mutex_lock(g_lock); int cancel = g_job.cancel; mutex_unlock(g_lock);
        if (cancel) app_log("Stopped. %s is unchanged.", name);
        else if (r < 0) app_log("Conform failed: %s", err);
        else app_log("Done: %s conformed again with %s at %+.2f ms.", name, j->unit, j->latency_ms);
    } else if (j->kind == 0) {
        int failed = 0;
        int files = convert_refs(j->refs, j->nrefs, &j->co, 0, 1, NULL, NULL, &failed);
        mutex_lock(g_lock); int cancel = g_job.cancel; mutex_unlock(g_lock);
        app_log(cancel ? "Stopped. %d file(s) written." : "Done: %d file(s) written, %d failed.", files, failed);
    } else {
        static char reports[256][1024]; int nrep = 0;
        int merge = j->cf.mode == CP_CONFORM_MERGE_TX;
        const char *phase = merge ? "Merging" : "Conforming";
        int first_convert = !merge && !j->recdir[0] && !j->report[0] && j->nrefs > 0;
        if (first_convert) {
            app_log("Converting %d recorder take(s) first", j->nrefs);
            convert_refs(j->refs, j->nrefs, &j->co, 0, 0.5, reports, &nrep, NULL);
            job_begin_phase(phase, 0.5, 0.5);
        }
        cp_card *tx[16]; int ntx = 0;
        for (int i = 0; i < g_ncards && ntx < 16; i++) if (g_cards[i].tx) tx[ntx++] = g_cards[i].c;
        typedef struct { char csv[1024], rec[1024], out[1100]; } cjob;
        cjob *jobs = calloc(256, sizeof *jobs); int nj = 0;
        if (merge) {
            snprintf(jobs[0].out, sizeof jobs[0].out, "%s/Conformed/%s%s", j->co.out, j->day[0] ? "Merged_" : "Merged", j->day);
            nj = 1;
        } else if (j->recdir[0]) {
            const char *base = strrchr(j->recdir, '/'); base = base && base[1] ? base + 1 : j->recdir;
            char clean[256]; snprintf(clean, sizeof clean, "%s", base);
            for (char *c = clean; *c; c++) if (*c == ':') *c = '_';          /* "E:" on Windows */
            snprintf(jobs[0].rec, sizeof jobs[0].rec, "%s", j->recdir);
            snprintf(jobs[0].out, sizeof jobs[0].out, "%s/Conformed/%s", j->co.out, clean);
            nj = 1;
        } else {
            if (j->report[0]) { snprintf(reports[0], 1024, "%s", j->report); nrep = 1; }
            for (int i = 0; i < nrep; i++) {
                /* Into the output folder (as Save To says), never next to a report on a card. */
                snprintf(jobs[nj].csv, sizeof jobs[nj].csv, "%s", reports[i]);
                char d[1024]; snprintf(d, sizeof d, "%s", reports[i]);
                char *sl = strrchr(d, '/'); if (sl) *sl = 0;
                const char *folder = strrchr(d, '/'); folder = folder ? folder + 1 : d;
                snprintf(jobs[nj].out, sizeof jobs[nj].out, "%s/Conformed/%s", j->co.out, folder);
                nj++;
            }
            /* Selected imported WAVs: one job per folder they were imported from, with a list of
               just those files (in sound report form), read from that folder. */
            for (int i = 0; i < j->nwav && nj < 256; i++) {
                char root[1024] = "", rel[1024];
                mutex_lock(g_lock);
                for (int k = 0; k < g_nimp; k++) if (!strcmp(g_imp[k].path, j->wavs[i])) { snprintf(root, sizeof root, "%s", g_imp[k].root); break; }
                mutex_unlock(g_lock);
                size_t rl = strlen(root);
                if (!rl || strncmp(j->wavs[i], root, rl) || j->wavs[i][rl] != '/') continue;
                snprintf(rel, sizeof rel, "%s", j->wavs[i] + rl + 1);
                int k = 0; while (k < nj && strcmp(jobs[k].rec, root)) k++;
                if (k == nj) {
                    snprintf(jobs[nj].rec, sizeof jobs[nj].rec, "%s", root);
                    snprintf(jobs[nj].csv, sizeof jobs[nj].csv, "%s/conform-list-%d.csv", g_cfg, nj);
                    char nm[256]; volume_name(root, nm, sizeof nm);
                    for (char *c = nm; *c; c++) if (*c == ':') *c = '_';
                    snprintf(jobs[nj].out, sizeof jobs[nj].out, "%s/Conformed/%s", j->co.out, nm);
                    FILE *f = fopen(jobs[nj].csv, "w");
                    if (!f) { app_log("Couldn't write the list of files to conform (%s)", jobs[nj].csv); continue; }
                    fputs("FileID,File\n", f); fclose(f);
                    nj++;
                }
                FILE *f = fopen(jobs[k].csv, "a");
                if (f) { fprintf(f, "%d,\"%s\"\n", i + 1, rel); fclose(f); }
            }
        }
        double base = first_convert ? 0.5 : 0.0;
        int written = 0, ndone = 0; char *done_dirs[256];
        for (int i = 0; i < nj; i++) {
            mutex_lock(g_lock); int cancel = g_job.cancel; mutex_unlock(g_lock);
            if (cancel) break;
            cp_conform_options o = j->cf;
            o.report_csv = jobs[i].csv[0] ? jobs[i].csv : NULL;
            o.recorder_dir = jobs[i].rec[0] ? jobs[i].rec : NULL;
            o.out_dir = jobs[i].out;
            o.log = conform_log; o.log_ctx = NULL;
            prog_ctx p; p.base = base + (1 - base) * i / nj; p.span = (1 - base) / nj; p.label[0] = 0;
            char err[512] = "";
            int r = cp_conform(tx, ntx, &o, on_progress, &p, err, sizeof err);
            if (r < 0) app_log("Conform failed: %s", err);
            else {
                written += r;
                app_log("%d file(s) written to %s", r, jobs[i].out);
                int hide = j->post_on && !j->post_keepcr;
                if (j->post_on) cp_conform_tidy_reports(jobs[i].out, j->post_keepcr, j->post_keepsr);
                if (ndone < 256) done_dirs[ndone++] = jobs[i].out;
                if (r > 0 && !merge) {
                    mutex_lock(g_lock);
                    if (g_nreports < 256) snprintf(g_reports[g_nreports++], 1024, "%s/%sConformReport.csv", jobs[i].out, hide ? "." : "");
                    mutex_unlock(g_lock);
                }
            }
        }
        char post_note[1200] = "";
        mutex_lock(g_lock); int stopped = g_job.cancel; mutex_unlock(g_lock);
        if (j->post_on && !stopped && ndone && (j->post_csv || j->post_pdf || j->post_wffile)) {
            cp_post_report_options po; cp_post_report_options_default(&po);
            po.columns = j->post_cols; po.csv = j->post_csv; po.pdf = j->post_pdf;
            po.workflow_in_report = j->post_wfin; po.workflow_file = j->post_wffile;
            po.production = j->post_prod; po.mixer = j->post_mixer; po.phone = j->post_phone;
            po.email = j->post_email; po.notes = j->post_notes; po.recorder_source = j->post_source;
            po.app = "Card Pull " CP_VERSION;
            po.mode = j->cf.mode; po.auto_align = j->cf.auto_align; po.match_level = j->cf.match_level;
            po.offset_ms = j->cf.offset_ms; po.replace_track = j->cf.replace_track;
            static char cardtxt[32][300]; const char *cards[32]; int nc = 0;
            mutex_lock(g_lock);
            for (int k = 0; k < g_ncards && nc < 32; k++) if (g_cards[k].tx) {
                char vol[256]; volume_name(g_cards[k].path, vol, sizeof vol);
                int n = cp_card_take_count(g_cards[k].c);
                snprintf(cardtxt[nc], sizeof cardtxt[0], "%s: %d take%s on the card %s", g_cards[k].label, n, n == 1 ? "" : "s", vol);
                cards[nc] = cardtxt[nc]; nc++;
            }
            mutex_unlock(g_lock);
            po.tx_cards = cards; po.ntx = nc;
            char wrote[4096] = "", perr[256] = "";
            char postdir[1100]; snprintf(postdir, sizeof postdir, "%s/Conformed", j->co.out);
            int pn = cp_write_post_report(postdir, (const char *const *)done_dirs, ndone, &po, wrote, sizeof wrote, perr, sizeof perr);
            if (pn < 0) { app_log("Post report not written: %s", perr); snprintf(post_note, sizeof post_note, " The post report wasn't written: %s.", perr); }
            else {
                size_t l = 0; char *line = wrote;
                l += (size_t)snprintf(post_note, sizeof post_note, " Post report: ");
                for (int first = 1; line && *line; first = 0) {
                    char *nl = strchr(line, '\n'); if (nl) *nl = 0;
                    app_log("Wrote %s", line);
                    const char *b = strrchr(line, '/'); b = b ? b + 1 : line;
                    if (l < sizeof post_note) l += (size_t)snprintf(post_note + l, sizeof post_note - l, "%s%s", first ? "" : ", ", b);
                    line = nl ? nl + 1 : NULL;
                }
                if (l < sizeof post_note) snprintf(post_note + l, sizeof post_note - l, ".");
            }
        }
        if (!nj) app_log("Nothing to conform: no sound report was written.");
        mutex_lock(g_lock); int cancel = g_job.cancel; mutex_unlock(g_lock);
        if (cancel) app_log("Stopped.");
        else if (post_note[0]) app_log("Conform done: %d file(s).%s", written, post_note);
        else app_log("Conform done: %d file(s), see ConformReport.csv", written);
        for (int i = 0; i < nj; i++) if (!strncmp(jobs[i].csv, g_cfg, strlen(g_cfg)) && strstr(jobs[i].csv, "/conform-list-")) remove(jobs[i].csv);
        free(jobs);
    }
    job_free(j);
    mutex_lock(g_lock); g_job.running = 0; g_job.progress = 1; g_job.label[0] = 0; mutex_unlock(g_lock);
    return NULL;
}

static int start_job(job_t *j, const char *phase) {
    mutex_lock(g_lock);
    if (g_job.running) { mutex_unlock(g_lock); return -1; }
    memset(&g_job, 0, sizeof g_job);
    g_job.running = 1;
    snprintf(g_job.phase, sizeof g_job.phase, "%s", phase);
    g_job.share = 1; g_job.phase_started = now_ms();
    mutex_unlock(g_lock);
    if (thread_start(job_main, j)) { mutex_lock(g_lock); g_job.running = 0; mutex_unlock(g_lock); return -1; }
    return 0;
}

static int read_refs(request *r, take_ref **out) {
    static const char *vals[20000];
    int n = req_params(r, "take", vals, 20000);
    take_ref *refs = calloc((size_t)n + 1, sizeof *refs);
    int m = 0;
    for (int i = 0; i < n; i++) {
        int c, x;
        if (sscanf(vals[i], "%d:%d", &c, &x) == 2 && card_by_id(c)) { refs[m].card = c; refs[m].index = x; m++; }
    }
    *out = refs;
    return m;
}

/* ============================================================= settings */

static void settings_path(char *dst, size_t n) { snprintf(dst, n, "%s/settings.json", g_cfg); }

static char *read_file(const char *path, size_t max, size_t *len) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    char *p = malloc(max + 1); size_t n = p ? fread(p, 1, max, f) : 0; fclose(f);
    if (!p) return NULL;
    p[n] = 0; if (len) *len = n;
    return p;
}

/* ============================================================== handler */

/* A version number from the window: digits and dots only (it goes into a URL). */
static int valid_version(const char *v) {
    if (!v || !*v || strlen(v) > 20 || *v == '.') return 0;
    for (const char *c = v; *c; c++) if (!(isdigit((unsigned char)*c) || (*c == '.' && c[1] && c[1] != '.'))) return 0;
    return 1;
}

/* This platform's download of release v<version> (or of the rolling "latest" build). */
static void update_url(const char *version, char *url, size_t n) {
#ifdef _WIN32
    const char *asset = "Windows-x64.zip";
#elif defined(__APPLE__)
    const char *asset = "macOS.zip";
#else
    const char *asset = "Linux-x86_64.AppImage";
#endif
    if (valid_version(version)) snprintf(url, n, "https://github.com/" CARD_PULL_REPO "/releases/download/v%s/Card-Pull-%s-%s", version, version, asset);
    else snprintf(url, n, "https://github.com/" CARD_PULL_REPO "/releases/download/latest/Card-Pull-%s", asset);
}

static void api_status(request *r, response *s) {
    long since = (long)req_num(r, "since", 0);
    int rsince = req_int(r, "reports", 0);
    buf b = {0};
    mutex_lock(g_lock);
    js_open(&b, '{');
    js_key(&b, "job"); js_open(&b, '{');
    js_kbool(&b, "running", g_job.running); js_kstr(&b, "phase", g_job.phase);
    double frac = g_job.share > 0 ? (g_job.progress - g_job.base) / g_job.share : g_job.progress;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    js_knum(&b, "progress", g_job.progress); js_knum(&b, "phaseFraction", frac);
    js_kint(&b, "phaseElapsedMs", (long long)(now_ms() - g_job.phase_started));
    js_kstr(&b, "label", g_job.label);
    js_close(&b, '}');
    js_kint(&b, "cardsVersion", g_cards_version);
    { int q = 0; for (int i = 0; i < g_nimp; i++) if (g_imp[i].drop_state == 0 || g_imp[i].drop_state == 1) q++; js_kint(&b, "dropChecking", q); }
    {   /* the current dropout check: files, how far, how long */
        double tot = 0, done = 0; int files = 0, fdone = 0;
        for (int i = 0; i < g_nimp; i++) if (g_imp[i].drop_batch == g_drop_batch && g_drop_batch) {
            double w = g_imp[i].bytes ? (double)g_imp[i].bytes : 1;
            int fin = g_imp[i].drop_state == 2 || g_imp[i].drop_state == -1;
            tot += w; done += w * (fin ? 1 : g_imp[i].drop_state == 1 ? g_imp[i].drop_frac : 0);
            files++; fdone += fin;
        }
        js_key(&b, "drop"); js_open(&b, '{');
        js_kint(&b, "batch", g_drop_batch); js_kint(&b, "files", files); js_kint(&b, "filesDone", fdone);
        js_knum(&b, "fraction", tot > 0 ? done / tot : 0);
        js_kint(&b, "elapsedMs", g_drop_batch ? now_ms() - g_drop_started : 0);
        js_close(&b, '}');
    }
    long first = g_log_seq - LOG_MAX + 1; if (first < 1) first = 1;
    if (since + 1 > first) first = since + 1;
    js_kint(&b, "logSeq", g_log_seq);
    js_key(&b, "log"); js_open(&b, '[');
    for (long q = first; q <= g_log_seq; q++) { const char *l = g_log[q % LOG_MAX]; if (l) { js_comma(&b); js_str(&b, l); } }
    js_close(&b, ']');
    js_kint(&b, "reportsCount", g_nreports);
    js_key(&b, "reports"); js_open(&b, '[');
    for (int i = rsince; i < g_nreports; i++) { js_comma(&b); js_str(&b, g_reports[i]); }
    js_close(&b, ']');
    js_close(&b, '}');
    mutex_unlock(g_lock);
    resp_json(s, &b);
}

static void api_fs(request *r, response *s) {
    const char *p = req_param(r, "path");
    const char *ext = req_param(r, "ext");           /* show files with this extension too */
    buf b = {0}; js_open(&b, '{');
    char roots[40][512]; const char *labels[40];
    int nr = list_roots(roots, labels, 40);
    js_key(&b, "roots"); js_open(&b, '[');
    for (int i = 0; i < nr; i++) { js_comma(&b); js_open(&b, '{'); js_kstr(&b, "path", roots[i]); js_kstr(&b, "label", labels[i]); js_close(&b, '}'); }
    js_close(&b, ']');
    char dir[1024];
    if (p && *p) snprintf(dir, sizeof dir, "%s", p); else home_dir(dir, sizeof dir);
    path_normalize(dir);
    /* A folder that doesn't exist yet (the default output folder, say): show the nearest one that does. */
    while (!dir_exists(dir)) {
        char *cut = strrchr(dir, '/');
        if (!cut) { home_dir(dir, sizeof dir); break; }
        if (cut == dir) { dir[1] = 0; break; }                       /* "/" */
        if (cut == dir + 2 && dir[1] == ':') { dir[3] = 0; break; }  /* "C:/" */
        *cut = 0;
    }
    js_kstr(&b, "path", dir);
    char parent[1024]; snprintf(parent, sizeof parent, "%s", dir);
    char *sl = strrchr(parent, '/');
    if (sl && sl[1]) { if (sl == parent) sl[1] = 0; else if (sl == parent + 2 && parent[1] == ':') sl[1] = 0; else *sl = 0; js_kstr(&b, "parent", parent); }
    js_key(&b, "entries"); js_open(&b, '[');
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.' || e->d_name[0] == '$') continue;
            char full[1100]; snprintf(full, sizeof full, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", e->d_name);
            int isd = dir_exists(full);
            size_t l = strlen(e->d_name);
            if (!isd) {
                if (!ext || !*ext) continue;
                size_t el = strlen(ext);
                if (l <= el || strcasecmp(e->d_name + l - el, ext)) continue;
            }
            js_comma(&b); js_open(&b, '{'); js_kstr(&b, "name", e->d_name); js_kbool(&b, "dir", isd);
            if (isd) {
                char z1[1200], z2[1200];
                snprintf(z1, sizeof z1, "%s/ZFILES/ZDIR.ZZZ", full); snprintf(z2, sizeof z2, "%s/ZDIR.ZZZ", full);
                js_kbool(&b, "card", file_exists(z1) || file_exists(z2));
            }
            js_close(&b, '}');
        }
        closedir(d);
    }
    js_close(&b, ']');
    if (!d) js_kstr(&b, "error", "can't open this folder");       /* outside the list, so the reply stays valid JSON */
    js_close(&b, '}');
    resp_json(s, &b);
}

static void api_sync_load(request *r, response *s) {
    mutex_lock(g_lock); int busy = g_job.running; mutex_unlock(g_lock);
    if (busy) { resp_error(s, 409, "Card Pull is busy; the waveforms load when the current job finishes."); return; }
    const char *rec = req_param(r, "rec"), *track = req_param(r, "track"), *conf = req_param(r, "conf"), *unit = req_param(r, "unit");
    int take = req_int(r, "take", 0);
    double center = req_num(r, "center", -1);
    cp_card *tx = NULL;
    for (int i = 0; i < g_ncards; i++) if (g_cards[i].tx && unit && !strcmp(g_cards[i].label, unit)) tx = g_cards[i].c;
    char ct[96]; snprintf(ct, sizeof ct, "TX %s", unit ? unit : "");
    if (g_sv_ok) { cp_sync_free(&g_sv); g_sv_ok = 0; }
    char err[512] = "";
    if (cp_sync_load(rec ? rec : "", track, conf ? conf : "", ct, tx, take, center, 2.0, &g_sv, err, sizeof err)) { resp_error(s, 400, err); return; }
    g_sv_ok = 1;
    buf b = {0}; js_open(&b, '{');
    js_kint(&b, "rate", g_sv.rate); js_knum(&b, "onset", g_sv.onset_sec); js_knum(&b, "length", g_sv.length_sec);
    js_kint(&b, "n", g_sv.n); js_kint(&b, "txMargin", g_sv.tx_margin);
    js_kbool(&b, "hasTx", g_sv.tx != NULL); js_kbool(&b, "hasConf", g_sv.conf != NULL); js_kbool(&b, "cardLoaded", tx != NULL);
    js_knum(&b, "peakMs", g_sv.peak_ms);
    js_key(&b, "overview"); js_open(&b, '[');
    for (int i = 0; i < 400; i++) { js_comma(&b); buf_fmt(&b, "%.3f", g_sv.overview[i]); }
    js_close(&b, ']');
    js_key(&b, "cc"); js_open(&b, '[');
    for (int i = 0; g_sv.cc && i < g_sv.ncc; i++) { js_comma(&b); buf_fmt(&b, "%.4f", g_sv.cc[i]); }
    js_close(&b, ']');
    js_close(&b, '}');
    resp_json(s, &b);
}

static void api_sync_pcm(request *r, response *s) {
    const char *w = req_param(r, "which");
    if (!g_sv_ok || !w) { resp_error(s, 404, "nothing loaded"); return; }
    const float *p = NULL; size_t n = 0;
    if (!strcmp(w, "rec")) { p = g_sv.rec; n = (size_t)g_sv.n; }
    else if (!strcmp(w, "conf")) { p = g_sv.conf; n = (size_t)g_sv.n; }
    else if (!strcmp(w, "tx")) { p = g_sv.tx; n = (size_t)g_sv.n + 2u * (size_t)g_sv.tx_margin; }
    if (!p) { resp_error(s, 404, "not available"); return; }
    buf_free(&s->body);
    buf_add(&s->body, p, n * sizeof(float));      /* little-endian float32 on every supported platform */
    s->status = 200; s->type = "application/octet-stream";
}

static void handler(request *r, response *s) {
    g_last_request = now_ms(); g_quit_at = 0;
    if (!strcmp(r->path, "/") || !strcmp(r->path, "/index.html")) {
        const char *t = req_param(r, "t");
        if (!t || strcmp(t, g_token)) { s->status = 403; s->type = "text/plain"; buf_str(&s->body, "Open Card Pull from its app icon."); return; }
        s->status = 200; s->type = "text/html; charset=utf-8";
        buf_add(&s->body, ui_html, ui_html_len);
        return;
    }
    if (strncmp(r->path, "/api/", 5)) { resp_error(s, 404, "not found"); return; }
    char h1[64], h2[64];
    snprintf(h1, sizeof h1, "127.0.0.1:%d", g_port); snprintf(h2, sizeof h2, "localhost:%d", g_port);
    if (strcmp(r->token, g_token) || (strcmp(r->host, h1) && strcmp(r->host, h2))) { resp_error(s, 403, "forbidden"); return; }
    const char *path = r->path + 5;
    int post = !strcmp(r->method, "POST");

    if (!strcmp(path, "status")) { api_status(r, s); return; }
    if (!strcmp(path, "state")) {
        buf b = {0}; js_open(&b, '{');
        js_kstr(&b, "version", CARD_PULL_VERSION);
        if (g_last_crash[0]) { js_kstr(&b, "lastCrash", g_last_crash); js_kstr(&b, "crashLog", g_crash_saved); }
        js_kstr(&b, "commit", CARD_PULL_COMMIT);
        js_kstr(&b, "repo", CARD_PULL_REPO);
#if !defined(_WIN32) && !defined(__APPLE__)
        js_kbool(&b, "appimage", getenv("APPIMAGE") != NULL);
#endif
#ifdef _WIN32
        js_kstr(&b, "platform", "windows");
#elif defined(__APPLE__)
        js_kstr(&b, "platform", "macos");
#else
        js_kstr(&b, "platform", "linux");
#endif
#ifdef __APPLE__
        js_kbool(&b, "aac", 1);
#else
        js_kbool(&b, "aac", 0);
#endif
        char h[512], d[700]; home_dir(h, sizeof h);
        snprintf(d, sizeof d, "%s/Desktop", h);
        char out[800]; snprintf(out, sizeof out, "%s/Card Pull Output", dir_exists(d) ? d : h);
        js_kstr(&b, "defaultOutput", out);
        char sp[1100]; settings_path(sp, sizeof sp);
        size_t len = 0; char *set = read_file(sp, 1 << 20, &len);
        js_key(&b, "settings"); buf_str(&b, set && len && set[0] == '{' ? set : "{}");
        free(set);
        js_close(&b, '}');
        resp_json(s, &b); return;
    }
    if (!strcmp(path, "takes")) { buf b = {0}; mutex_lock(g_lock); takes_json(&b); mutex_unlock(g_lock); resp_json(s, &b); return; }
    if (!post) { resp_error(s, 404, "unknown request"); return; }

    if (!strcmp(path, "settings")) {
        const char *j = req_param(r, "json");
        if (!j || j[0] != '{') { resp_error(s, 400, "bad settings"); return; }
        char sp[1100]; settings_path(sp, sizeof sp);
        FILE *f = fopen(sp, "wb"); if (f) { fputs(j, f); fclose(f); }
        buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return;
    }
    mutex_lock(g_lock); int busy = g_job.running; mutex_unlock(g_lock);
    if (!strcmp(path, "cards/add")) {
        if (busy) { resp_error(s, 409, "Wait for the current job to finish."); return; }
        const char *p = req_param(r, "path");
        int k = p ? add_card(p, 0) : -1;
        buf b = {0}; js_open(&b, '{'); js_kint(&b, "result", k); js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(path, "cards/remove")) {
        if (busy) { resp_error(s, 409, "Wait for the current job to finish."); return; }
        mutex_lock(g_lock); int preparing = g_prep.state == 1; mutex_unlock(g_lock);
        if (preparing) { resp_error(s, 409, "Wait until the take for Playback is ready."); return; }
        remove_card(req_int(r, "id", -1));
        buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return;
    }
    if (!strcmp(path, "cards/eject")) {
        /* Take every card and imported file on the card's volume out of Card Pull, then eject it. */
        if (busy) { resp_error(s, 409, "Wait for the current job to finish, then eject."); return; }
        mutex_lock(g_lock); int preparing = g_prep.state == 1; mutex_unlock(g_lock);
        if (preparing) { resp_error(s, 409, "Wait until the take for Playback is ready, then eject."); return; }
        char p[1024], root[1024], name[256], msg[600];
        snprintf(p, sizeof p, "%s", req_param(r, "path") ? req_param(r, "path") : ""); path_normalize(p);
#ifdef _WIN32
        for (char *c = p; *c; c++) if (*c == '/') *c = '\\';
#endif
        if (!p[0] || volume_root(p, root, sizeof root)) { resp_error(s, 400, "Couldn't find the card's volume."); return; }
#ifdef _WIN32
        for (char *c = p; *c; c++) if (*c == '\\') *c = '/';
        char rootn[1024]; snprintf(rootn, sizeof rootn, "%s", root); for (char *c = rootn; *c; c++) if (*c == '\\') *c = '/';
#else
        const char *rootn = root;
#endif
        volume_name(root, name, sizeof name);
        if (volume_check(root, msg, sizeof msg)) {      /* not a card: leave everything as it is */
            const char *b = strrchr(p, '/'); snprintf(name, sizeof name, "%s", b && b[1] ? b + 1 : p);
            buf b2 = {0}; js_open(&b2, '{');
            js_kbool(&b2, "ok", 0); js_kstr(&b2, "name", name); js_kstr(&b2, "root", ""); js_kstr(&b2, "message", msg);
            js_kbool(&b2, "refused", 1);
            js_close(&b2, '}'); resp_json(s, &b2); return;
        }
        int ncards = 0, nfiles = 0;
        mutex_lock(g_lock);
        for (int i = 0; i < g_ncards; i++) if (on_volume(g_cards[i].path, rootn)) {
            cp_card_close(g_cards[i].c);
            memmove(&g_cards[i], &g_cards[i + 1], sizeof g_cards[0] * (size_t)(g_ncards - i - 1));
            g_ncards--; i--; ncards++;
        }
        for (int i = 0; i < g_nimp; i++) if (on_volume(g_imp[i].path, rootn)) {
            memmove(&g_imp[i], &g_imp[i + 1], sizeof g_imp[0] * (size_t)(g_nimp - i - 1));
            g_nimp--; i--; nfiles++;
        }
        g_cards_version++;
        mutex_unlock(g_lock);
        for (int t = 0; t < 100; t++) {                  /* a dropout check reading from it stops at its next block */
            int open = 0;
            mutex_lock(g_lock); for (int i = 0; i < 16; i++) open |= g_drop_open[i][0] && on_volume(g_drop_open[i], rootn); mutex_unlock(g_lock);
            if (!open) break;
            sleep_ms(50);
        }
        int rc = volume_eject(root, msg, sizeof msg);
        if (rc) app_log("Couldn't eject %s: %s", name, msg);
        else app_log("Ejected %s: it's safe to remove", name);
        buf b = {0}; js_open(&b, '{');
        js_kbool(&b, "ok", rc == 0); js_kstr(&b, "name", name); js_kstr(&b, "root", rootn); js_kstr(&b, "message", msg);
        js_kint(&b, "cards", ncards); js_kint(&b, "files", nfiles);
        js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(path, "import")) {
        const char *vals[256]; int n = req_params(r, "path", vals, 256);
        int added = 0, failed = 0;
        mutex_lock(g_lock);
        for (int i = 0; i < n; i++) {
            char p[1024]; snprintf(p, sizeof p, "%s", vals[i]); path_normalize(p);
            char root[1024]; snprintf(root, sizeof root, "%s", p);         /* a file on its own: its folder */
            if (!dir_exists(root)) { char *e = strrchr(root, '/'); if (e && e > root) *e = 0; }
            import_scan(p, root, 0, &added, &failed);
        }
        if (added) g_cards_version++;
        mutex_unlock(g_lock);
        if (!added && !failed) app_log("No new WAV files to import");
        else app_log("Imported %d WAV file%s%s", added, added == 1 ? "" : "s", failed ? " (some couldn't be read)" : "");
        if (added) { app_log("Checking the imported files for RF dropouts…"); drop_check_start(); }
        buf b = {0}; js_open(&b, '{'); js_kint(&b, "added", added); js_kint(&b, "failed", failed); js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(path, "dropouts/rescan")) {         /* check every imported file for RF dropouts again */
        mutex_lock(g_lock);
        int running = 0;
        for (int i = 0; i < g_nimp; i++) running |= g_imp[i].drop_state == 0 || g_imp[i].drop_state == 1;
        if (!running) for (int i = 0; i < g_nimp; i++) {
            memset(&g_imp[i].drop, 0, sizeof g_imp[i].drop);
            g_imp[i].drop_state = 0; g_imp[i].drop_batch = 0; g_imp[i].drop_frac = 0;
        }
        int n = g_nimp;
        if (!running && n) g_cards_version++;
        mutex_unlock(g_lock);
        if (running) { resp_error(s, 409, "The dropout check is already running."); return; }
        if (n) { app_log("Checking all %d imported file%s for RF dropouts again…", n, n == 1 ? "" : "s"); drop_check_start(); }
        buf b = {0}; js_open(&b, '{'); js_kint(&b, "files", n); js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(path, "edits/set") || !strcmp(path, "edits/revert")) {
        /* Edit Info. id: takes as "<card>:<index>" (card -1: an imported file). edits/set changes the
           fields given (an empty value clears one): scene take note circled(0/1) ub(8 hex digits)
           date(MM/DD/YY: each take's user bits get that date) swap=1 (each take's month and day
           swapped) trk<N> (track N's name: the track number on a card, the Nth track of a file). */
        const char *ids[4096]; int n = req_params(r, "id", ids, 4096);
        int revert = !strcmp(path, "edits/revert");
        cp_take_edit add; memset(&add, 0, sizeof add);
        const char *v;
        if ((v = req_param(r, "scene"))) { add.set |= CP_EDIT_SCENE; snprintf(add.scene, sizeof add.scene, "%s", v); }
        if ((v = req_param(r, "take"))) { add.set |= CP_EDIT_TAKE; snprintf(add.take, sizeof add.take, "%s", v); }
        if ((v = req_param(r, "note"))) { add.set |= CP_EDIT_NOTE; snprintf(add.note, sizeof add.note, "%s", v); }
        if ((v = req_param(r, "circled"))) { add.set |= CP_EDIT_CIRCLED; add.circled = atoi(v) != 0; }
        if ((v = req_param(r, "ub")) && v[0]) { add.set |= CP_EDIT_UB; add.userbits = (uint32_t)strtoul(v, NULL, 16); }
        for (int t = 1; t <= CP_MAX_TRACKS; t++) {
            char k[16]; snprintf(k, sizeof k, "trk%d", t);
            if ((v = req_param(r, k))) { add.names_set |= 1u << (t - 1); snprintf(add.track_names[t - 1], sizeof add.track_names[0], "%s", v); }
        }
        const char *date = req_param(r, "date"); int swap = req_int(r, "swap", 0);
        int dm = 0, dd = 0, dy = 0;
        if (date && date[0] && (sscanf(date, "%d/%d/%d", &dm, &dd, &dy) != 3 || dm < 1 || dm > 12 || dd < 1 || dd > 31 || dy < 0)) {
            resp_error(s, 400, "Dates are MM/DD/YY."); return;
        }
        mutex_lock(g_lock);
        /* each take's key and current user bits */
        typedef struct { char key[1300]; card_t *k; int j; imported_t *m; uint32_t ub; } tgt;
        tgt *ts = calloc((size_t)n + 1, sizeof *ts); int nt = 0;
        for (int i = 0; i < n && ts; i++) {
            int c, x; if (sscanf(ids[i], "%d:%d", &c, &x) != 2) continue;
            tgt *g = &ts[nt];
            if (c == -1) { if (x < 0 || x >= g_nimp) continue; g->m = &g_imp[x]; wav_key(g->key, sizeof g->key, g->m); g->ub = g->m->w.has_ub ? g->m->w.userbits : 0; }
            else { card_t *k = card_by_id(c); if (!k || x < 0 || x >= cp_card_take_count(k->c)) continue; g->k = k; g->j = x; take_key(g->key, sizeof g->key, k, x); g->ub = cp_card_take(k->c, x)->userbits; }
            nt++;
        }
        if (swap && !revert) {          /* all or nothing */
            for (int i = 0; i < nt; i++) {
                uint32_t o;
                if (cp_ub_swap_month_day(ts[i].ub, &o)) {
                    mutex_unlock(g_lock);
                    buf b = {0}; js_open(&b, '{');
                    char msg[200]; snprintf(msg, sizeof msg, "Month and day can't be swapped: user bits %08X wouldn't be a date.", ts[i].ub);
                    js_kstr(&b, "error", msg); js_kstr(&b, "take", ids[i]); js_close(&b, '}');
                    free(ts); resp_json(s, &b); s->status = 400; return;
                }
            }
        }
        for (int i = 0; i < nt; i++) {
            tgt *g = &ts[i];
            if (revert) edit_drop(g->key);
            else {
                cp_take_edit e = add;
                if (swap) { uint32_t o; cp_ub_swap_month_day(g->ub, &o); e.set |= CP_EDIT_UB; e.userbits = o; }
                if (date && date[0]) { e.set |= CP_EDIT_UB; e.userbits = cp_ub_with_date((add.set & CP_EDIT_UB) ? add.userbits : g->ub, dm, dd, dy % 100); }
                edit_t *x = edit_get(g->key); if (x) edit_merge(&x->e, &e);
            }
            if (g->m) edits_apply_imp(g->m);
            else {
                cp_card_revert_take(g->k->c, g->j);
                const edit_t *x = edit_find(g->key);
                if (x) cp_card_edit_take(g->k->c, g->j, &x->e);
            }
        }
        if (nt) { edits_save(); g_cards_version++; }
        mutex_unlock(g_lock);
        free(ts);
        buf b = {0}; js_open(&b, '{'); js_kint(&b, "changed", nt); js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(path, "import/remove")) {            /* take some imported files out of the list (files untouched) */
        const char *vals[1024]; int n = req_params(r, "path", vals, 1024), removed = 0;
        mutex_lock(g_lock);
        for (int k = 0; k < n; k++)
            for (int i = 0; i < g_nimp; i++) if (!strcmp(g_imp[i].path, vals[k])) {
                memmove(&g_imp[i], &g_imp[i + 1], sizeof g_imp[0] * (size_t)(g_nimp - i - 1));
                g_nimp--; removed++; break;
            }
        if (removed) g_cards_version++;
        mutex_unlock(g_lock);
        buf b = {0}; js_open(&b, '{'); js_kint(&b, "removed", removed); js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(path, "import/clear")) {
        mutex_lock(g_lock); g_nimp = 0; g_cards_version++; mutex_unlock(g_lock);
        buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return;
    }
    if (!strcmp(path, "cards/find")) {
        if (busy) { resp_error(s, 409, "Wait for the current job to finish."); return; }
        buf b = {0}; find_cards(&b); resp_json(s, &b); return;
    }
    if (!strcmp(path, "convert") || !strcmp(path, "conform")) {
        { mutex_lock(g_lock); int prep = g_prep.state == 1; mutex_unlock(g_lock); if (prep) { resp_error(s, 409, "Wait a moment: a take is being prepared for Playback."); return; } }
        if (busy) { resp_error(s, 409, "Card Pull is already working."); return; }
        int conform = !strcmp(path, "conform");
        job_t *j = calloc(1, sizeof *j);
        j->kind = conform;
        j->nrefs = read_refs(r, &j->refs);
        if (conform) {
            static const char *wv[20000];
            int nw = req_params(r, "wav", wv, 20000);
            j->wavs = calloc((size_t)nw + 1, sizeof *j->wavs);
            for (int i = 0; i < nw && j->wavs; i++) { snprintf(j->wavs[j->nwav], sizeof j->wavs[0], "%s", wv[i]); path_normalize(j->wavs[j->nwav]); j->nwav++; }
        }
        read_conv_opts(r, &j->co, conform);
        if (!j->co.out[0]) { job_free(j); resp_error(s, 400, "Choose an output folder first."); return; }
        if (!valid_tc(j->co.from) || !valid_tc(j->co.to)) { job_free(j); resp_error(s, 400, "Timecodes must be HH:MM:SS:FF, or empty."); return; }
        if (!conform) {
            if (!j->nrefs) { job_free(j); resp_error(s, 400, "Select at least one take to convert."); return; }
            app_log("Converting %d take(s) to %s", j->nrefs, j->co.out);
            if (start_job(j, "Converting")) { job_free(j); resp_error(s, 409, "Card Pull is already working."); return; }
        } else {
            cp_conform_options_default(&j->cf);
            const char *m = req_param(r, "mode");
            j->cf.mode = !m ? CP_CONFORM_ADD_TRACKS : !strcmp(m, "txonly") ? CP_CONFORM_TX_ONLY : !strcmp(m, "replace") ? CP_CONFORM_REPLACE_TRACK
                       : !strcmp(m, "merge") ? CP_CONFORM_MERGE_TX : CP_CONFORM_ADD_TRACKS;
            j->cf.auto_align = req_int(r, "align", 1);
            j->cf.offset_ms = req_num(r, "offset", 0);
            j->cf.match_level = req_int(r, "matchLevel", 1);
            j->cf.out_rate = (uint32_t)req_int(r, "outRate", 48000);
            if (!j->cf.out_rate) j->cf.out_rate = 48000;
            j->cf.bits = req_int(r, "bits", 24);
            { const char *cl = req_param(r, "conformLayout"); j->cf.layout = cl && !strcmp(cl, "mono") ? CP_MONO : CP_POLY; }
            const char *v;
            snprintf(j->replace, sizeof j->replace, "%s", (v = req_param(r, "replace")) ? v : "");
            j->cf.replace_track = j->replace[0] ? j->replace : NULL;
            snprintf(j->day, sizeof j->day, "%s", (v = req_param(r, "day")) ? v : "");
            j->cf.only_date = (j->cf.mode == CP_CONFORM_MERGE_TX && j->day[0]) ? j->day : NULL;
            /* "soundReport", not "report": that's the Convert setting (write a sound report), sent too */
            snprintf(j->report, sizeof j->report, "%s", (v = req_param(r, "soundReport")) ? v : ""); path_normalize(j->report);
            snprintf(j->recdir, sizeof j->recdir, "%s", (v = req_param(r, "recdir")) ? v : ""); path_normalize(j->recdir);
            {
                const char *ov[16]; int no = req_params(r, "other", ov, 16);
                for (int i = 0; i < no && j->cf.mode != CP_CONFORM_MERGE_TX; i++) {
                    if (!ov[i][0]) continue;
                    snprintf(j->others[j->nother], sizeof j->others[0], "%s", ov[i]); path_normalize(j->others[j->nother]);
                    volume_name(j->others[j->nother], j->olabels[j->nother], sizeof j->olabels[0]);
                    j->optr[j->nother] = j->others[j->nother]; j->olab[j->nother] = j->olabels[j->nother];
                    j->nother++;
                }
                j->cf.other_dirs = j->optr; j->cf.other_labels = j->olab; j->cf.nother = j->nother;
            }
            {   /* edits of WAV files, wherever they are */
                mutex_lock(g_lock);
                j->wed = calloc((size_t)g_ned + 1, sizeof *j->wed); j->wedname = calloc((size_t)g_ned + 1, sizeof *j->wedname);
                for (int i = 0; i < g_ned && j->wed && j->wedname; i++) {
                    if (strncmp(g_ed[i].key, "w:", 2)) continue;
                    char nm[512]; unsigned long long sz, tr;
                    const char *a = g_ed[i].key + 2, *b1 = strrchr(a, '|'); if (!b1) continue;
                    const char *b0 = b1 - 1; while (b0 > a && *b0 != '|') b0--;
                    if (b0 <= a || sscanf(b0 + 1, "%llu|%llu", &sz, &tr) != 2) continue;
                    snprintf(nm, sizeof nm, "%.*s", (int)(b0 - a), a);
                    snprintf(j->wedname[j->nwed], sizeof j->wedname[0], "%s", nm);
                    j->wed[j->nwed].name = j->wedname[j->nwed]; j->wed[j->nwed].size = sz; j->wed[j->nwed].tref = tr; j->wed[j->nwed].e = g_ed[i].e;
                    j->nwed++;
                }
                mutex_unlock(g_lock);
                j->cf.wav_edits = j->wed; j->cf.nwav_edits = j->nwed;
            }
            j->post_on = req_int(r, "postOn", 0);
            j->post_csv = req_int(r, "postCsv", 1); j->post_pdf = req_int(r, "postPdf", 1);
            j->post_wfin = req_int(r, "postWfIn", 1); j->post_wffile = req_int(r, "postWfFile", 1);
            j->post_keepcr = req_int(r, "postKeepCr", 1); j->post_keepsr = req_int(r, "postKeepSr", 1);
            snprintf(j->post_cols, sizeof j->post_cols, "%s", (v = req_param(r, "postCols")) ? v : "");
            snprintf(j->post_prod, sizeof j->post_prod, "%s", (v = req_param(r, "postProduction")) ? v : "");
            snprintf(j->post_mixer, sizeof j->post_mixer, "%s", (v = req_param(r, "postMixer")) ? v : "");
            snprintf(j->post_phone, sizeof j->post_phone, "%s", (v = req_param(r, "postPhone")) ? v : "");
            snprintf(j->post_email, sizeof j->post_email, "%s", (v = req_param(r, "postEmail")) ? v : "");
            snprintf(j->post_notes, sizeof j->post_notes, "%s", (v = req_param(r, "postNotes")) ? v : "");
            snprintf(j->post_source, sizeof j->post_source, "%s", (v = req_param(r, "postSource")) ? v : "");
            int ntx = 0; for (int i = 0; i < g_ncards; i++) ntx += g_cards[i].tx;
            const char *err = (!ntx && !j->nother) ? (j->cf.mode == CP_CONFORM_MERGE_TX ? "Load a transmitter card to merge." : "Load a transmitter card, or add another recorder's files under Other Recorder, to conform.")
                            : (j->cf.mode != CP_CONFORM_MERGE_TX && !j->recdir[0] && !j->report[0] && !j->nrefs && !j->nwav) ? "Select the recorder files to conform (recorder takes or imported WAVs), or choose a sound report or mirror card under Recorder Files."
                            : NULL;
            if (err) { job_free(j); resp_error(s, 400, err); return; }
            if (j->nother) app_log("Conforming with %d transmitter card(s) and %d other recorder folder(s)", ntx, j->nother);
            else app_log("Conforming with %d transmitter card(s)", ntx);
            int first_convert = j->cf.mode != CP_CONFORM_MERGE_TX && !j->recdir[0] && !j->report[0] && j->nrefs > 0;
            if (start_job(j, first_convert ? "Converting" : (j->cf.mode == CP_CONFORM_MERGE_TX ? "Merging" : "Conforming"))) {
                job_free(j); resp_error(s, 409, "Card Pull is already working."); return;
            }
            if (first_convert) job_begin_phase("Converting", 0, 0.5);
        }
        buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return;
    }
    if (!strcmp(path, "sync/apply")) {             /* Sync view: conform one file again at a set latency */
        const char *rep = req_param(r, "report"), *rec = req_param(r, "rec"), *unit = req_param(r, "unit");
        if (!rep || !rec || !unit || !req_param(r, "ms")) { resp_error(s, 400, "missing report, rec, unit or ms"); return; }
        int ntx = 0; for (int i = 0; i < g_ncards; i++) ntx += g_cards[i].tx && !strcmp(cp_card_label(g_cards[i].c), unit);
        if (!ntx) { char m[300]; snprintf(m, sizeof m, "Load the %s card to conform this file again.", unit); resp_error(s, 400, m); return; }
        job_t *j = calloc(1, sizeof *j);
        j->kind = 2; j->latency_ms = req_num(r, "ms", 0);
        snprintf(j->report, sizeof j->report, "%s", rep); path_normalize(j->report);
        snprintf(j->rec, sizeof j->rec, "%s", rec);
        snprintf(j->unit, sizeof j->unit, "%s", unit);
        app_log("Conforming %s again with %s at %+.2f ms", strrchr(rec, '/') ? strrchr(rec, '/') + 1 : rec, unit, j->latency_ms);
        if (start_job(j, "Conforming")) { free(j); resp_error(s, 409, "Card Pull is already working."); return; }
        buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return;
    }
    if (!strcmp(path, "stop")) { mutex_lock(g_lock); g_job.cancel = 1; mutex_unlock(g_lock); buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return; }
    if (!strcmp(path, "fs")) { api_fs(r, s); return; }
    if (!strcmp(path, "file")) {
        const char *p = req_param(r, "path");
        size_t l = p ? strlen(p) : 0;
        if (!p || l < 5 || strcasecmp(p + l - 4, ".csv")) { resp_error(s, 400, "only CSV files"); return; }
        size_t len = 0; char *t = read_file(p, 16 << 20, &len);
        if (!t) { resp_error(s, 404, "can't read the file"); return; }
        s->status = 200; s->type = "text/plain; charset=utf-8"; buf_add(&s->body, t, len); free(t); return;
    }
    if (!strcmp(path, "mkdir")) {
        const char *p = req_param(r, "path");
        if (!p || !*p) { resp_error(s, 400, "no folder name"); return; }
        char d[1024]; snprintf(d, sizeof d, "%s", p); path_normalize(d);
        extern int cp__mkdir_p(const char *);
        if (cp__mkdir_p(d)) { resp_error(s, 400, "couldn't create the folder"); return; }
        buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return;
    }
    if (!strcmp(path, "sync/load")) { api_sync_load(r, s); return; }
    if (!strcmp(path, "sync/pcm")) { api_sync_pcm(r, s); return; }
    if (!strncmp(path, "play/", 5)) { api_play(path + 5, r, s); return; }
    if (!strcmp(path, "update/start")) {        /* download the new version and get ready to swap it in */
        if (busy) { resp_error(s, 409, "Let the current job finish first: updating restarts Card Pull."); return; }
        char url[512];
        update_url(req_param(r, "version"), url, sizeof url);
        const char *test_url = getenv("CARD_PULL_UPDATE_URL");     /* tests: fetch the "new version" from elsewhere */
        if (test_url && *test_url) snprintf(url, sizeof url, "%s", test_url);
        rm_tree(g_upd_dir, 0);
        mkdirs(g_upd_dir);
        char err[256] = "";
        int rc = self_update_start(g_upd_dir, url, g_token, g_port, err, sizeof err);
        buf b = {0}; js_open(&b, '{');
        if (rc == 1) js_kbool(&b, "manual", 1);              /* this copy can't replace itself: use the browser */
        else if (rc < 0) { js_kstr(&b, "error", err); }
        else { js_kbool(&b, "started", 1); app_log("Downloading the latest Card Pull…"); }
        js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(path, "update/status")) {
        char p[1200]; snprintf(p, sizeof p, "%s/status.txt", g_upd_dir);
        char line[512] = "";
        FILE *f = fopen(p, "rb");
        if (f) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); }
        line[strcspn(line, "\r\n")] = 0;
        buf b = {0}; js_open(&b, '{');
        if (!strncmp(line, "downloading", 11)) { js_kstr(&b, "state", "downloading"); js_kint(&b, "percent", atoi(line + 11)); }
        else if (!strncmp(line, "failed", 6)) { js_kstr(&b, "state", "failed"); js_kstr(&b, "error", line[6] ? line + 7 : "The update didn't finish."); }
        else js_kstr(&b, "state", line[0] ? line : "starting");
        js_close(&b, '}'); resp_json(s, &b); return;
    }
    if (!strcmp(path, "update/finish")) {       /* quit, so the helper can swap the files and start the new one */
        app_log("Restarting Card Pull to finish the update…");
        g_quit_at = now_ms() + 300;
        buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return;
    }
    if (!strcmp(path, "update/download")) {
        /* Only ever opens this app's own download on GitHub (a version number is all the request adds). */
        char url[512];
        update_url(req_param(r, "version"), url, sizeof url);
#if !defined(_WIN32) && !defined(__APPLE__)
        if (!getenv("APPIMAGE")) {          /* the .tar.gz copy: the release page, which has it */
            const char *v = req_param(r, "version");
            if (valid_version(v)) snprintf(url, sizeof url, "https://github.com/" CARD_PULL_REPO "/releases/tag/v%s", v);
            else snprintf(url, sizeof url, "https://github.com/" CARD_PULL_REPO "/releases/tag/latest");
        }
#endif
        open_url(url);
        buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return;
    }
    if (!strcmp(path, "reveal")) { const char *p = req_param(r, "path"); if (p) reveal_in_file_manager(p); buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return; }
    if (!strcmp(path, "bye")) { g_quit_at = now_ms() + 8000; buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return; }
    if (!strcmp(path, "quit")) { g_quit_at = now_ms(); buf b = {0}; buf_str(&b, "{}"); resp_json(s, &b); return; }
    resp_error(s, 404, "unknown request");
}

/* Quit when the window has gone: after "bye" (page closed) plus a few seconds with no
   reload, or after a long silence, but never during a job. */
static int idle(void) {
    mutex_lock(g_lock); int busy = g_job.running; mutex_unlock(g_lock);
    if (busy) return 0;
    uint64_t t = now_ms();
    if (g_quit_at && t >= g_quit_at) return 1;
    return t - g_last_request > 10u * 60u * 1000u;
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--write-update-script")) return self_update_write_script(argv[2]) ? 1 : 0;
    g_lock = mutex_new();
    config_dir(g_cfg, sizeof g_cfg);
    edits_load();
    {   /* did the last run crash? keep its report as crash-previous.log, then watch this one */
        char cur[1100]; snprintf(cur, sizeof cur, "%s/crash.log", g_cfg);
        FILE *f = fopen(cur, "rb");
        if (f) {
            size_t n = fread(g_last_crash, 1, sizeof g_last_crash - 1, f); g_last_crash[n] = 0; fclose(f);
            snprintf(g_crash_saved, sizeof g_crash_saved, "%s/crash-previous.log", g_cfg);
            remove(g_crash_saved); rename(cur, g_crash_saved);
        }
        char head[300];
        time_t now = time(NULL); struct tm tmv; char when[64] = "";
#ifdef _WIN32
        localtime_s(&tmv, &now);
#else
        localtime_r(&now, &tmv);
#endif
        strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tmv);
        snprintf(head, sizeof head, "Card Pull %s (%s), started %s, stopped unexpectedly:\n", CARD_PULL_VERSION, CARD_PULL_COMMIT, when);
        crash_report_install(cur, head);
    }
    snprintf(g_play_dir, sizeof g_play_dir, "%s/playback", g_cfg);
    rm_tree(g_play_dir, 0);                  /* takes converted for Playback last time */
    snprintf(g_upd_dir, sizeof g_upd_dir, "%s/update", g_cfg);
    /* --resume TOKEN --port P: started by an update; the open window reconnects by itself. */
    const char *resume = NULL; int want_port = 0;
    for (int i = 1; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "--resume")) resume = argv[i + 1];
        if (!strcmp(argv[i], "--port")) want_port = atoi(argv[i + 1]);
    }
    if (resume && strlen(resume) >= 32 && strlen(resume) < sizeof g_token && strspn(resume, "0123456789abcdef") == strlen(resume))
        snprintf(g_token, sizeof g_token, "%s", resume);
    else { resume = NULL; random_token(g_token, sizeof g_token); }
    if (!resume) rm_tree(g_upd_dir, 0);      /* what a finished update left behind */
    if (server_start_at(&g_port, want_port)) { fprintf(stderr, "Card Pull couldn't start its window server.\n"); return 1; }
    g_last_request = now_ms();
    app_log("Card Pull %s (%s) ready", CARD_PULL_VERSION, CARD_PULL_COMMIT);
    for (int i = 1; i < argc; i++) {                                         /* cards dropped on the app */
        if (!strcmp(argv[i], "--url-file") || !strcmp(argv[i], "--resume") || !strcmp(argv[i], "--port")) { i++; continue; }
        if (argv[i][0] != '-') add_card(argv[i], 0);
    }
    char url[256]; snprintf(url, sizeof url, "http://127.0.0.1:%d/?t=%s", g_port, g_token);
    int no_window = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-window")) no_window = 1;
        if (!strcmp(argv[i], "--url-file") && i + 1 < argc) {      /* tests: where to find the window's address */
            FILE *f = fopen(argv[++i], "w"); if (f) { fprintf(f, "%s\n", url); fclose(f); }
        }
    }
    if (resume && g_port == want_port) { no_window = 1; app_log("Updated to Card Pull %s (%s)", CARD_PULL_VERSION, CARD_PULL_COMMIT); }
    if (no_window) { printf("%s\n", url); fflush(stdout); }
    else open_app_window(url);
    server_loop(handler, idle);
    cp_wav_reader_close(g_play);
    rm_tree(g_play_dir, 0);
    remove_card(0);
    return 0;
}
