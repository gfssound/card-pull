/* CardPull command-line tool.
 *   cardpull list    <card>
 *   cardpull convert <card> -o <outdir> [options]
 *   cardpull conform <tx card>... -o <outdir> --mode add|tx-only|replace|merge --report <csv>
 */
#include "cardpull.h"
#include "cp_version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <strings.h>

#define CARDPULL_VERSION "Card Pull V" CP_VERSION

static void usage(void) {
    fprintf(stderr,
        "usage:\n"
        "  cardpull list <card>\n"
        "  cardpull keys <card>       the key of each take, for --edits\n"
        "  cardpull ub-swap <user bits>   month and day swapped\n"
        "  cardpull convert <card> -o <outdir> [options]\n"
        "\n<card> is the card root, its ZFILES folder, or ZDIR.ZZZ.\n\n"
        "options:\n"
        "  --mono              one file per track (default: poly)\n"
        "  --bits 16|24|32     output bit depth (32 = float), default 24\n"
        "  --tracks 1,3,4      only these track numbers\n"
        "  --folder NAME       only takes in this folder (repeatable)\n"
        "  --take N            only take number N (use with --folder)\n"
        "  --scene-names       name files <scene>_T<take>_<folder><###>\n"
        "  --rf64              RF64 container (required for files over 4 GB)\n"
        "  --format wav|mp3|aac  output format (aac = .m4a, macOS only); MP3/AAC files hold 1-2 channels,\n"
        "                      so poly takes with more tracks become one file per track\n"
        "  --bitrate KBPS      MP3/AAC bitrate, default 256\n"
        "  --skip-existing     don't overwrite existing files\n"
        "  --pullup | --pulldown   adjust the BWF time reference\n"
        "  --tc-offset MS      add an offset (milliseconds) to the BWF time reference\n"
        "  --force48k          stamp 47.952/48.048 kHz files as 48 kHz\n"
        "  --rate HZ           sample-rate convert to 32000, 44100, 48000 or 48048\n"
        "  --from TC --to TC   only convert this timecode range (HH:MM:SS:FF)\n"
        "  --max-size S        split files: 4G, 2G, 1G, 660M (or a byte count)\n"
        "  --no-report         don't write SoundReport_<folder>.csv\n"
        "  --threads N         convert N takes at once (default: one per CPU core, at most 8)\n"
        "  --compat-zaxconvert reproduce ZaxConvert's metadata exactly (testing)\n"
        "\n  cardpull conform [<tx card>...] -o <outdir> --mode add|tx-only|replace|merge [options]\n"
        "  --report CSV        recorder sound report (not needed for merge); WAVs are read from its folder\n"
        "                      without --report, every WAV under --recorder-dir is used (e.g. a mirror card)\n"
        "  --recorder-dir DIR  where the recorder WAVs are, if not next to the CSV\n"
        "  --replace-track T   replace mode: recorder track name or number (default: the matching track)\n"
        "  --offset MS         transmitter delay to use when latency isn't measured\n"
        "  --no-align          don't measure latency/drift (use --offset)\n"
        "  --max-latency MS    latency search range, default 100\n"
        "  --no-level          replace mode: don't match the replaced track's level\n"
        "  --rate HZ --bits N  merge mode output format (default 48000, 24)\n"
        "  --file NAME         only this recorder file\n"
        "  --date MMDDYY       only transmitter takes from this date (user bits)\n"
        "  --edits FILE        take info edits (see cardpull keys); also for convert\n"
        "  --mono              one file per track (NAME_1.WAV, NAME_2.WAV...)\n"
        "  --other DIR[=NAME]  another recorder's poly WAVs (folder or file), jammed to the same timecode:\n"
        "                      their tracks are added to the recorder files they overlap (repeatable;\n"
        "                      with --other, transmitter cards are optional)\n"
        "\n"
        "  cardpull resync <tx card>... --report ConformReport.csv --file <recorder WAV path> --unit <transmitter> --latency MS\n"
        "                      conform one recorder file again with that transmitter's latency set by hand\n"
        "                      (as listed in the report); replaces the file and updates its report rows\n");
}

static int show_progress(void *ctx, uint64_t done, uint64_t total, const char *what) {
    int *last = ctx, pct = total ? (int)(done * 100 / total) : 100;
    if (pct / 10 != *last / 10) { fprintf(stderr, "\r  %s %3d%%", what, pct); *last = pct; }
    return 0;
}

typedef struct { cp_card *c; const int *picked; int files, failures, last; } batch_cli;

static int cli_batch_progress(void *ctx, uint64_t done, uint64_t total, const char *what) {
    batch_cli *b = ctx; (void)what;
    return show_progress(&b->last, done, total, "converting");
}

/* One take finished (called by the batch, never two at once). */
static void cli_item_done(void *ctx, int i, int r, const char *err) {
    batch_cli *b = ctx;
    const cp_take *t = cp_card_take(b->c, b->picked[i]);
    const char *cr = isatty(2) ? "\r" : "";
    if (r < 0) { fprintf(stderr, "%s  %s/%03d: error: %s\n", cr, t->folder_name, t->slot, err); b->failures++; }
    else if (r == 0) fprintf(stderr, "%s  %s/%03d: skipped\n", cr, t->folder_name, t->slot);
    else { b->files += r; fprintf(stderr, "%s  %s/%03d: %d file(s)\n", cr, t->folder_name, t->slot, r); }
}

static void print_line(void *ctx, const char *line) { (void)ctx; fprintf(stderr, "\r  %s\n", line); }

/* cardpull resync <tx card>... --report ConformReport.csv --file RECORDER.WAV --unit NAME --latency MS */
/* cardpull postreport -o <dir> [--columns a,b,c] [--production X] [--mixer X] [--mode add|tx-only|replace|merge]
                      [--no-csv] [--no-pdf] [--no-workflow] [--tx "LAV02: card ZAXCOMSD"]... <conform folder>... */
static int postreport_main(int argc, char **argv) {
    cp_post_report_options o; cp_post_report_options_default(&o);
    const char *out = NULL, *dirs[64], *tx[32]; int nd = 0, nt = 0;
    o.app = "Card Pull " CP_VERSION;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "-o") && v) { out = v; i++; }
        else if (!strcmp(a, "--columns") && v) { o.columns = v; i++; }
        else if (!strcmp(a, "--production") && v) { o.production = v; i++; }
        else if (!strcmp(a, "--mixer") && v) { o.mixer = v; i++; }
        else if (!strcmp(a, "--phone") && v) { o.phone = v; i++; }
        else if (!strcmp(a, "--email") && v) { o.email = v; i++; }
        else if (!strcmp(a, "--notes") && v) { o.notes = v; i++; }
        else if (!strcmp(a, "--source") && v) { o.recorder_source = v; i++; }
        else if (!strcmp(a, "--tx") && v) { if (nt < 32) tx[nt++] = v; i++; }
        else if (!strcmp(a, "--mode") && v) {
            o.mode = !strcmp(v, "tx-only") ? CP_CONFORM_TX_ONLY : !strcmp(v, "replace") ? CP_CONFORM_REPLACE_TRACK
                   : !strcmp(v, "merge") ? CP_CONFORM_MERGE_TX : CP_CONFORM_ADD_TRACKS; i++;
        }
        else if (!strcmp(a, "--no-csv")) o.csv = 0;
        else if (!strcmp(a, "--no-pdf")) o.pdf = 0;
        else if (!strcmp(a, "--no-workflow")) { o.workflow_in_report = 0; o.workflow_file = 0; }
        else if (nd < 64) dirs[nd++] = a;
    }
    if (!out || !nd) {
        fprintf(stderr, "usage: cardpull postreport -o <dir> [--columns ids] [--production X] [--mixer X] [--mode add|tx-only|replace|merge] "
                        "[--no-csv] [--no-pdf] [--no-workflow] <conform folder>...\ncolumns:");
        for (int i = 0; i < cp_post_column_count(); i++) fprintf(stderr, " %s%s", cp_post_column_id(i), cp_post_column_default(i) ? "*" : "");
        fputc('\n', stderr);
        return 2;
    }
    o.tx_cards = tx; o.ntx = nt;
    char written[4096], err[256];
    int n = cp_write_post_report(out, dirs, nd, &o, written, sizeof written, err, sizeof err);
    if (n < 0) { fprintf(stderr, "postreport: %s\n", err); return 1; }
    printf("%s\n", written);
    return 0;
}

typedef struct cli_edit cli_edit;
static int load_edits(const char *path, cli_edit **out);
static int wav_edits_of(const cli_edit *ed, int ne, cp_wav_edit **out);
static void apply_card_edits(cp_card *c, const cli_edit *ed, int ne);

static int resync_main(int argc, char **argv) {
    const char *cards[16]; int ncards = 0; const char *report = NULL, *file = NULL, *unit = NULL; double ms = 0; int have = 0;
    const char *odirs[16], *olabels[16]; int nother = 0; static char obuf[16][1200]; const char *edits_path = NULL;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        #define NEXT() (i + 1 < argc ? argv[++i] : "")
        if (!strcmp(a, "--other") && nother < 16) {
            snprintf(obuf[nother], sizeof obuf[0], "%s", NEXT());
            char *eq = strrchr(obuf[nother], '='); olabels[nother] = NULL;
            if (eq) { *eq = 0; olabels[nother] = eq + 1; }
            odirs[nother] = obuf[nother]; nother++;
        }
        else if (!strcmp(a, "--edits")) edits_path = NEXT();
        else if (!strcmp(a, "--report")) report = NEXT();
        else if (!strcmp(a, "--file")) file = NEXT();
        else if (!strcmp(a, "--unit")) unit = NEXT();
        else if (!strcmp(a, "--latency")) { ms = atof(NEXT()); have = 1; }
        else if (a[0] == '-') { fprintf(stderr, "unknown option %s\n", a); return 2; }
        else if (ncards < 16) cards[ncards++] = a;
        #undef NEXT
    }
    if (!ncards || !report || !file || !unit || !have) { usage(); return 2; }
    cp_card *tx[16]; char err[512] = "";
    for (int c = 0; c < ncards; c++) {
        tx[c] = cp_card_open(cards[c], err, sizeof err);
        if (!tx[c]) { fprintf(stderr, "error: %s\n", err); return 1; }
    }
    cp_conform_options extra; cp_conform_options_default(&extra);
    extra.other_dirs = odirs; extra.other_labels = olabels; extra.nother = nother;
    cli_edit *ed = NULL; int ne = 0; cp_wav_edit *wed = NULL;
    if (edits_path) {
        if ((ne = load_edits(edits_path, &ed)) < 0) return 2;
        extra.nwav_edits = wav_edits_of(ed, ne, &wed); extra.wav_edits = wed;
        for (int c = 0; c < ncards; c++) apply_card_edits(tx[c], ed, ne);
    }
    int last = -1;
    int r = cp_conform_redo_ex(tx, ncards, report, file, unit, ms, &extra, isatty(2) ? show_progress : NULL, &last, err, sizeof err);
    for (int c = 0; c < ncards; c++) cp_card_close(tx[c]);
    free(ed); free(wed);
    if (r < 0) { fprintf(stderr, "\nerror: %s\n", err); return 1; }
    fprintf(stderr, "%s conformed again with %s at %.3f ms; %s updated\n", file, unit, ms, report);
    return 0;
}

/* ---------------------------------------------------------- edits file (--edits)
   Tab-separated lines (the apps keep the same edits as JSON):
     take <label> <folder> <slot> <tc samples> <samples> field=value...
     wav  <file name> <size> <time reference> field=value...
   Fields: scene take note circled(0/1) ub(8 hex digits) trk<N>(track number N). */
struct cli_edit { int wav; char label[64], folder[33]; int slot; uint64_t tc, samples; char name[512]; uint64_t size, tref; cp_take_edit e; };

static int parse_edit_field(cp_take_edit *e, const char *kv) {
    const char *eq = strchr(kv, '='); if (!eq) return -1;
    size_t kl = (size_t)(eq - kv); const char *v = eq + 1;
    if (kl == 5 && !strncmp(kv, "scene", 5)) { e->set |= CP_EDIT_SCENE; snprintf(e->scene, sizeof e->scene, "%s", v); }
    else if (kl == 4 && !strncmp(kv, "take", 4)) { e->set |= CP_EDIT_TAKE; snprintf(e->take, sizeof e->take, "%s", v); }
    else if (kl == 4 && !strncmp(kv, "note", 4)) { e->set |= CP_EDIT_NOTE; snprintf(e->note, sizeof e->note, "%s", v); }
    else if (kl == 7 && !strncmp(kv, "circled", 7)) { e->set |= CP_EDIT_CIRCLED; e->circled = atoi(v) != 0; }
    else if (kl == 2 && !strncmp(kv, "ub", 2)) { e->set |= CP_EDIT_UB; e->userbits = (uint32_t)strtoul(v, NULL, 16); }
    else if (kl > 3 && !strncmp(kv, "trk", 3)) {
        int k = atoi(kv + 3); if (k < 1 || k > CP_MAX_TRACKS) return -1;
        e->names_set |= 1u << (k - 1); snprintf(e->track_names[k - 1], sizeof e->track_names[0], "%s", v);
    } else return -1;
    return 0;
}

static int load_edits(const char *path, cli_edit **out) {
    FILE *f = fopen(path, "r"); if (!f) { fprintf(stderr, "error: can't read %s\n", path); return -1; }
    int n = 0, cap = 0; char line[4096];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *fld[64]; int nf = 0;
        for (char *p = line; nf < 64; ) { fld[nf++] = p; char *t = strchr(p, '\t'); if (!t) break; *t = 0; p = t + 1; }
        if (nf < 1 || !fld[0][0] || fld[0][0] == '#') continue;
        cli_edit ce; memset(&ce, 0, sizeof ce);
        int first;
        if (!strcmp(fld[0], "take") && nf >= 6) {
            snprintf(ce.label, sizeof ce.label, "%s", fld[1]); snprintf(ce.folder, sizeof ce.folder, "%s", fld[2]);
            ce.slot = atoi(fld[3]); ce.tc = strtoull(fld[4], NULL, 10); ce.samples = strtoull(fld[5], NULL, 10); first = 6;
        } else if (!strcmp(fld[0], "wav") && nf >= 4) {
            ce.wav = 1; snprintf(ce.name, sizeof ce.name, "%s", fld[1]); ce.size = strtoull(fld[2], NULL, 10); ce.tref = strtoull(fld[3], NULL, 10); first = 4;
        } else { fprintf(stderr, "error: %s: bad line: %s\n", path, fld[0]); fclose(f); return -1; }
        for (int i = first; i < nf; i++) if (fld[i][0] && parse_edit_field(&ce.e, fld[i])) { fprintf(stderr, "error: %s: bad field %s\n", path, fld[i]); fclose(f); return -1; }
        if (n == cap) { cap = cap ? cap * 2 : 16; cli_edit *q = realloc(*out, sizeof *q * (size_t)cap); if (!q) { fclose(f); return -1; } *out = q; }
        (*out)[n++] = ce;
    }
    fclose(f);
    return n;
}

/* The wav lines, as conform takes them (names point into ed). */
static int wav_edits_of(const cli_edit *ed, int ne, cp_wav_edit **out) {
    int n = 0; *out = calloc((size_t)ne + 1, sizeof **out);
    for (int k = 0; k < ne && *out; k++) if (ed[k].wav) {
        (*out)[n].name = ed[k].name; (*out)[n].size = ed[k].size; (*out)[n].tref = ed[k].tref; (*out)[n].e = ed[k].e; n++;
    }
    return n;
}

/* Apply the take lines that match this card's takes. */
static void apply_card_edits(cp_card *c, const cli_edit *ed, int ne) {
    for (int i = 0; i < cp_card_take_count(c); i++) {
        const cp_take *t = cp_card_take_original(c, i);
        for (int k = 0; k < ne; k++) {
            const cli_edit *x = &ed[k];
            if (x->wav || strcmp(x->label, cp_card_label(c)) || strcmp(x->folder, t->folder_name) || x->slot != t->slot ||
                x->tc != t->tc_samples || x->samples != t->samples) continue;
            cp_card_edit_take(c, i, &x->e);
        }
    }
}

static int conform_main(int argc, char **argv) {
    cp_conform_options co; cp_conform_options_default(&co);
    const char *cards[16]; int ncards = 0;
    const char *odirs[16], *olabels[16]; int nother = 0; char obuf[16][1200];
    const char *edits_path = NULL;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        #define NEXT() (i + 1 < argc ? argv[++i] : "")
        if (!strcmp(a, "-o")) co.out_dir = NEXT();
        else if (!strcmp(a, "--report")) co.report_csv = NEXT();
        else if (!strcmp(a, "--recorder-dir")) co.recorder_dir = NEXT();
        else if (!strcmp(a, "--mode")) {
            const char *m = NEXT();
            if (!strcmp(m, "tx-only")) co.mode = CP_CONFORM_TX_ONLY;
            else if (!strcmp(m, "add")) co.mode = CP_CONFORM_ADD_TRACKS;
            else if (!strcmp(m, "replace")) co.mode = CP_CONFORM_REPLACE_TRACK;
            else if (!strcmp(m, "merge")) co.mode = CP_CONFORM_MERGE_TX;
            else { fprintf(stderr, "unknown mode %s\n", m); return 2; }
        }
        else if (!strcmp(a, "--replace-track")) co.replace_track = NEXT();
        else if (!strcmp(a, "--offset")) { co.offset_ms = atof(NEXT()); }
        else if (!strcmp(a, "--no-align")) co.auto_align = 0;
        else if (!strcmp(a, "--max-latency")) co.max_latency_ms = atof(NEXT());
        else if (!strcmp(a, "--no-level")) co.match_level = 0;
        else if (!strcmp(a, "--rate")) co.out_rate = (uint32_t)atoi(NEXT());
        else if (!strcmp(a, "--bits")) co.bits = atoi(NEXT());
        else if (!strcmp(a, "--file")) co.only_file = NEXT();
        else if (!strcmp(a, "--date")) co.only_date = NEXT();
        else if (!strcmp(a, "--edits") && i + 1 < argc) edits_path = argv[++i];
        else if (!strcmp(a, "--mono")) co.layout = CP_MONO;
        else if (!strcmp(a, "--other")) {
            const char *v = NEXT();
            if (nother < 16) {
                snprintf(obuf[nother], sizeof obuf[0], "%s", v);
                char *eq = strrchr(obuf[nother], '=');
                olabels[nother] = NULL;
                if (eq) { *eq = 0; olabels[nother] = eq + 1; }
                odirs[nother] = obuf[nother]; nother++;
            }
        }
        else if (a[0] == '-') { fprintf(stderr, "unknown option %s\n", a); return 2; }
        else if (ncards < 16) cards[ncards++] = a;
        #undef NEXT
    }
    if ((!ncards && !nother) || !co.out_dir) { usage(); return 2; }
    co.other_dirs = odirs; co.other_labels = olabels; co.nother = nother;
    cli_edit *ed = NULL; int ne = 0;
    cp_wav_edit *wed = NULL;
    if (edits_path) {
        if ((ne = load_edits(edits_path, &ed)) < 0) return 2;
        co.nwav_edits = wav_edits_of(ed, ne, &wed); co.wav_edits = wed;
    }
    cp_card *tx[16]; char err[512] = "";
    for (int c = 0; c < ncards; c++) {
        tx[c] = cp_card_open(cards[c], err, sizeof err);
        if (!tx[c]) { fprintf(stderr, "error: %s\n", err); return 1; }
        if (!cp_card_is_transmitter(tx[c])) { fprintf(stderr, "error: %s is not a transmitter card\n", cards[c]); return 1; }
        apply_card_edits(tx[c], ed, ne);
    }
    co.log = print_line;
    int last = -1;
    int n = cp_conform(tx, ncards, &co, isatty(2) ? show_progress : NULL, &last, err, sizeof err);
    for (int c = 0; c < ncards; c++) cp_card_close(tx[c]);
    free(ed); free(wed);
    if (n < 0) { fprintf(stderr, "\nerror: %s\n", err); return 1; }
    fprintf(stderr, "%d file(s) written to %s (see ConformReport.csv)\n", n, co.out_dir);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 3 && !strcmp(argv[1], "ub-swap")) {      /* user bits with month and day swapped */
        uint32_t out;
        if (cp_ub_swap_month_day((uint32_t)strtoul(argv[2], NULL, 16), &out)) { fprintf(stderr, "error: %s: month and day can't be swapped\n", argv[2]); return 1; }
        printf("%08X\n", out); return 0;
    }
    if (argc < 3) { usage(); return 2; }
    if (!strcmp(argv[1], "conform")) return conform_main(argc, argv);
    if (!strcmp(argv[1], "resync")) return resync_main(argc, argv);
    if (!strcmp(argv[1], "postreport")) return postreport_main(argc, argv);
    const char *cmd = argv[1], *card_path = argv[2];
    char err[512] = "";
    cp_card *c = cp_card_open(card_path, err, sizeof err);
    if (!c) { fprintf(stderr, "error: %s\n", err); return 1; }
    int n = cp_card_take_count(c);

    if (!strcmp(cmd, "keys")) {      /* the key of each take, as --edits files and the apps' edits use it */
        for (int i = 0; i < n; i++) {
            const cp_take *t = cp_card_take(c, i);
            printf("%s\t%s\t%d\t%llu\t%llu\n", cp_card_label(c), t->folder_name, t->slot, (unsigned long long)t->tc_samples, (unsigned long long)t->samples);
        }
        cp_card_close(c);
        return 0;
    }
    if (!strcmp(cmd, "list")) {
        printf("Card %s, %.1f GB, %d takes\n", cp_card_label(c), cp_card_capacity_bytes(c) / 1e9, n);
        printf("%-8s %4s  %-16s %-6s %-8s %-11s %5s %6s %8s  %s\n", "Folder", "Take", "Scene", "Take", "Rate", "Timecode", "Trks", "FPS", "Length", "Tracks");
        for (int i = 0; i < n; i++) {
            const cp_take *t = cp_card_take(c, i);
            char tc[16]; cp_timecode_string(tc, t->tc_samples, t->sample_rate, t->fps_index, ':');
            double secs = t->sample_rate ? (double)t->samples / t->sample_rate : 0;
            printf("%-8s %4d  %-16s %-6s %-8u %-11s %5d %6s %5d:%02d  ", t->folder_name, t->slot, t->scene, t->take,
                   t->sample_rate, tc, t->ntracks, cp_fps_label(t->fps_index), (int)secs / 60, (int)secs % 60);
            int first = 1;
            for (int k = 0; k < CP_MAX_TRACKS; k++) if ((t->track_mask >> k) & 1) {
                printf("%s%d:%s", first ? "" : " ", k + 1, t->track_names[k][0] ? t->track_names[k] : "-"); first = 0; }
            printf("\n");
        }
        cp_card_close(c);
        return 0;
    }
    if (strcmp(cmd, "convert")) { usage(); return 2; }

    cp_options o; cp_options_default(&o);
    const char *folders[64]; int nfolders = 0; int take_no = -1, report = 1;
    int threads = 0;      /* 0: one per CPU core (at most 8) */
    for (int i = 3; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-o") && i + 1 < argc) o.out_dir = argv[++i];
        else if (!strcmp(a, "--edits") && i + 1 < argc) {
            cli_edit *ed = NULL; int ne = load_edits(argv[++i], &ed);
            if (ne < 0) { cp_card_close(c); return 2; }
            apply_card_edits(c, ed, ne); free(ed);
        }
        else if (!strcmp(a, "--mono")) o.layout = CP_MONO;
        else if (!strcmp(a, "--bits") && i + 1 < argc) o.bits = atoi(argv[++i]);
        else if (!strcmp(a, "--tracks") && i + 1 < argc) {
            char *s = argv[++i]; o.track_select = 0;
            for (char *p = strtok(s, ","); p; p = strtok(NULL, ",")) { int k = atoi(p); if (k >= 1 && k <= 24) o.track_select |= 1u << (k - 1); }
        }
        else if (!strcmp(a, "--folder") && i + 1 < argc && nfolders < 64) folders[nfolders++] = argv[++i];
        else if (!strcmp(a, "--take") && i + 1 < argc) take_no = atoi(argv[++i]);
        else if (!strcmp(a, "--scene-names")) o.scene_take_names = 1;
        else if (!strcmp(a, "--format")) {
            const char *f = i + 1 < argc ? argv[++i] : "";
            if (!strcasecmp(f, "wav")) o.format = CP_FORMAT_WAV;
            else if (!strcasecmp(f, "mp3")) o.format = CP_FORMAT_MP3;
            else if (!strcasecmp(f, "aac") || !strcasecmp(f, "m4a")) o.format = CP_FORMAT_AAC;
            else { fprintf(stderr, "unknown format %s (wav, mp3, aac)\n", f); return 2; }
        }
        else if (!strcmp(a, "--bitrate")) o.bitrate_kbps = i + 1 < argc ? atoi(argv[++i]) : 0;
        else if (!strcmp(a, "--rf64")) o.rf64 = 1;
        else if (!strcmp(a, "--skip-existing")) o.skip_existing = 1;
        else if (!strcmp(a, "--pullup")) o.pullup = 1;
        else if (!strcmp(a, "--pulldown")) o.pulldown = 1;
        else if (!strcmp(a, "--tc-offset") && i + 1 < argc) o.tc_offset_ms = atoi(argv[++i]);
        else if (!strcmp(a, "--force48k")) o.force48k = 1;
        else if (!strcmp(a, "--rate") && i + 1 < argc) o.out_rate = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(a, "--from") && i + 1 < argc) o.tc_start = argv[++i];
        else if (!strcmp(a, "--to") && i + 1 < argc) o.tc_end = argv[++i];
        else if (!strcmp(a, "--max-size") && i + 1 < argc) {
            const char *v = argv[++i];
            if (!strcasecmp(v, "4G")) o.max_file_bytes = CP_SIZE_4GB;
            else if (!strcasecmp(v, "2G")) o.max_file_bytes = CP_SIZE_2GB;
            else if (!strcasecmp(v, "1G")) o.max_file_bytes = CP_SIZE_1GB;
            else if (!strcasecmp(v, "660M")) o.max_file_bytes = CP_SIZE_660MB;
            else o.max_file_bytes = strtoull(v, NULL, 10);
        }
        else if (!strcmp(a, "--no-report")) report = 0;
        else if (!strcmp(a, "--threads") && i + 1 < argc) threads = atoi(argv[++i]);
        else if (!strcmp(a, "--compat-zaxconvert")) { o.originator = "Zaxcom ZaxConvert"; o.history_tag = "ZaxConvert"; o.compat_ub_date_bug = 1; o.compat_zaxconvert = 1; }
        else { fprintf(stderr, "unknown option %s\n", a); usage(); return 2; }
    }
    if (o.out_rate && o.out_rate != 32000 && o.out_rate != 44100 && o.out_rate != 48000 && o.out_rate != 48048 &&
        o.out_rate != 88200 && o.out_rate != 96000) { fprintf(stderr, "unsupported --rate %u\n", o.out_rate); return 2; }

    int *picked = malloc(sizeof(int) * (size_t)(n ? n : 1)); int np = 0;
    for (int i = 0; i < n; i++) {
        const cp_take *t = cp_card_take(c, i);
        if (nfolders) { int ok = 0; for (int k = 0; k < nfolders; k++) if (!strcmp(folders[k], t->folder_name)) ok = 1; if (!ok) continue; }
        if (take_no >= 0 && t->slot != take_no) continue;
        picked[np++] = i;
    }
    batch_cli bc = { c, picked, 0, 0, -10 };
    cp_batch_item *items = malloc(sizeof(cp_batch_item) * (size_t)(np ? np : 1));
    for (int k = 0; k < np; k++) { items[k].card = c; items[k].index = picked[k]; }
    cp_convert_batch(items, np, &o, threads, isatty(2) ? cli_batch_progress : NULL, cli_item_done, &bc);
    free(items);
    int failures = bc.failures, files = bc.files;
    if (report) {   /* one report per folder, listing the converted takes */
        for (int k = 0; k < np; k++) {
            const cp_take *t = cp_card_take(c, picked[k]);
            int seen = 0; for (int j = 0; j < k; j++) if (cp_card_take(c, picked[j])->folder == t->folder) seen = 1;
            if (seen) continue;
            int idx[1024], m = 0;
            for (int j = k; j < np && m < 1024; j++) if (cp_card_take(c, picked[j])->folder == t->folder) idx[m++] = picked[j];
            cp_write_sound_report(c, t->folder, idx, m, &o, o.compat_ub_date_bug ? "Zaxconvert V6.73" : CARDPULL_VERSION);
        }
    }
    fprintf(stderr, "%d take(s), %d file(s) written, %d failed\n", np, files, failures);
    free(picked);
    cp_card_close(c);
    return failures ? 1 : 0;
}
