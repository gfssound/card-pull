/*
 * CardPull core — compressed output: MP3 (LAME, bundled) and AAC/.m4a
 * (macOS AudioToolbox). Input is interleaved, left-justified int32 PCM.
 */
#define _FILE_OFFSET_BITS 64
#include "cp_internal.h"

#include <stdlib.h>
#include <string.h>
#include <lame.h>
#ifdef __APPLE__
#include <AudioToolbox/AudioToolbox.h>
#endif

const char *cp__ext(const cp_options *o) {
    switch (o->format) {
    case CP_FORMAT_MP3: return ".mp3";
    case CP_FORMAT_AAC: return ".m4a";
    default: return ".WAV";
    }
}

/* Sample rate a compressed file is written at, and whether audio must be
   resampled to get there (47.952/48.048 kHz are stamped as 48 kHz, like
   ZaxConvert's "stamp as 48 kHz" option, rather than resampled). */
uint32_t cp__enc_rate(uint32_t rate, int *resample) {
    *resample = 0;
    if (rate == 32000 || rate == 44100 || rate == 48000) return rate;
    if (rate == 47952 || rate == 48048) return 48000;
    *resample = 1;
    return (rate % 11025 == 0) ? 44100 : 48000;
}

struct cp_enc {
    int format, ch;
    uint32_t rate;
    FILE *f;                       /* MP3 */
    lame_t lame;
    unsigned char *mp3; int mp3cap;
    float *l, *r; size_t cap;      /* deinterleaved scratch */
#ifdef __APPLE__
    ExtAudioFileRef aac;
    float *ibuf;
#endif
};

static void tag_text(char *dst, size_t n, const char *s) { snprintf(dst, n, "%s", s ? s : ""); }

/* Serialises LAME setup across conversion threads. */
#ifdef _WIN32
static INIT_ONCE lame_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION lame_cs;
static BOOL CALLBACK lame_cs_init(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&lame_cs); return TRUE; }
static void lame_lock(int on) { InitOnceExecuteOnce(&lame_once, lame_cs_init, NULL, NULL); if (on) EnterCriticalSection(&lame_cs); else LeaveCriticalSection(&lame_cs); }
#else
static pthread_mutex_t lame_mx = PTHREAD_MUTEX_INITIALIZER;
static void lame_lock(int on) { if (on) pthread_mutex_lock(&lame_mx); else pthread_mutex_unlock(&lame_mx); }
#endif

cp_enc *cp__enc_open(const char *path, const cp_options *o, uint32_t rate, int ch, const cp_take *t,
                     const char *title, const char *artist, char *err, size_t errlen) {
    cp_enc *e = calloc(1, sizeof *e);
    if (!e) { seterr(err, errlen, "out of memory%s", NULL); return NULL; }
    e->format = o->format; e->ch = ch; e->rate = rate;
    int kbps = o->bitrate_kbps > 0 ? o->bitrate_kbps : 256;
    if (ch < 1 || ch > 2) { seterr(err, errlen, "MP3/AAC files hold one or two channels%s", NULL); free(e); return NULL; }

    if (o->format == CP_FORMAT_MP3) {
        if (kbps > 320) kbps = 320;
        e->f = fopen(path, "w+b");
        if (!e->f) { seterr(err, errlen, "can't create %s", path); free(e); return NULL; }
        lame_lock(1);                   /* LAME sets up shared tables the first time: one at a time */
        e->lame = lame_init();
        if (!e->lame) { lame_lock(0); fclose(e->f); free(e); seterr(err, errlen, "MP3 encoder failed to start%s", NULL); return NULL; }
        lame_set_in_samplerate(e->lame, (int)rate);
        lame_set_out_samplerate(e->lame, (int)rate);
        lame_set_num_channels(e->lame, ch);
        lame_set_mode(e->lame, ch == 1 ? MONO : JOINT_STEREO);
        lame_set_brate(e->lame, kbps);
        lame_set_quality(e->lame, 2);
        lame_set_bWriteVbrTag(e->lame, 1);
        /* ID3: title, folder as album, scene/take/timecode/user bits in the comment */
        id3tag_init(e->lame);
        id3tag_v2_only(e->lame);
        char buf[512], tc[16];
        tag_text(buf, sizeof buf, title); id3tag_set_title(e->lame, buf);
        if (t) {
            id3tag_set_album(e->lame, t->folder_name);
            id3tag_set_artist(e->lame, artist && artist[0] ? artist : (o->originator ? o->originator : "Card Pull"));
            cp_timecode_string(tc, t->tc_samples, t->sample_rate, t->fps_index, ':');
            snprintf(buf, sizeof buf, "TC %s  UB %08X%s%s%s%s%s%s", tc, t->userbits,
                     t->scene[0] ? "  Scene " : "", t->scene, t->take[0] ? "  Take " : "", t->take,
                     t->note[0] ? "  Note " : "", t->note);
            id3tag_set_comment(e->lame, buf);
            int y, m, d;
            if (ub_date(t->userbits, 0, &y, &m, &d)) { snprintf(buf, sizeof buf, "%04d", y); id3tag_set_year(e->lame, buf); }
        }
        int lp = lame_init_params(e->lame);
        lame_lock(0);
        if (lp < 0) {
            lame_close(e->lame); fclose(e->f); remove(path); free(e);
            seterr(err, errlen, "MP3 encoder doesn't support this rate/bitrate%s", NULL); return NULL;
        }
        /* LAME writes the ID3v2 tag at the start of the stream itself. */
        return e;
    }

#ifdef __APPLE__
    if (o->format == CP_FORMAT_AAC) {
        AudioStreamBasicDescription out = {0}, in = {0};
        out.mSampleRate = rate; out.mFormatID = kAudioFormatMPEG4AAC; out.mChannelsPerFrame = (UInt32)ch; out.mFramesPerPacket = 1024;
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
        OSStatus s = url ? ExtAudioFileCreateWithURL(url, kAudioFileM4AType, &out, NULL, kAudioFileFlags_EraseFile, &e->aac) : -1;
        if (url) CFRelease(url);
        if (s != noErr) { free(e); seterr(err, errlen, "can't create AAC file %s", path); return NULL; }
        in.mSampleRate = rate; in.mFormatID = kAudioFormatLinearPCM;
        in.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        in.mBitsPerChannel = 32; in.mChannelsPerFrame = (UInt32)ch; in.mFramesPerPacket = 1;
        in.mBytesPerFrame = 4u * (UInt32)ch; in.mBytesPerPacket = in.mBytesPerFrame;
        s = ExtAudioFileSetProperty(e->aac, kExtAudioFileProperty_ClientDataFormat, sizeof in, &in);
        if (s != noErr) { ExtAudioFileDispose(e->aac); remove(path); free(e); seterr(err, errlen, "AAC encoder rejected the input format%s", NULL); return NULL; }
        AudioConverterRef conv = NULL; UInt32 sz = sizeof conv;
        if (ExtAudioFileGetProperty(e->aac, kExtAudioFileProperty_AudioConverter, &sz, &conv) == noErr && conv) {
            UInt32 br = (UInt32)kbps * 1000u;
            AudioConverterSetProperty(conv, kAudioConverterEncodeBitRate, sizeof br, &br);   /* best effort */
            CFArrayRef cfg = NULL;
            ExtAudioFileSetProperty(e->aac, kExtAudioFileProperty_ConverterConfig, sizeof cfg, &cfg);
        }
        return e;
    }
#endif
    free(e);
    seterr(err, errlen, o->format == CP_FORMAT_AAC ? "AAC output needs macOS%s" : "unknown output format%s", NULL);
    return NULL;
}

static int grow(cp_enc *e, size_t frames) {
    if (frames <= e->cap) return 0;
    size_t nc = frames + 4096;
    float *l = realloc(e->l, nc * sizeof(float)); if (!l) return -1; e->l = l;
    float *r = realloc(e->r, nc * sizeof(float)); if (!r) return -1; e->r = r;
#ifdef __APPLE__
    float *ib = realloc(e->ibuf, nc * 2 * sizeof(float)); if (!ib) return -1; e->ibuf = ib;
#endif
    e->cap = nc;
    return 0;
}

/* frames of `e->ch` channels, read from buf[first + k*stride + c]. */
int cp__enc_write(cp_enc *e, const int32_t *buf, int stride, int first, size_t frames) {
    if (!frames) return 0;
    if (grow(e, frames)) return -1;
    const float k = 1.0f / 2147483648.0f;
    for (size_t i = 0; i < frames; i++) {
        const int32_t *p = buf + i * (size_t)stride + first;
        e->l[i] = (float)p[0] * k;
        e->r[i] = e->ch > 1 ? (float)p[1] * k : e->l[i];
    }
    if (e->format == CP_FORMAT_MP3) {
        size_t need = frames * 5 / 4 + 7200;
        if ((size_t)e->mp3cap < need) { unsigned char *nb = realloc(e->mp3, need); if (!nb) return -1; e->mp3 = nb; e->mp3cap = (int)need; }
        size_t done = 0;
        while (done < frames) {
            int n = (int)((frames - done) > 65536 ? 65536 : (frames - done));
            int got = lame_encode_buffer_ieee_float(e->lame, e->l + done, e->r + done, n, e->mp3, e->mp3cap);
            if (got < 0) return -1;
            if (got && fwrite(e->mp3, 1, (size_t)got, e->f) != (size_t)got) return -1;
            done += (size_t)n;
        }
        return 0;
    }
#ifdef __APPLE__
    if (e->format == CP_FORMAT_AAC) {
        for (size_t i = 0; i < frames; i++) {
            e->ibuf[i * (size_t)e->ch] = e->l[i];
            if (e->ch > 1) e->ibuf[i * 2 + 1] = e->r[i];
        }
        AudioBufferList abl;
        abl.mNumberBuffers = 1;
        abl.mBuffers[0].mNumberChannels = (UInt32)e->ch;
        abl.mBuffers[0].mDataByteSize = (UInt32)(frames * (size_t)e->ch * sizeof(float));
        abl.mBuffers[0].mData = e->ibuf;
        return ExtAudioFileWrite(e->aac, (UInt32)frames, &abl) == noErr ? 0 : -1;
    }
#endif
    return -1;
}

/* Finishes the file. `ok` = 0 discards it. Returns 0 on success. */
int cp__enc_close(cp_enc *e, int ok) {
    if (!e) return 0;
    int rc = 0;
    if (e->format == CP_FORMAT_MP3) {
        if (ok) {
            if (e->mp3cap < 7200) { unsigned char *nb = realloc(e->mp3, 7200); if (nb) { e->mp3 = nb; e->mp3cap = 7200; } }
            int got = lame_encode_flush(e->lame, e->mp3, e->mp3cap);
            if (got > 0 && fwrite(e->mp3, 1, (size_t)got, e->f) != (size_t)got) rc = -1;
            lame_mp3_tags_fid(e->lame, e->f);          /* LAME/Xing header with exact length */
        }
        lame_close(e->lame);
        if (fclose(e->f)) rc = -1;
    }
#ifdef __APPLE__
    if (e->format == CP_FORMAT_AAC) {
        if (ExtAudioFileDispose(e->aac) != noErr) rc = -1;
        free(e->ibuf);
    }
#endif
    free(e->mp3); free(e->l); free(e->r); free(e);
    return rc;
}
