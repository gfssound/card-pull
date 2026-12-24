/*
 * CardPull core — reads Zaxcom Deva/Nova/Maxx-style recorder media
 * (ZFILES/ZDIR.ZZZ + ZBLK####.ZAX) and Zaxcom transmitter (TRX/ZFR) cards,
 * and converts takes to Broadcast WAV.
 *
 * Clean-room-style reimplementation written for interoperability; no code
 * from the original application is included.
 */
#ifndef CARDPULL_H
#define CARDPULL_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CP_MAX_TRACKS   24
#define CP_MAX_FOLDERS  125

typedef struct {
    int      folder;              /* folder index on the card (1..124)            */
    int      slot;                /* take number inside the folder (1..)          */
    char     folder_name[33];     /* "TAPE" / folder name, e.g. "083126"          */
    char     scene[17];
    char     take[9];
    char     note[33];
    uint32_t sample_rate;
    uint8_t  bits;                /* stored bits per sample (24)                  */
    uint8_t  file_type;           /* recorder file type byte                      */
    uint8_t  ntracks;             /* number of recorded tracks                    */
    uint8_t  fps_index;           /* 0=23.976 1=24 2=25 3=29.97 4=29.97DF 5=30 6=30DF */
    uint32_t track_mask;          /* bit i set = track i+1 recorded               */
    char     track_names[CP_MAX_TRACKS][33]; /* indexed by track slot (0-based)   */
    uint64_t tc_samples;          /* start timecode, samples since midnight       */
    uint32_t userbits;
    uint64_t start_lba;           /* first audio sector (card-absolute)           */
    uint64_t size_lba;            /* length in sectors                            */
    uint64_t samples;             /* sample frames per track                      */
    uint32_t date_raw, time_raw;  /* recorder clock (packed)                      */
    uint32_t uid3;                /* extra id used in iXML FAMILY_UID             */
    uint32_t mix_mask;            /* tracks flagged for default mix               */
    uint8_t  mix_level;
    uint16_t chunks_per_cluster;
    /* Source of the take. Transmitter (TRX/ZFR) takes are one or two tracks of
       32 kHz audio in Zaxcom's sub-band codec; they convert to 48 kHz by default. */
    uint8_t  source;              /* CP_SOURCE_RECORDER or CP_SOURCE_TRANSMITTER  */
    uint8_t  trx_channel;         /* transmitter channel index (iXML CHANNEL_INDEX) */
    uint8_t  trx_recovered;       /* segment was left open (e.g. battery died) and was recovered */
    uint16_t trx_blk_sector;      /* codec blocks per audio sector                */
    uint16_t trx_blk_group;       /* codec blocks per 512-sector group            */
    uint32_t trx_seq;             /* recording sequence number                    */
    uint8_t  circled;             /* circled take (from an edit; cards don't store it) */
} cp_take;

enum { CP_SOURCE_RECORDER = 0, CP_SOURCE_TRANSMITTER = 1 };

typedef struct cp_card cp_card;

typedef enum { CP_POLY = 0, CP_MONO = 1 } cp_layout;
enum { CP_FORMAT_WAV = 0, CP_FORMAT_MP3 = 1, CP_FORMAT_AAC = 2 };

typedef struct {
    cp_layout   layout;           /* poly (one interleaved file) or mono (file per track) */
    int         bits;             /* 16, 24, or 32 (32 = IEEE float)              */
    uint32_t    track_select;     /* bitmask of track slots to export (0 = all)   */
    const char *out_dir;          /* folder files are written under (out_dir/<folder>/) */
    int         scene_take_names; /* name files <scene>_T<take>_<folder><###>     */
    int         skip_existing;    /* don't overwrite existing files               */
    int         rf64;             /* write RF64 container (needed above 4 GB)     */
    int         pullup, pulldown; /* timecode pull-up / pull-down adjustment of BWF time ref */
    int         tc_offset_ms;     /* timecode offset applied to BWF time reference */
    int         force48k;         /* stamp 47.952/48.048 kHz files as 48 kHz      */
    uint32_t    out_rate;         /* sample-rate conversion target (0 = keep; transmitter takes: 48 kHz) */
    const char *tc_start;         /* only convert from this timecode "HH:MM:SS:FF" (NULL/"" = take start) */
    const char *tc_end;           /* ... up to this timecode (NULL/"" = take end) */
    uint64_t    max_file_bytes;   /* split files above this size (0 = 4 GB for WAV, unlimited for RF64) */
    /* Metadata branding. Defaults: originator "CardPull", history tag "CardPull". */
    const char *originator;       /* full BWF originator string                   */
    const char *history_tag;      /* T= field in coding history                   */
    /* Reproduce ZaxConvert's user-bits date decoding bug (byte-exact testing only). */
    int         compat_ub_date_bug;
    /* Output format. MP3/AAC files hold one or two channels: poly takes with more
       than two selected tracks are written as one file per track; rates other than
       32/44.1/48 kHz are converted (47.952/48.048 kHz are stamped as 48 kHz). */
    int         format;           /* CP_FORMAT_WAV (default), CP_FORMAT_MP3, CP_FORMAT_AAC (macOS) */
    int         bitrate_kbps;     /* MP3/AAC bitrate per file (default 256) */
    /* Write ZaxConvert's own metadata strings (originator etc.) — testing only. */
    int         compat_zaxconvert;
} cp_options;

typedef int (*cp_progress_fn)(void *ctx, uint64_t done, uint64_t total, const char *what);

void        cp_options_default(cp_options *o);

/* Open a card. `path` may be the card root, its ZFILES folder, or ZDIR.ZZZ. */
cp_card    *cp_card_open(const char *path, char *err, size_t errlen);
void        cp_card_close(cp_card *c);

int             cp_card_take_count(const cp_card *c);
const cp_take  *cp_card_take(const cp_card *c, int index);
const char     *cp_card_label(const cp_card *c);     /* recorder serial / card id */
uint64_t        cp_card_capacity_bytes(const cp_card *c);

/* Convert one take. Returns number of files written, <0 on error (err filled). */
int cp_convert_take(cp_card *c, const cp_take *t, const cp_options *o,
                    cp_progress_fn progress, void *ctx, char *err, size_t errlen);

/* Converting several takes at once, on `threads` worker threads (0 = one per CPU core, at
   most 8). Each worker opens its own handle on each card, so cards can be shared.
   progress(ctx, done, total, what) reports the batch as a whole (in units of the takes'
   lengths); returning non-zero from it stops the batch. item_done(ctx, i, rc, err) is called
   once per item as it finishes (rc as for cp_convert_take; err is "" unless rc < 0). Both
   callbacks may come from any worker thread, but never two at a time.
   Returns 0, or 1 if stopped. */
typedef struct { cp_card *card; int index; } cp_batch_item;
typedef void (*cp_item_done_fn)(void *ctx, int i, int rc, const char *err);
int cp_convert_batch(const cp_batch_item *items, int n, const cp_options *o, int threads,
                     cp_progress_fn progress, cp_item_done_fn item_done, void *ctx);
/* Another handle on the same card (its own open files), for another thread. Close with cp_card_close. */
cp_card *cp_card_dup(const cp_card *c);

/* Editing take info. Edits change the open card's takes in memory (never the card), so
   everything that reads the card afterwards (convert, sound reports, conform) uses them.
   `set` says which fields to change; track names change where names_set has the slot's bit
   (slot = track number - 1). Text is cut to the field's size. */
enum { CP_EDIT_SCENE = 1, CP_EDIT_TAKE = 2, CP_EDIT_NOTE = 4, CP_EDIT_CIRCLED = 8, CP_EDIT_UB = 16 };
typedef struct {
    unsigned set;
    char     scene[17], take[9], note[33];
    int      circled;
    uint32_t userbits;
    char     track_names[CP_MAX_TRACKS][33];
    uint32_t names_set;
} cp_take_edit;
int  cp_card_edit_take(cp_card *c, int index, const cp_take_edit *e);   /* 0, or -1 for a bad index */
int  cp_card_revert_take(cp_card *c, int index);                       /* back to the card's values */
const cp_take *cp_card_take_original(const cp_card *c, int index);      /* the take as read from the card */
void cp_take_apply_edit(cp_take *t, const cp_take_edit *e);             /* the edit applied to a copy */
/* User bits whose date (MMDDYY in the top three bytes) is month/day/year2; the low byte is kept. */
uint32_t cp_ub_with_date(uint32_t ub, int month, int day, int year2);
/* Month and day swapped (for user bits set day-first). -1 if the result isn't a date. */
int cp_ub_swap_month_day(uint32_t ub, uint32_t *out);

/* Build the output file name (no directory) for a take; track = -1 for poly.
   part = 1 for the first (or only) file, 2.. for continuation files ("_p2"). */
void cp_make_filename(char *dst, size_t n, const cp_take *t, const cp_options *o, int track);
void cp_make_filename_part(char *dst, size_t n, const cp_take *t, const cp_options *o, int track, int part);

/* Max-file-size presets (same limits ZaxConvert uses): */
#define CP_SIZE_4GB   0xFF000000ull
#define CP_SIZE_2GB   0x7F000000ull
#define CP_SIZE_1GB   0x3F000000ull
#define CP_SIZE_660MB 600000000ull

/* Parse "HH:MM:SS:FF" (':' ';' '.' separators) into samples since midnight for a
   take's rate and frame rate. Returns 0 on success. */
int cp_parse_timecode(const char *s, uint32_t rate, int fps_index, uint64_t *samples);

/* Sound report CSV for a folder (written to out_dir/<folder>/SoundReport_<folder>.csv). */
int cp_write_sound_report(const cp_card *c, int folder, const int *take_indices, int ntakes,
                          const cp_options *o, const char *app_version);

/* ------------------------------------------------------------- conform */
/* Line transmitter (TRX/ZFR) audio up with recorder files by timecode.
   Recorder files come from a sound report CSV (ZaxConvert / CardPull format);
   the WAVs it lists are read from the CSV's folder (or recorder_dir).
   Wireless latency and transmitter clock drift are measured against the
   recorder track that carries the same mic, and removed. */
typedef enum {
    CP_CONFORM_TX_ONLY = 0,       /* new polywav of the transmitters, matching each recorder file */
    CP_CONFORM_ADD_TRACKS = 1,    /* recorder file + transmitter tracks (named "TX <unit>") */
    CP_CONFORM_REPLACE_TRACK = 2, /* recorder file with one track replaced by its transmitter */
    CP_CONFORM_MERGE_TX = 3       /* no recorder: one polywav per stretch of shared transmitter timecode */
} cp_conform_mode;

/* An edit for one WAV file (see cp_take_edit), matched by file name, size and time reference. */
typedef struct cp_wav_edit { const char *name; uint64_t size, tref; cp_take_edit e; } cp_wav_edit;

typedef struct {
    cp_conform_mode mode;
    const char *report_csv;       /* modes 0-2 */
    const char *recorder_dir;     /* folder holding the recorder WAVs (NULL = the CSV's folder) */
    const char *out_dir;          /* results go here; recorder files are never modified */
    int         auto_align;       /* measure latency + drift (default 1) */
    double      offset_ms;        /* delay applied to transmitter audio when not measured */
    double      max_latency_ms;   /* search range for auto_align (default 100) */
    const char *replace_track;    /* mode 2: recorder track name or number (NULL/"" = best match) */
    int         match_level;      /* mode 2: scale the transmitter to the replaced track's level (default 1) */
    uint32_t    out_rate;         /* mode 3 sample rate (default 48000) */
    int         bits;             /* mode 3 bit depth (default 24) */
    const char *only_file;        /* optional: just this recorder file name */
    const char *only_date;        /* optional: just transmitter takes with this user-bits date, "MMDDYY" */
    void      (*log)(void *ctx, const char *line);   /* per-file results */
    void       *log_ctx;
    const char *set_unit;         /* optional: this transmitter's latency is set by hand ... */
    double      set_latency_ms;   /* ... to this (measured drift is kept) */
    /* Modes 0-2: other recorders' poly WAVs (folders or files, jammed to the same timecode).
       Every track of a file that overlaps a recorder file is added to it, placed by date
       (user bits) and timecode; nothing is measured. tx cards may then be none. */
    const char *const *other_dirs;
    const char *const *other_labels;   /* optional, one per folder (default: the folder's name) */
    int         nother;
    /* Edits for WAV files (recorder files, other recorders' files), wherever they are.
       Track names: trk N = the file's Nth track. */
    const cp_wav_edit *wav_edits;
    int         nwav_edits;
    /* CP_POLY (one file per output) or CP_MONO (one file per track: NAME_1.WAV, NAME_2.WAV...).
       Mono: the report's OutputFile is the file holding the row's track, OutputFiles all of them. */
    int         layout;
} cp_conform_options;

void cp_conform_options_default(cp_conform_options *o);
/* tx_cards: one or more opened transmitter cards. Returns files written, <0 on error.
   Also writes ConformReport.csv to out_dir. */
/* Conform one recorder file again with one transmitter's latency set by hand (the Sync view's
   shift). report_csv: the ConformReport.csv that lists it; the mode, matched track and level
   matching are taken from it and from the conformed file. The conformed file is replaced and
   its rows in the report are updated; the other rows are kept. Returns 1, or <0 on error. */
int  cp_conform_redo(cp_card *const *tx_cards, int ncards, const char *report_csv, const char *recorder_path,
                     const char *unit, double latency_ms, cp_progress_fn progress, void *ctx,
                     char *err, size_t errlen);
/* The same, with what the conform had besides transmitters, from `extra` (may be NULL):
   other_dirs/other_labels/nother and wav_edits/nwav_edits. A mono conform is found from the
   report (OutputFiles) and conformed again as mono. */
int  cp_conform_redo_ex(cp_card *const *tx_cards, int ncards, const char *report_csv, const char *recorder_path,
                        const char *unit, double latency_ms, const cp_conform_options *extra,
                        cp_progress_fn progress, void *ctx, char *err, size_t errlen);
int  cp_conform(cp_card *const *tx_cards, int ncards, const cp_conform_options *o,
                cp_progress_fn progress, void *ctx, char *err, size_t errlen);
int  cp_card_is_transmitter(const cp_card *c);

/* ------------------------------------------------------------- post report
   One report for post production after a Conform run: the sound report's columns (read from
   the conformed WAVs) and the conform's (from each job's ConformReport.csv), as CSV and/or PDF,
   with a write-up of the transmitter-card workflow in the report and/or as its own PDF. */
typedef struct {
    const char *columns;          /* column ids in order, comma separated (NULL/"" = the defaults) */
    int  csv, pdf;                /* PostReport_<name>.csv / .pdf */
    int  workflow_in_report;      /* the workflow write-up in the report too */
    int  workflow_file;           /* TransmitterWorkflow_<name>.pdf */
    const char *name;             /* <name> (NULL = the folder conformed, or today's date) */
    const char *production, *mixer, *phone, *email, *notes;   /* report header */
    const char *app;              /* "Card Pull 0.1.15" */
    /* how the run was done, for the workflow write-up */
    int  mode;                    /* cp_conform_mode */
    int  auto_align, match_level;
    double offset_ms;
    const char *replace_track;
    const char *recorder_source;  /* e.g. "the mirror card NOVA_64G" */
    const char *const *tx_cards;  /* e.g. "LAV02: card ZAXCOMSD, 9 takes" */
    int  ntx;
} cp_post_report_options;

void cp_post_report_options_default(cp_post_report_options *o);
/* The columns there are to choose from, in their default order. group: 0 = sound report, 1 = conform. */
int         cp_post_column_count(void);
const char *cp_post_column_id(int i);
const char *cp_post_column_label(int i);
const char *cp_post_column_desc(int i);
int         cp_post_column_group(int i);
int         cp_post_column_default(int i);
/* Writes into out_dir from the ConformReport.csv (or .ConformReport.csv) in each conform_dirs[i].
   `written` gets the paths written, one per line. Returns the number of files written, or -1. */
int cp_write_post_report(const char *out_dir, const char *const *conform_dirs, int ndirs,
                         const cp_post_report_options *o, char *written, size_t wlen, char *err, size_t errlen);
/* A conform folder's own reports, when not wanted: ConformReport.csv is kept as the hidden
   .ConformReport.csv (the Sync tab reads it), SoundReport_<folder>.csv is removed. */
void cp_conform_tidy_reports(const char *dir, int keep_conform_report, int keep_sound_report);

/* ---------------------------------------------------------------- WAV / BWF metadata
   For audio imported from outside a card: what's needed to list it like a take. */
typedef struct {
    uint32_t rate;
    int      channels, bits;
    uint64_t frames;
    uint64_t tref;              /* BWF time reference: real-time samples since midnight */
    uint64_t tc_samples;        /* the same in timecode samples (÷1.001 at 23.976/29.97), like cp_take */
    int      fps_index;         /* as cp_fps_label, or -1 if the file doesn't say */
    int      has_ub;
    uint32_t userbits;
    char     scene[64], take[32], note[128], tape[64];
    char     date[16];          /* bext origination date "YYYY-MM-DD", or "" */
    char     names[CP_MAX_TRACKS][48];
    int      circled;           /* iXML <CIRCLED>TRUE</CIRCLED> */
} cp_wav_info;
/* The info with an edit (see cp_take_edit) applied; track names: trk N = the Nth track. */
void cp_wav_info_apply_edit(cp_wav_info *w, const cp_take_edit *e);

/* 0 on success; fails for files that aren't PCM/float WAV, BWF or RF64. */
int cp_wav_info_read(const char *path, cp_wav_info *info, char *err, size_t errlen);

/* ---------------------------------------------------------------- WAV reading (playback)
   Any PCM/float WAV, BWF or RF64. Frames come back interleaved, scaled to ±1. */
typedef struct cp_wav_reader cp_wav_reader;
cp_wav_reader *cp_wav_reader_open(const char *path, cp_wav_info *info, char *err, size_t errlen);
/* Frames [start, start+n); anything past the end is silence. Returns frames read from the file, -1 on error. */
long cp_wav_reader_read(cp_wav_reader *r, uint64_t start, size_t n, float *out);
void cp_wav_reader_close(cp_wav_reader *r);
/* For waveforms: the loudest sample (0..1) of each track in each of `bins` equal slices of
   the file, out[c * bins + b]; tracks past max_ch are left out. progress may be NULL. */
int cp_wav_peaks(const char *path, int bins, int max_ch, float *out,
                 cp_progress_fn progress, void *ctx, char *err, size_t errlen);

/* ---------------------------------------------------------------- RF dropout check
   Looks for wireless dropouts on each track: stretches where the audio stops dead
   (the same sample value, usually digital silence, for at least min_ms) in the middle of a
   track that otherwise carries sound. Clipping (full scale) and the start and end of the
   file don't count; dropouts closer together than 50 ms count as one. */
#define CP_DROPOUT_EVENTS 32
typedef struct { uint64_t start, frames; } cp_dropout;
typedef struct {
    int        checked;        /* 0: track is silent or mostly silent, so it wasn't judged */
    int        count;          /* dropouts found */
    double     seconds;        /* their total length */
    cp_dropout ev[CP_DROPOUT_EVENTS];   /* the first ones (frame positions in the file) */
} cp_dropout_track;
typedef struct {
    uint32_t         rate;
    int              channels;
    uint64_t         frames;
    cp_dropout_track track[CP_MAX_TRACKS];
} cp_dropout_report;
/* min_ms <= 0 uses 3 ms. progress may be NULL; returning non-zero from it cancels. */
int cp_dropouts_scan(const char *path, double min_ms, cp_dropout_report *rep,
                     cp_progress_fn progress, void *ctx, char *err, size_t errlen);

/* ---------------------------------------------------------------- sync view
   Excerpts for comparing a recorder file with a transmitter take, before and after conform.
   All audio is one channel at the recorder's rate, scaled to ±1. rec[i] and conf[i] are
   frame (onset_sec*rate - n/2 + i) of the recorder file; tx[i + tx_margin] is the
   transmitter take at its stamped timecode for the same frame. */
typedef struct {
    uint32_t rate;
    double   length_sec;      /* recorder file */
    double   onset_sec;       /* centre of the excerpts */
    float    overview[400];   /* peak level of the recorder track across the file, 0..1 */
    int      n;               /* frames in rec and conf */
    float   *rec;             /* recorder track */
    float   *conf;            /* transmitter track in the conformed file, or NULL */
    float   *tx;              /* n + 2*tx_margin frames, or NULL (card not loaded / no overlap) */
    int      tx_margin;
    int      ncc;             /* cross-correlation, lags -(ncc/2) .. +(ncc/2) frames */
    float   *cc;              /* normalised to ±1, or NULL */
    double   peak_ms;         /* measured lag (GCC-PHAT over the excerpt, sub-sample); positive = transmitter early */
} cp_sync_view;

/* rec_track / conf_track: track name or 1-based number. center_sec < 0 picks the loudest
   onset the transmitter take covers. half_sec: excerpt half-length (e.g. 2). */
int  cp_sync_load(const char *rec_path, const char *rec_track, const char *conf_path, const char *conf_track,
                  cp_card *tx_card, int tx_slot, double center_sec, double half_sec,
                  cp_sync_view *v, char *err, size_t errlen);
void cp_sync_free(cp_sync_view *v);

/* Helpers exposed for UI. */
const char *cp_fps_label(int fps_index);                   /* "23.98", "29.97DF" ... */
void        cp_timecode_string(char *dst, uint64_t samples, uint32_t rate, int fps_index, char sep);
int         cp_tracks_selected(const cp_take *t, uint32_t select);

/* Accessors (convenient from Swift, where fixed C char arrays import as tuples). */
const char *cp_take_folder_name(const cp_take *t);
const char *cp_take_scene(const cp_take *t);
const char *cp_take_take(const cp_take *t);
const char *cp_take_note(const cp_take *t);
const char *cp_take_track_name(const cp_take *t, int slot);

#ifdef __cplusplus
}
#endif
#endif
