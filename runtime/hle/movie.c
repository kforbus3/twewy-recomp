// movie:: (nnMedia) implemented with FFmpeg: an Android MediaExtractor/MediaCodec-style API.
// The game owns the objects (vtable at +0); we keep host state at +8.
//
// Extractor slots: 4 GetTrackCount(int*), 5 GetTrackConfiguration(int, MediaData*), 6 SelectTrack(int),
//   9 GetSampleTrackIndex(size_t*), 10 Read(Buffer*), 11 Advance(), 12 GetSampleTime(int64*),
//   15 SetDataSource(DataSource*, const char* path).
// Decoder slots: 2 Configure(MediaData*), 3 RegisterClientEvents(EventType*[4]), 4 GetOutputFormat(MediaData*),
//   6 Start, 9 AcquireInputBufferIndex(int*, int*), 10 GetInputBuffer(int, Buffer*),
//   11 SendInputBufferForDecode(int, int off, int size, int64 time, uint32 flags),
//   12 AcquireOutputBufferIndex(int*, int64*, uint32*, int*), 13 GetOutputBuffer(int, Buffer*),
//   15 ReleaseOutputBufferIndex(int), 18 GetOutputBufferFormat(int, MediaData*).
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/time.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../settings.h"

#define MOVIE_EOS 4u

// ------------------------------------------------------------------ MediaData (8-byte handle)
typedef struct { char *key; char *sval; int64_t ival; bool is_str; } MdEntry;
typedef struct { MdEntry e[32]; int n; void *codecpar; } MediaData;

static MediaData *md(uint64_t guest) {
    MediaData **p = (MediaData **)(uintptr_t)guest;
    if (!*p) *p = calloc(1, sizeof(MediaData));
    return *p;
}
static void md_clear(MediaData *m) {
    for (int i = 0; i < m->n; i++) { free(m->e[i].key); free(m->e[i].sval); }
    m->n = 0;
    m->codecpar = NULL;
}
static MdEntry *md_slot(MediaData *m, const char *k) {
    for (int i = 0; i < m->n; i++) if (!strcmp(m->e[i].key, k)) return &m->e[i];
    if (m->n == 32) return NULL;
    MdEntry *e = &m->e[m->n++];
    memset(e, 0, sizeof *e);
    e->key = strdup(k);
    return e;
}
static void md_set_int(MediaData *m, const char *k, int64_t v) { MdEntry *e = md_slot(m, k); if (e) { e->ival = v; e->is_str = false; } }
static void md_set_str(MediaData *m, const char *k, const char *v) {
    MdEntry *e = md_slot(m, k);
    if (e) { free(e->sval); e->sval = strdup(v); e->is_str = true; }
}

HLE_FUNC("_ZN5movie9MediaDataC1Ev", md_ctor) { *(uint64_t *)(uintptr_t)c->x[0] = (uint64_t)(uintptr_t)calloc(1, sizeof(MediaData)); }
HLE_FUNC("_ZN5movie9MediaDataC1ERKS0_", md_copy) {
    MediaData *src = md(c->x[1]), *dst = calloc(1, sizeof(MediaData));
    for (int i = 0; i < src->n; i++) {
        dst->e[i].key = strdup(src->e[i].key);
        dst->e[i].sval = src->e[i].sval ? strdup(src->e[i].sval) : NULL;
        dst->e[i].ival = src->e[i].ival;
        dst->e[i].is_str = src->e[i].is_str;
    }
    dst->n = src->n;
    dst->codecpar = src->codecpar;
    *(uint64_t *)(uintptr_t)c->x[0] = (uint64_t)(uintptr_t)dst;
}
HLE_FUNC("_ZN5movie9MediaDataD1Ev", md_dtor) {
    MediaData *m = *(MediaData **)(uintptr_t)c->x[0];
    if (m) { md_clear(m); free(m); }
    *(uint64_t *)(uintptr_t)c->x[0] = 0;
}
HLE_FUNC("_ZN5movie9MediaData5ClearEv", md_clear_hle) { md_clear(md(c->x[0])); }
static void md_log_find(const char *kind, const char *k, int found) {  // (bring-up) the keys the game asks for
    static int n;
    if (n++ < 60) LOG("[movie] MediaData find %s \"%s\": %s\n", kind, k ? k : "(null)", found ? "found" : "missing");
}
HLE_FUNC("_ZNK5movie9MediaData9FindInt32EPKcPi", md_find_int32) {
    MediaData *m = md(c->x[0]);
    const char *k = (const char *)(uintptr_t)c->x[1];
    for (int i = 0; i < m->n; i++)
        if (!m->e[i].is_str && !strcmp(m->e[i].key, k)) { *(int32_t *)(uintptr_t)c->x[2] = (int32_t)m->e[i].ival; md_log_find("int32", k, 1); c->x[0] = 1; return; }
    md_log_find("int32", k, 0);
    c->x[0] = 0;
}
HLE_FUNC("_ZNK5movie9MediaData9FindInt64EPKcPl", md_find_int64) {
    MediaData *m = md(c->x[0]);
    const char *k = (const char *)(uintptr_t)c->x[1];
    for (int i = 0; i < m->n; i++)
        if (!m->e[i].is_str && !strcmp(m->e[i].key, k)) { *(int64_t *)(uintptr_t)c->x[2] = m->e[i].ival; md_log_find("int64", k, 1); c->x[0] = 1; return; }
    md_log_find("int64", k, 0);
    c->x[0] = 0;
}
HLE_FUNC("_ZNK5movie9MediaData10FindStringEPKcPS2_", md_find_string) {
    MediaData *m = md(c->x[0]);
    const char *k = (const char *)(uintptr_t)c->x[1];
    for (int i = 0; i < m->n; i++)
        if (m->e[i].is_str && !strcmp(m->e[i].key, k)) { *(uint64_t *)(uintptr_t)c->x[2] = (uint64_t)(uintptr_t)m->e[i].sval; md_log_find("string", k, 1); c->x[0] = 1; return; }
    md_log_find("string", k, 0);
    c->x[0] = 0;
}
// TWEWY (older SDK): FindRect(key, &left, &top, &right, &bottom) - asked for the "crop" rectangle of a video format.
// FFmpeg output has no crop: the whole picture, from the format's width/height (false when they aren't set).
HLE_FUNC("_ZNK5movie9MediaData8FindRectEPKcPiS3_S3_S3_", md_find_rect) {
    MediaData *m = md(c->x[0]);
    int64_t w = -1, h = -1;
    for (int i = 0; i < m->n; i++)
        if (!m->e[i].is_str && !strcmp(m->e[i].key, "width")) w = m->e[i].ival;
        else if (!m->e[i].is_str && !strcmp(m->e[i].key, "height")) h = m->e[i].ival;
    if (w <= 0 || h <= 0) { c->x[0] = 0; return; }
    int32_t r[4] = {0, 0, (int32_t)w - 1, (int32_t)h - 1};
    for (int i = 0; i < 4; i++) if (c->x[2 + i]) *(int32_t *)(uintptr_t)c->x[2 + i] = r[i];
    c->x[0] = 1;
}

// ------------------------------------------------------------------ Buffer (opaque, <= 0x40 bytes)
typedef struct {
    uint64_t base, capacity;
    int32_t offset, size;
    int64_t i64;
    uint32_t u32;
    int32_t i32;
} MBuffer;
_Static_assert(sizeof(MBuffer) <= 0x40, "movie::Buffer size");
#define BUF(x) ((MBuffer *)(uintptr_t)(x))

HLE_FUNC("_ZN5movie6BufferC1Ev", buf_ctor) { memset(BUF(c->x[0]), 0, sizeof(MBuffer)); }
HLE_FUNC("_ZN5movie6BufferC1EPvm", buf_ctor_ext) {
    MBuffer *b = BUF(c->x[0]);
    memset(b, 0, sizeof *b);
    b->base = c->x[1];
    b->capacity = c->x[2];
    b->size = (int32_t)c->x[2];
}
HLE_FUNC("_ZN5movie6BufferC1Em", buf_ctor_alloc) {
    MBuffer *b = BUF(c->x[0]);
    memset(b, 0, sizeof *b);
    b->base = (uint64_t)(uintptr_t)calloc(1, c->x[1] + 64);
    b->capacity = c->x[1];
    b->size = (int32_t)c->x[1];
}
HLE_FUNC("_ZN5movie6BufferC1ERKS0_", buf_copy) { *BUF(c->x[0]) = *BUF(c->x[1]); }
HLE_FUNC("_ZN5movie6BufferaSERKS0_", buf_assign) { *BUF(c->x[0]) = *BUF(c->x[1]); }
HLE_FUNC("_ZN5movie6BufferD1Ev", buf_dtor) { (void)c; }
HLE_FUNC("_ZNK5movie6Buffer4BaseEv", buf_base) { c->x[0] = BUF(c->x[0])->base; }
// TWEWY (older SDK): Data() = the bytes in range, base + offset
HLE_FUNC("_ZNK5movie6Buffer4DataEv", buf_data) { c->x[0] = BUF(c->x[0])->base + (uint32_t)BUF(c->x[0])->offset; }
HLE_FUNC("_ZNK5movie6Buffer4SizeEv", buf_size) { c->x[0] = (uint32_t)BUF(c->x[0])->size; }
HLE_FUNC("_ZNK5movie6Buffer6OffsetEv", buf_offset) { c->x[0] = (uint32_t)BUF(c->x[0])->offset; }
HLE_FUNC("_ZNK5movie6Buffer8CapacityEv", buf_capacity) { c->x[0] = BUF(c->x[0])->capacity; }
HLE_FUNC("_ZN5movie6Buffer8SetRangeEii", buf_set_range) { BUF(c->x[0])->offset = (int32_t)c->x[1]; BUF(c->x[0])->size = (int32_t)c->x[2]; }
HLE_FUNC("_ZN5movie6Buffer18SetDataAndCapacityEPvm", buf_set_data) {
    MBuffer *b = BUF(c->x[0]);
    b->base = c->x[1];
    b->capacity = c->x[2];
}
HLE_FUNC("_ZN5movie6Buffer12SetInt64DataEl", buf_set_i64) { BUF(c->x[0])->i64 = (int64_t)c->x[1]; }
HLE_FUNC("_ZNK5movie6Buffer12GetInt64DataEv", buf_get_i64) { c->x[0] = (uint64_t)BUF(c->x[0])->i64; }
HLE_FUNC("_ZN5movie6Buffer13SetUint32DataEj", buf_set_u32) { BUF(c->x[0])->u32 = (uint32_t)c->x[1]; }
HLE_FUNC("_ZNK5movie6Buffer13GetUint32DataEv", buf_get_u32) { c->x[0] = BUF(c->x[0])->u32; }
HLE_FUNC("_ZN5movie6Buffer12SetInt32DataEi", buf_set_i32) { BUF(c->x[0])->i32 = (int32_t)c->x[1]; }

HLE_FUNC("_ZN5movie12SetAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", movie_set_allocator) { (void)c; }
HLE_FUNC("_ZN5movie17SetThreadPriorityEi", movie_set_thread_priority) { (void)c; }
HLE_FUNC("_ZN5movie17GetThreadPriorityEv", movie_get_thread_priority) { c->x[0] = 16; }

// ------------------------------------------------------------------ helpers
static uint64_t make_vtable(HostFn *fns, int n, const char *prefix) {
    uint64_t *t = hle_alloc(64 * 8);
    char name[96];
    for (int i = 0; i < 64; i++) {
        snprintf(name, sizeof name, "<%s slot %d>", prefix, i);
        t[i] = hle_register(name, i < n ? fns[i] : NULL);
    }
    return (uint64_t)(uintptr_t)t;
}

// The game reads the audio and video tracks from different threads; FFmpeg's demuxer is not thread-safe.
static pthread_mutex_t ex_lock = PTHREAD_MUTEX_INITIALIZER;

static void *self_state(Cpu *c) { return (void *)(uintptr_t)((uint64_t *)(uintptr_t)c->x[0])[1]; }

static void signal_guest_event(Cpu *c, uint64_t event) {
    if (!event) return;
    uint64_t saved[8];
    memcpy(saved, c->x, sizeof saved);
    c->x[0] = event;
    guest_call(c, guest_sym("_ZN2nn2os11SignalEventEPNS0_9EventTypeE"));
    memcpy(c->x, saved, sizeof saved);
}

static void ok(Cpu *c) { c->x[0] = 0; }

// ------------------------------------------------------------------ Extractor
typedef struct {
    AVFormatContext *fmt;
    int map[16], ntracks;  // exposed track -> stream
    uint64_t selected;  // bitmask of streams
    AVPacket *pkt;
    bool have_pkt, eof;
    // a source read through the game's movie::ClientStreamReader (a game's movies inside its own archives)
    uint64_t reader, handle;  // the guest reader object, its open handle
    int64_t pos, size;
    AVIOContext *avio;
    uint8_t *bounce;  // reads land here first: guest-visible memory (see gs_read)
    AVPacket *q[1024];  // (read ahead, file order: ex_fill hands out the earliest)
    int qn;
} Extractor;

// The next sample: the earliest by decode time of the selected tracks, as the console's extractor gives them - not the
// file's order. TWEWY's movies store a second of audio, then a second of video: in file order the player, fed one
// sample at a time, went through each second of audio at the audio's playing speed with no video sent - the video
// stopped for a second every second (the movies' stutter, 2026-11-29). Packets are read ahead per track (up to
// 1024) until each selected track has one. LARECOMP_MOVIE_FILE_ORDER=1: the file's order, as before.
static int64_t ex_pkt_us(Extractor *e, const AVPacket *p) {
    AVStream *st = e->fmt->streams[p->stream_index];
    int64_t ts = p->dts != AV_NOPTS_VALUE ? p->dts : p->pts;
    return av_rescale_q(ts, st->time_base, (AVRational){1, 1000000});
}
static void ex_flush(Extractor *e) {
    for (int i = 0; i < e->qn; i++) av_packet_free(&e->q[i]);
    e->qn = 0;
}
static void ex_fill(Extractor *e) {
    static int file_order = -1;
    if (file_order < 0) file_order = getenv("LARECOMP_MOVIE_FILE_ORDER") != NULL;
    if (file_order) {
        while (!e->have_pkt && !e->eof) {
            if (av_read_frame(e->fmt, e->pkt) < 0) { e->eof = true; break; }
            if (e->selected & (1ull << e->pkt->stream_index)) e->have_pkt = true;
            else av_packet_unref(e->pkt);
        }
        return;
    }
    if (e->have_pkt || !e->fmt) return;
    for (;;) {
        uint64_t have = 0;
        for (int i = 0; i < e->qn; i++) have |= 1ull << e->q[i]->stream_index;
        if ((have & e->selected) == e->selected || e->eof || e->qn >= (int)(sizeof e->q / sizeof *e->q)) break;
        AVPacket *pk = av_packet_alloc();
        if (av_read_frame(e->fmt, pk) < 0) { av_packet_free(&pk); e->eof = true; break; }
        if (!(e->selected & (1ull << pk->stream_index))) { av_packet_free(&pk); continue; }
        e->q[e->qn++] = pk;
    }
    if (!e->qn) return;
    int best = -1;
    int64_t bt = 0;
    uint64_t seen = 0;
    for (int i = 0; i < e->qn; i++) {
        int si = e->q[i]->stream_index;
        if (seen & (1ull << si)) continue;
        seen |= 1ull << si;
        int64_t t = ex_pkt_us(e, e->q[i]);
        if (best < 0 || t < bt) best = i, bt = t;
    }
    av_packet_unref(e->pkt);
    av_packet_move_ref(e->pkt, e->q[best]);
    av_packet_free(&e->q[best]);
    memmove(&e->q[best], &e->q[best + 1], (size_t)(e->qn - best - 1) * sizeof *e->q);
    e->qn--;
    e->have_pkt = true;
}

static void ex_set_data_source(Cpu *c) {
    Extractor *e = self_state(c);
    const char *path = (const char *)(uintptr_t)c->x[2];
    // "rom:/region_common/movie/title.webm" -> extracted/romfs/region_common/movie/title.webm
    const char *rel = path && strstr(path, ":/") ? strstr(path, ":/") + 2 : path;
    char host[1024];
    snprintf(host, sizeof host, "%s/%s", g_romfs_dir, rel ? rel : "");
    LOG("[movie] open %s -> %s\n", path ? path : "(null)", host);
    if (avformat_open_input(&e->fmt, host, NULL, NULL) < 0 || avformat_find_stream_info(e->fmt, NULL) < 0) {
        LOG("[movie] cannot open %s\n", host);
        c->x[0] = 1;
        return;
    }
    e->pkt = av_packet_alloc();
    e->ntracks = 0;
    for (unsigned i = 0; i < e->fmt->nb_streams && e->ntracks < 16; i++)
        if (e->fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO ||
            (e->fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && g_settings.movie_audio && !getenv("LARECOMP_NO_MOVIE_AUDIO")))
            e->map[e->ntracks++] = (int)i;
    c->x[0] = 0;
}

static void ex_get_track_count(Cpu *c) {
    Extractor *e = self_state(c);
    *(int32_t *)(uintptr_t)c->x[1] = e->fmt ? e->ntracks : 0;
    c->x[0] = 0;
}

static void ex_get_track_config(Cpu *c) {
    Extractor *e = self_state(c);
    int i = (int)c->x[1];
    MediaData *m = md(c->x[2]);
    md_clear(m);
    if (!e->fmt || i >= e->ntracks) { c->x[0] = 1; return; }
    AVStream *s = e->fmt->streams[e->map[i]];
    AVCodecParameters *p = s->codecpar;
    m->codecpar = p;
    if (p->codec_type == AVMEDIA_TYPE_VIDEO) {
        md_set_str(m, "mime", p->codec_id == AV_CODEC_ID_VP9 ? "video/x-vnd.on2.vp9" :
                              p->codec_id == AV_CODEC_ID_VP8 ? "video/x-vnd.on2.vp8" : "video/avc");
        md_set_int(m, "width", p->width);
        md_set_int(m, "height", p->height);
        int fps = s->avg_frame_rate.den ? s->avg_frame_rate.num / s->avg_frame_rate.den : 30;
        md_set_int(m, "frame-rate", fps ? fps : 30);
        static int nlog;
        if (nlog++ < 8) LOG("[movie] video track %dx%d, %d/%d fps\n", p->width, p->height, s->avg_frame_rate.num, s->avg_frame_rate.den);
    } else {
        md_set_str(m, "mime", p->codec_id == AV_CODEC_ID_VORBIS ? "audio/vorbis" : "audio/mp4a-latm");
        md_set_int(m, "sample-rate", p->sample_rate);
        md_set_int(m, "channel-count", p->ch_layout.nb_channels);
    }
    if (e->fmt->duration > 0) md_set_int(m, "durationUs", e->fmt->duration);
    c->x[0] = 0;
}

static void ex_select_track(Cpu *c) {
    Extractor *e = self_state(c);
    int i = (int)c->x[1];
    if (i >= 0 && i < e->ntracks) e->selected |= 1ull << e->map[i];
    c->x[0] = 0;
}

static void ex_get_sample_track(Cpu *c) {
    Extractor *e = self_state(c);
    ex_fill(e);
    if (!e->have_pkt) { c->x[0] = 1; return; }
    uint64_t t = 0;
    for (int i = 0; i < e->ntracks; i++) if (e->map[i] == e->pkt->stream_index) t = (uint64_t)i;
    *(uint64_t *)(uintptr_t)c->x[1] = t;
    c->x[0] = 0;
}

static void ex_read(Cpu *c) {
    Extractor *e = self_state(c);
    MBuffer *b = BUF(c->x[1]);
    ex_fill(e);
    if (!e->have_pkt) { c->x[0] = 1; return; }
    uint32_t n = (uint32_t)e->pkt->size;
    if (n > b->capacity) { LOG("[movie] packet %u > buffer %llu\n", n, b->capacity); n = (uint32_t)b->capacity; }
    memcpy((void *)(uintptr_t)b->base, e->pkt->data, n);
    b->offset = 0;
    b->size = (int32_t)n;
    c->x[0] = 0;
}

static void ex_advance(Cpu *c) {
    Extractor *e = self_state(c);
    if (e->have_pkt) { av_packet_unref(e->pkt); e->have_pkt = false; }
    c->x[0] = 0;
}

static void ex_get_sample_time(Cpu *c) {
    Extractor *e = self_state(c);
    ex_fill(e);
    if (!e->have_pkt) { c->x[0] = 1; return; }
    AVStream *s = e->fmt->streams[e->pkt->stream_index];
    int64_t ts = e->pkt->pts != AV_NOPTS_VALUE ? e->pkt->pts : e->pkt->dts;
    *(int64_t *)(uintptr_t)c->x[1] = av_rescale_q(ts, s->time_base, (AVRational){1, 1000000});
    c->x[0] = 0;
}

// slot 8: SeekTo(int64 timeUs)
static void ex_seek(Cpu *c) {
    Extractor *e = self_state(c);
    if (!e->fmt) { c->x[0] = 1; return; }
    if (e->have_pkt) { av_packet_unref(e->pkt); e->have_pkt = false; }
    ex_flush(e);
    e->eof = false;
    av_seek_frame(e->fmt, -1, (int64_t)c->x[1], AVSEEK_FLAG_BACKWARD);
    c->x[0] = 0;
}

// slot 14: GetCachedDuration(out1, int64* durationUs) -- local files are fully cached
static void ex_cached_duration(Cpu *c) {
    Extractor *e = self_state(c);
    int64_t dur = e->fmt && e->fmt->duration > 0 ? e->fmt->duration : INT64_MAX / 4;
    if (c->x[1]) *(int64_t *)(uintptr_t)c->x[1] = 1;
    if (c->x[2]) *(int64_t *)(uintptr_t)c->x[2] = dur;
    c->x[0] = 0;
}

// Movie objects of this boot (host side; a reboot mid-movie closes them): vtables live in the HLE heap.
static uint64_t g_ex_vt, g_dec_vt;
#define MAX_MOVIE_OBJS 32
static void *g_movie_objs[2][MAX_MOVIE_OBJS];  // [0] Extractor, [1] Decoder
static pthread_mutex_t g_movie_lock = PTHREAD_MUTEX_INITIALIZER;
static void movie_track(int kind, void *p, bool add) {
    pthread_mutex_lock(&g_movie_lock);
    for (int i = 0; i < MAX_MOVIE_OBJS; i++)
        if (g_movie_objs[kind][i] == (add ? NULL : p)) { g_movie_objs[kind][i] = add ? p : NULL; break; }
    pthread_mutex_unlock(&g_movie_lock);
}

static void ex_dtor(Cpu *c) {
    Extractor *e = self_state(c);
    if (e) ex_flush(e);
    if (e && e->fmt) avformat_close_input(&e->fmt);
    if (e) movie_track(0, e, false);
    c->x[0] = 0;
}

static void movie_log_slot(Cpu *c) {
    static int n;
    if (n++ < 20) LOG("[movie] unimplemented virtual (lr=%llx)\n", c->x[30]);
    c->x[0] = 0;
}

static void ex_set_data_source(Cpu *c);
static void ex_set_data_source_path(Cpu *c) { c->x[2] = c->x[1]; ex_set_data_source(c); }  // (path in x1)
#define EX_LOCKED(fn) \
    static void fn##_l(Cpu *c) { pthread_mutex_lock(&ex_lock); fn(c); pthread_mutex_unlock(&ex_lock); }
EX_LOCKED(ex_dtor)
EX_LOCKED(ex_get_track_count)
EX_LOCKED(ex_get_track_config)
EX_LOCKED(ex_select_track)
EX_LOCKED(ex_seek)
EX_LOCKED(ex_get_sample_track)
EX_LOCKED(ex_read)
EX_LOCKED(ex_advance)
EX_LOCKED(ex_get_sample_time)
EX_LOCKED(ex_cached_duration)
EX_LOCKED(ex_set_data_source)
EX_LOCKED(ex_set_data_source_path)

HLE_FUNC("_ZN5movie9ExtractorC1ENS_13ContainerTypeE", movie_extractor_ctor) {
    uint64_t vt = g_ex_vt;
    if (!vt) {
        // slot 2: SetDataSource(const char *path) in the older SDK of TWEWY (Unity calls it after the constructor; 0 = ok)
        HostFn f[16] = {ex_dtor_l, ex_dtor_l, ex_set_data_source_path_l, movie_log_slot, ex_get_track_count_l,
                        ex_get_track_config_l, ex_select_track_l, movie_log_slot, ex_seek_l, ex_get_sample_track_l,
                        ex_read_l, ex_advance_l, ex_get_sample_time_l, movie_log_slot, ex_cached_duration_l,
                        ex_set_data_source_l};
        vt = g_ex_vt = make_vtable(f, 16, "Extractor");
    }
    uint64_t *self = (uint64_t *)(uintptr_t)c->x[0];
    self[0] = vt;
    Extractor *e = calloc(1, sizeof(Extractor));
    self[1] = (uint64_t)(uintptr_t)e;
    movie_track(0, e, true);
}

// ------------------------------------------------------------------ Decoder
#define NIN 4
#define NOUT 6
#define NPENDING 16

typedef struct {
    int idx;
    int64_t time;
    uint32_t flags;
} OutReady;

typedef struct {
    AVCodecContext *ctx;
    AVFrame *frame;
    AVPacket *pkt;
    bool video;
    uint64_t events[4];  // input available, output available, format changed, error
    uint8_t *in_mem[NIN];
    uint32_t in_cap;
    bool in_busy[NIN];
    uint8_t *out_mem[NOUT];
    uint32_t out_cap, out_size[NOUT];
    bool out_busy[NOUT];
    OutReady ready[NOUT];
    int nready;
    int width, height, stride, sample_rate, channels;
    struct SwsContext *sws;
    uint8_t *rgba;
    AVFrame *pending[NPENDING];
    int64_t pending_time[NPENDING];
    int npending;
    bool eos_pending;
    int64_t eos_time;
    bool stopped;  // Stop / destroyed: no more events (see dec_stop)
    uint64_t player;  // the CMoviePlayer feeding it (a video decoder: dec_send_input), 0 = not known
    int next_out;     // the output buffer after the last one used (emit_frame: round the ring)
    pthread_mutex_t lock;
    bool eos_sent;  // end of stream handed out (once: dec_acquire_output)
    bool eos_input;  // end of input seen (only the first queues an end of stream)
    bool pace_on;           // (video_due without a known player: the wall clock)
    int64_t pace_wall0, pace_pts0, pace_last;  // (us: when / which frame it was anchored, the last frame out)
    bool pace_held;         // (a frame refused for its time: movie_frame_tick signals output again)
} Decoder;

// The movies' time step, microseconds (CMovieList::Update's dt, each frame: runtime/hle/game.c rt_movie_dt)
static _Atomic int64_t g_movie_dt = 16667;
void movie_clock_advance(float dt) {
    if (dt > 0 && dt < 1) g_movie_dt = (int64_t)(dt * 1e6f + 0.5f);
}

// Input / output buffers live in the HLE heap, which only a reboot frees: buffers of destroyed decoders are kept
// for the next movie (the title's attract loop replays the opening, ~37 MB of buffers per showing).
static struct { uint8_t *mem; uint32_t size; } g_buf_pool[64];
static int g_nbuf_pool;
static pthread_mutex_t g_pool_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *buf_get(uint32_t size) {
    pthread_mutex_lock(&g_pool_lock);
    for (int i = 0; i < g_nbuf_pool; i++)
        if (g_buf_pool[i].size == size) {
            uint8_t *m = g_buf_pool[i].mem;
            g_buf_pool[i] = g_buf_pool[--g_nbuf_pool];
            pthread_mutex_unlock(&g_pool_lock);
            return m;
        }
    pthread_mutex_unlock(&g_pool_lock);
    return hle_alloc(size);
}
static void buf_put(uint8_t *m, uint32_t size) {
    if (!m) return;
    pthread_mutex_lock(&g_pool_lock);
    if (g_nbuf_pool < 64) g_buf_pool[g_nbuf_pool++].mem = m, g_buf_pool[g_nbuf_pool - 1].size = size;
    pthread_mutex_unlock(&g_pool_lock);
}

// Signal one of the game's decoder events unless the decoder was stopped. Under the lock so a Stop on another
// thread can't slip between the check and the signal.
static void dec_signal(Cpu *c, Decoder *d, int i) {
    pthread_mutex_lock(&d->lock);
    if (!d->stopped) signal_guest_event(c, d->events[i]);
    pthread_mutex_unlock(&d->lock);
}

typedef struct NvnTexture NvnTexture;
void renderer_upload_rgba(NvnTexture *t, const void *rgba, uint32_t w, uint32_t h, uint32_t stride);

static void dec_configure(Cpu *c) {
    Decoder *d = self_state(c);
    MediaData *m = md(c->x[1]);
    AVCodecParameters *p = m->codecpar;
    if (!p) { LOG("[movie] Configure without codec parameters\n"); c->x[0] = 1; return; }
    const AVCodec *codec = avcodec_find_decoder(p->codec_id);
    d->ctx = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(d->ctx, p);
    // Two frame threads: each frame thread holds back a frame (4 held back three, and the title screen's movie came out
    // of the decoder late, in bursts: video_due); one decodes in the game's own thread, up to 27 ms a packet.
    // LARECOMP_MOVIE_THREADS=<n>: another count.
    d->ctx->thread_count = getenv("LARECOMP_MOVIE_THREADS") ? atoi(getenv("LARECOMP_MOVIE_THREADS")) : 2;
    if (avcodec_open2(d->ctx, codec, NULL) < 0) { LOG("[movie] cannot open decoder\n"); c->x[0] = 1; return; }
    d->frame = av_frame_alloc();
    d->pkt = av_packet_alloc();
    d->video = p->codec_type == AVMEDIA_TYPE_VIDEO;
    d->width = p->width;
    d->height = p->height;
    // NV12 rows: a game may read no "nv12-y-stride" (others do, with rows padded to 256):
    // its rows are the width apart
    d->stride = (p->width + 15) & ~15;
    d->sample_rate = p->sample_rate;
    d->channels = p->ch_layout.nb_channels;
    d->in_cap = d->video ? 4 << 20 : 256 << 10;
    d->out_cap = d->video ? (uint32_t)(d->stride * ((d->height + 15) & ~15) * 3 / 2) : 64 << 10;
    for (int i = 0; i < NIN; i++) d->in_mem[i] = buf_get(d->in_cap);
    for (int i = 0; i < NOUT; i++) d->out_mem[i] = buf_get(d->out_cap);
    LOG("[movie] decoder %s configured: %dx%d %d Hz %d ch\n", codec->name, d->width, d->height, d->sample_rate, d->channels);
    c->x[0] = 0;
}

static void dec_register_events(Cpu *c) {
    Decoder *d = self_state(c);
    memcpy(d->events, (void *)(uintptr_t)c->x[1], sizeof d->events);
    c->x[0] = 0;
}

static void dec_output_format(Decoder *d, MediaData *m) {
    md_clear(m);
    if (d->video) {
        md_set_str(m, "mime", "video/raw");
        md_set_int(m, "width", d->width);
        md_set_int(m, "height", d->height);
        md_set_int(m, "nv12-y-stride", d->stride);
        md_set_int(m, "nv12-y-offset", 0);
        md_set_int(m, "nv12-uv-offset", d->stride * ((d->height + 15) & ~15));
        md_set_int(m, "nv12-colorspace", 0);
    } else {
        md_set_str(m, "mime", "audio/raw");
        md_set_int(m, "sample-rate", d->sample_rate);
        md_set_int(m, "channel-count", d->channels);
    }
}

static void dec_get_output_format(Cpu *c) { dec_output_format(self_state(c), md(c->x[1])); c->x[0] = 0; }
static void dec_get_output_buffer_format(Cpu *c) { dec_output_format(self_state(c), md(c->x[2])); c->x[0] = 0; }

static void dec_start(Cpu *c) {
    Decoder *d = self_state(c);
    pthread_mutex_lock(&d->lock);
    d->stopped = false;
    d->eos_input = d->eos_sent = false;
    pthread_mutex_unlock(&d->lock);
    dec_signal(c, d, 0);  // all input buffers are free
    c->x[0] = 0;
}

// slot 6: Stop. The game's player (0x7000912640) stops both decoders, stops its renderer threads, deletes the
// decoders and nulls its pointers to them, and only then tells its decoder thread (0x70009114b0) to exit: an event
// of ours still set by then wakes that thread into a virtual call through the null decoder (signal 11 after the
// title's attract movie, when the thread was slow to run). A stopped hardware decoder signals nothing, so stop
// signalling here and clear what is still set.
static void dec_stop(Cpu *c) {
    Decoder *d = self_state(c);
    static uint64_t clear_event;
    if (!clear_event) clear_event = guest_sym("_ZN2nn2os10ClearEventEPNS0_9EventTypeE");
    pthread_mutex_lock(&d->lock);
    if (!d->stopped) {
        d->stopped = true;
        LOG("[movie] decoder %s stopped\n", d->video ? "video" : "audio");
        uint64_t saved[8];
        memcpy(saved, c->x, sizeof saved);
        for (int i = 0; i < 4; i++)
            if (d->events[i]) { c->x[0] = d->events[i]; guest_call(c, clear_event); }
        memcpy(c->x, saved, sizeof saved);
    }
    pthread_mutex_unlock(&d->lock);
    c->x[0] = 0;
}

static uint64_t n_acq_in, n_send, n_acq_out, n_get_out, n_rel_out, n_frames;
static void movie_stats(void) {
    static uint64_t last;
    uint64_t now = n_acq_in + n_send + n_acq_out + n_rel_out;
    if (now / 200 != last / 200)
        LOG("[movie] acq_in %llu send %llu frames %llu acq_out %llu get_out %llu rel_out %llu\n", n_acq_in, n_send,
            n_frames, n_acq_out, n_get_out, n_rel_out);
    last = now;
}

static void dec_acquire_input(Cpu *c) {
    Decoder *d = self_state(c);
    n_acq_in++;
    movie_stats();
    pthread_mutex_lock(&d->lock);
    int out_free = 0;
    for (int i = 0; i < NOUT; i++) if (!d->out_busy[i]) out_free++;
    if (out_free < 2 || d->npending) {  // backpressure
        static uint64_t nbp;
        if (d->video && getenv("LARECOMP_MOVIE_TIMING") && (++nbp % 50) == 1)
            LOG("[movie] input refused (%llu so far): outputs free %d, pending %d\n", (unsigned long long)nbp, out_free, d->npending);
        pthread_mutex_unlock(&d->lock);
        c->x[0] = 1;
        return;
    }
    int idx = -1, free_n = 0;
    for (int i = 0; i < NIN; i++)
        if (!d->in_busy[i]) { if (idx < 0) idx = i; else free_n++; }
    if (idx >= 0) d->in_busy[idx] = true;
    pthread_mutex_unlock(&d->lock);
    if (idx < 0) { c->x[0] = 1; return; }
    *(int32_t *)(uintptr_t)c->x[1] = idx;
    if (c->x[2]) *(int32_t *)(uintptr_t)c->x[2] = free_n;
    c->x[0] = 0;
}

static void dec_get_input_buffer(Cpu *c) {
    Decoder *d = self_state(c);
    int i = (int)c->x[1];
    MBuffer *b = BUF(c->x[2]);
    if (i < 0 || i >= NIN) { c->x[0] = 1; return; }
    memset(b, 0, sizeof *b);
    b->base = (uint64_t)(uintptr_t)d->in_mem[i];
    b->capacity = d->in_cap;
    c->x[0] = 0;
}

// Copy a decoded frame into an output slot; caller holds the lock.
// An output buffer for the next frame: the next free one after the last used, round the ring. The game takes a frame by
// its buffer (GetOutputBuffer: our memory, not a copy) and releases it in the same frame, but the picture is drawn from
// that memory later (the frame's GPU work runs behind). Filled again first (the lowest free one: every 3 to 5 frames),
// the buffer held a frame 3 or 4 ahead by then: a fifth of the title and menu movies' frames shown out of order, a
// flicker (issue #33); round the ring, a buffer is used again 6 frames on. LARECOMP_MOVIE_SLOTS=lowest: the old way.
static bool emit_frame(Decoder *d, AVFrame *f, int64_t time, uint32_t flags) {
    static int lowest = -1;
    if (lowest < 0) lowest = getenv("LARECOMP_MOVIE_SLOTS") && !strcmp(getenv("LARECOMP_MOVIE_SLOTS"), "lowest");
    int slot = -1;
    for (int k = 0; k < NOUT; k++) {
        int i = lowest ? k : (d->next_out + k) % NOUT;
        if (!d->out_busy[i]) { slot = i; break; }
    }
    if (slot < 0) return false;
    d->next_out = (slot + 1) % NOUT;
    uint8_t *o = d->out_mem[slot];
    uint32_t size = 0;
    if (flags & MOVIE_EOS) {
        size = 0;
    } else if (d->video) {
        int h = d->height, w = d->width, uv_off = d->stride * ((h + 15) & ~15);
        for (int y = 0; y < h; y++) memcpy(o + y * d->stride, f->data[0] + y * f->linesize[0], w);
        for (int y = 0; y < h / 2; y++) {  // interleave U and V into NV12
            uint8_t *uv = o + uv_off + y * d->stride;
            const uint8_t *u = f->data[1] + y * f->linesize[1], *v = f->data[2] + y * f->linesize[2];
            for (int x = 0; x < w / 2; x++) { uv[2 * x] = u[x]; uv[2 * x + 1] = v[x]; }
        }
        size = (uint32_t)(uv_off + d->stride * (h / 2));
    } else {
        // planar float -> interleaved s16
        int ch = f->ch_layout.nb_channels, n = f->nb_samples;
        int16_t *out = (int16_t *)o;
        if ((uint32_t)(n * ch * 2) > d->out_cap) n = (int)(d->out_cap / (ch * 2));
        // FFmpeg reorders Vorbis 5.1 to FL FR FC LFE BL BR; the game expects Vorbis order (FL FC FR BL BR LFE)
        // and reorders itself.
        static const int vorbis51[6] = {0, 2, 1, 4, 5, 3};
        bool native = ch == 6 && d->ctx->codec_id == AV_CODEC_ID_VORBIS;
        for (int i = 0; i < n; i++)
            for (int k = 0; k < ch; k++) {
                int src = native ? vorbis51[k] : k;
                float s = f->format == AV_SAMPLE_FMT_FLTP ? ((const float *)f->data[src])[i] : 0.0f;
                if (s > 1.0f) s = 1.0f;
                if (s < -1.0f) s = -1.0f;
                out[i * ch + k] = (int16_t)(s * 32767.0f);
            }
        size = (uint32_t)(n * ch * 2);
    }
    d->out_busy[slot] = true;
    d->out_size[slot] = size;
    d->ready[d->nready++] = (OutReady){slot, time, flags};
    return true;
}

// Emit queued frames (and a pending end-of-stream marker) into free output slots.
static bool flush_pending(Decoder *d) {
    bool any = false;
    while (d->npending && emit_frame(d, d->pending[0], d->pending_time[0], 0)) {
        av_frame_free(&d->pending[0]);
        memmove(d->pending, d->pending + 1, (d->npending - 1) * sizeof d->pending[0]);
        memmove(d->pending_time, d->pending_time + 1, (d->npending - 1) * sizeof d->pending_time[0]);
        d->npending--;
        any = true;
    }
    if (!d->npending && d->eos_pending && emit_frame(d, NULL, d->eos_time, MOVIE_EOS)) {
        d->eos_pending = false;
        any = true;
    }
    return any;
}

// The frames the decoder has finished, into the outputs (or pending, in order). With frame threads a frame can finish
// after its packet's send has returned: dec_acquire_output looks again (lock held). time: a frame without its own.
static bool collect_frames(Decoder *d, int64_t time) {
    bool produced = false;
    while (avcodec_receive_frame(d->ctx, d->frame) == 0) {
        int64_t t = d->frame->pts != AV_NOPTS_VALUE ? d->frame->pts : time;
        // keep order: queue behind anything already pending
        if (d->npending || !emit_frame(d, d->frame, t, 0)) {
            if (d->npending < NPENDING) {
                d->pending[d->npending] = av_frame_clone(d->frame);
                d->pending_time[d->npending++] = t;
            } else {
                LOG("[movie] output queue full, dropping frame\n");
            }
        }
        n_frames++;
        produced = true;
    }
    return produced;
}

static void dec_send_input(Cpu *c) {
    Decoder *d = self_state(c);
    n_send++;
    uint64_t send_t0 = plat_now_ns();
    int idx = (int)c->x[1], off = (int)c->x[2], size = (int)c->x[3];
    int64_t time = (int64_t)c->x[4];
    uint32_t flags = (uint32_t)c->x[5];
    pthread_mutex_lock(&d->lock);
    if (size > 0 && idx >= 0 && idx < NIN) {
        av_packet_unref(d->pkt);
        d->pkt->data = d->in_mem[idx] + off;
        d->pkt->size = size;
        d->pkt->pts = time;
        avcodec_send_packet(d->ctx, d->pkt);
    }
    if (flags & MOVIE_EOS) avcodec_send_packet(d->ctx, NULL);
    bool produced = collect_frames(d, time);
    if (size > 0 && !(flags & MOVIE_EOS) && d->eos_input) d->eos_input = d->eos_sent = false;  // (looped, sought)
    if ((flags & MOVIE_EOS) && !d->eos_input) {  // TWEWY sends end of input 4 times; one end of stream, as hardware
        d->eos_pending = true; d->eos_time = time; d->eos_input = true;
    }
    produced |= flush_pending(d);
    if (idx >= 0 && idx < NIN) d->in_busy[idx] = false;
    {   // (debug) LARECOMP_MOVIE_TIMING=<n>: the first n video inputs - decode time, outputs free, queued
        static long left = -2;
        if (left == -2) left = getenv("LARECOMP_MOVIE_TIMING") ? atol(getenv("LARECOMP_MOVIE_TIMING")) : 0;
        static uint64_t last;
        if (d->video && left > 0) {
            left--;
            int free_ = 0;
            for (int i = 0; i < NOUT; i++) free_ += !d->out_busy[i];
            uint64_t now = plat_now_ns();
            extern uint64_t renderer_present_count(void);
            LOG("[movie] send at frame %llu (+%.1f ms): decode %.2f ms, outputs free %d, ready %d, pending %d\n",
                (unsigned long long)renderer_present_count(), last ? (now - last) / 1e6 : 0.0, (now - send_t0) / 1e6, free_,
                d->nready, d->npending);
            last = now;
        }
    }
    // the CMoviePlayer feeding a video decoder (video_due): sent from NMovie's video decoder (0x700032fe9c, returning
    // to 0x700032fef0), which CMoviePlayer::PumpExtractor calls with the player in x19 - saved by that function at its
    // sp + 0x38
    if (d->video && !d->player && c->x[30] == MAIN_BASE + 0x32fef0) {
        uint64_t mp = LD64(c->sp + 0x38);
        if (mp >= GUEST_LO && mp < GUEST_HI && !(mp & 7)) d->player = mp;
    }
    pthread_mutex_unlock(&d->lock);
    dec_signal(c, d, 0);
    if (produced) dec_signal(c, d, 1);
    c->x[0] = 0;
}

// A video frame goes to the game when its player's time reaches it (issue #33: the title screen's movie moved 15 times
// a second). CMoviePlayer::ContinuePlaying (0x7000326ac8) adds the frame's dt to its time (+0x58), feeds the decoder
// every sample whose time is due by its read-ahead (+0x48, 0.1 s) - by the sample's presentation time, and the movies
// have B-frames: in decode order each P-frame comes four frames early, so it was fed with the three B-frames before it,
// four packets every fourth frame - then takes every frame the decoder has ready and shows the last. The console's
// decoder takes its time; FFmpeg here had the four ready at once, so three of every four frames weren't seen. Now a
// frame is ready when it's due: the player's time plus half a frame (the game's own presentation epsilon, at most its
// +0x60) - in the player's own timebase, loops and seeks included. The player is known from the send's caller
// (dec_send_input); until then, and while it isn't playing (+0x38 state 3: preloading, loading), as they come.
// LARECOMP_MOVIE_PACING=0: as they come.
// Without a known player (TWEWY's Unity video player) frames came
// out as fast as they decoded: the B-frames' bursts of four, of which the game showed the last (the movies' stutter,
// 2026-11-29). Then the wall clock paces them by their own times: anchored at the first frame, again when the
// times go back (a loop, a seek) or the clock is over a quarter second ahead or behind (a pause, a stall).
static bool video_due_wall(Decoder *d, int64_t t) {
    int64_t now = (int64_t)(plat_now_ns() / 1000);
    if (!d->pace_on || t < d->pace_last - 1000) { d->pace_on = true; d->pace_wall0 = now; d->pace_pts0 = t; }
    int64_t clock = d->pace_pts0 + (now - d->pace_wall0);
    if (t > clock + 250000 || t < clock - 250000) { d->pace_wall0 = now; d->pace_pts0 = t; clock = t; }
    if (t <= clock + g_movie_dt / 2) { d->pace_last = t; return true; }
    return false;
}
static bool video_due(Decoder *d, int64_t t) {
    static int on = -1;
    if (on < 0) on = !(getenv("LARECOMP_MOVIE_PACING") && !atoi(getenv("LARECOMP_MOVIE_PACING")));
    uint64_t p = d->player;
    if (on && !p) return video_due_wall(d, t);
    if (!on || !p || LD32(p + 0x38) != 3) return true;
    int64_t now = (int64_t)LD64(p + 0x58), cap = (int64_t)LD64(p + 0x60), eps = g_movie_dt / 2;
    if (cap > 0 && cap < eps) eps = cap;
    return t <= now + eps;
}

// Once a frame on the game's thread (twewy_input_context): the game's player asks for a frame when the decoder signals
// "output available" - a frame refused for its time (video_due) never came again (the movie stopped, black, at its
// 39th frame). While one is held its event is signalled each frame, so the player asks again.
void movie_frame_tick(Cpu *c) {
    Decoder *ds[MAX_MOVIE_OBJS];
    int n = 0;
    pthread_mutex_lock(&g_movie_lock);
    for (int i = 0; i < MAX_MOVIE_OBJS; i++)
        if (g_movie_objs[1][i]) ds[n++] = g_movie_objs[1][i];
    pthread_mutex_unlock(&g_movie_lock);
    for (int i = 0; i < n; i++) {
        Decoder *d = ds[i];
        pthread_mutex_lock(&d->lock);
        bool held = d->video && d->pace_held && d->nready && !d->stopped;
        pthread_mutex_unlock(&d->lock);
        if (held) dec_signal(c, d, 1);
    }
}

static void dec_acquire_output(Cpu *c) {
    Decoder *d = self_state(c);
    n_acq_out++;
    pthread_mutex_lock(&d->lock);
    if (d->stopped) {  // a stopped decoder hands out nothing more - not even a queued end of stream: TWEWY's Unity
        pthread_mutex_unlock(&d->lock);  // player stops it holding its mutex and waits for the pump thread, which takes
        c->x[0] = 1;                    // that mutex on an end of stream (deadlock after the opening movie)
        return;
    }
    if (d->video && !d->nready && d->ctx && !d->stopped) collect_frames(d, 0);  // (finished since the last send)
    // The last frames before an end of stream are not held for the clock: TWEWY's player clock follows the audio,
    // which ends first, so the clock stopped short of the final frames and the video's end never reached the game
    // (black screen after the opening movie).
    bool eos_queued = d->eos_pending;  // (waiting for a free output slot - held by these frames)
    for (int k = 0; k < d->nready; k++) eos_queued |= (d->ready[k].flags & MOVIE_EOS) != 0;
    if (!d->nready || (d->video && !eos_queued && !video_due(d, d->ready[0].time))) {
        if (d->nready) d->pace_held = true;
        pthread_mutex_unlock(&d->lock);
        // the remaining count too: TWEWY's drain loops (0x70011e0974) go round again on a failed call while the count
        // from their last good one is above 0 - an end of stream "with 3 left" was a busy loop that starved the video
        if (c->x[4]) *(int32_t *)(uintptr_t)c->x[4] = 0;
        c->x[0] = 1;
        return;
    }
    OutReady r = d->ready[0];
    d->pace_held = false;
    memmove(d->ready, d->ready + 1, --d->nready * sizeof *d->ready);
    int remaining = d->nready;
    if (r.flags & MOVIE_EOS) {
        // End of stream once per decoder, as a hardware decoder signals it. The game sending more end-of-input made it
        // queue again: TWEWY's Unity pump thread handled the first (audio done), the main thread then stopped the player
        // holding its mutex and waited for that thread - which took a second end of stream into that same mutex
        // (deadlock after the opening movie).
        LOG("[movie] %s decoder: end of stream %s\n", d->video ? "video" : "audio", d->eos_sent ? "again (held back)" : "handed out");
        if (d->eos_sent) {
            if (r.idx >= 0 && r.idx < NOUT) d->out_busy[r.idx] = false;
            pthread_mutex_unlock(&d->lock);
            if (c->x[4]) *(int32_t *)(uintptr_t)c->x[4] = 0;
            c->x[0] = 1;
            return;
        }
        d->eos_sent = true;
    }
    pthread_mutex_unlock(&d->lock);
    *(int32_t *)(uintptr_t)c->x[1] = r.idx;
    if (c->x[2]) *(int64_t *)(uintptr_t)c->x[2] = r.time;
    {   // (debug) LARECOMP_MOVIE_TIMING: each video frame the game takes, at which presented frame
        static int on = -1;
        if (on < 0) on = getenv("LARECOMP_MOVIE_TIMING") != NULL;
        extern uint64_t renderer_present_count(void);
        if (on && d->video) LOG("[movie] take at frame %llu: video time %.1f ms (buffer %d)\n", (unsigned long long)renderer_present_count(), r.time / 1000.0, r.idx);
    }
    {   // (debug) LARECOMP_MOVIE_PACE_LOG: each second of video frames taken - the gaps between them (a burst: under 5 ms)
        static int on = -1;
        if (on < 0) on = getenv("LARECOMP_MOVIE_PACE_LOG") != NULL;
        static uint64_t last, t0;
        static int n, bursts;
        static double sum, mx;
        if (on && d->video) {
            uint64_t now = plat_now_ns();
            if (last) {
                double g = (now - last) / 1e6;
                sum += g, n++, bursts += g < 5;
                if (g > mx) mx = g;
            }
            if (!t0) t0 = now;
            last = now;
            if (now - t0 > 1000000000ull && n) {
                LOG("[movie] pace: %d frames in %.2f s, gap mean %.1f ms max %.1f ms, bursts %d (player %s)\n", n + 1,
                    (now - t0) / 1e9, sum / n, mx, bursts, d->player ? "known" : "wall clock");
                t0 = now, n = 0, bursts = 0, sum = 0, mx = 0;
            }
        }
    }
    if (c->x[3]) *(uint32_t *)(uintptr_t)c->x[3] = r.flags;
    if (c->x[4]) *(int32_t *)(uintptr_t)c->x[4] = remaining;
    c->x[0] = 0;
}

static void dec_get_output_buffer(Cpu *c) {
    Decoder *d = self_state(c);
    n_get_out++;
    int i = (int)c->x[1];
    MBuffer *b = BUF(c->x[2]);
    if (d->video) {  // (bring-up) what the game hands in
        static int n;
        if (n++ < 4) LOG("[movie] GetOutputBuffer(%d): buffer base %llx capacity %llu size %d offset %d\n", i,
                         (unsigned long long)b->base, (unsigned long long)b->capacity, b->size, b->offset);
    }
    if (i < 0 || i >= NOUT) { c->x[0] = 1; return; }
    if (d->video && b->base && b->capacity == 8) {
        // texture output mode: the buffer points at the game's NVNtexture; write RGBA into it
        NvnTexture *t = *(NvnTexture **)(uintptr_t)b->base;
        int w = d->width, h = d->height;
        if (!d->sws)
            d->sws = sws_getContext(w, h, AV_PIX_FMT_NV12, w, h, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
        if (!d->rgba) d->rgba = malloc((size_t)w * h * 4);
        const uint8_t *src[2] = {d->out_mem[i], d->out_mem[i] + d->stride * ((h + 15) & ~15)};
        int src_stride[2] = {d->stride, d->stride};
        uint8_t *dst[1] = {d->rgba};
        int dst_stride[1] = {w * 4};
        sws_scale(d->sws, src, src_stride, 0, h, dst, dst_stride);
        renderer_upload_rgba(t, d->rgba, (uint32_t)w, (uint32_t)h, (uint32_t)w * 4);
        {   // (debug) LARECOMP_MOVIE_LOG=<from frame>:<count>: the presented frame each video frame is uploaded at
            static long from = -2, left;
            if (from == -2) { const char *e = getenv("LARECOMP_MOVIE_LOG"); if (!e || sscanf(e, "%ld:%ld", &from, &left) != 2) from = -1; }
            extern uint64_t renderer_present_count(void);
            if (from >= 0 && left > 0 && (long)renderer_present_count() >= from) {
                left--;
                LOG("[movie] frame %llu: video frame (buffer %d) to texture %p\n", (unsigned long long)renderer_present_count(), i, (void *)t);
            }
        }
        c->x[0] = 0;
        return;
    }
    // TWEWY (older SDK, output format 4): the game hands in its own buffer and wants the frame written into it -
    // tightly packed NV12 (it asks for width/height only): Y rows of `width`, then the interleaved UV rows
    if (d->video && b->base && d->width > 0 && b->capacity >= (uint64_t)d->width * d->height * 3 / 2) {
        int w = d->width, h = d->height;
        uint8_t *dst = (uint8_t *)(uintptr_t)b->base;
        const uint8_t *y = d->out_mem[i], *uv = d->out_mem[i] + d->stride * ((h + 15) & ~15);
        for (int r = 0; r < h; r++) memcpy(dst + (size_t)r * w, y + (size_t)r * d->stride, w);
        for (int r = 0; r < h / 2; r++) memcpy(dst + (size_t)w * h + (size_t)r * w, uv + (size_t)r * d->stride, w);
        b->offset = 0;
        b->size = (int32_t)((size_t)w * h * 3 / 2);
        c->x[0] = 0;
        return;
    }
    memset(b, 0, sizeof *b);
    b->base = (uint64_t)(uintptr_t)d->out_mem[i];
    b->capacity = d->out_cap;
    b->size = (int32_t)d->out_size[i];
    c->x[0] = 0;
    static int on = -1;
    if (on < 0) on = getenv("LARECOMP_MOVIE_TIMING") != NULL;
    extern uint64_t renderer_present_count(void);
    if (on && d->video) LOG("[movie] get at frame %llu (buffer %d)\n", (unsigned long long)renderer_present_count(), i);
}

static void dec_release_output(Cpu *c) {
    Decoder *d = self_state(c);
    n_rel_out++;
    {
        static int on = -1;
        if (on < 0) on = getenv("LARECOMP_MOVIE_TIMING") != NULL;
        extern uint64_t renderer_present_count(void);
        if (on && d->video) LOG("[movie] release at frame %llu (buffer %d)\n", (unsigned long long)renderer_present_count(), (int)c->x[1]);
    }
    dec_signal(c, d, 0);  // input may be accepted again
    int i = (int)c->x[1];
    pthread_mutex_lock(&d->lock);
    if (i >= 0 && i < NOUT) d->out_busy[i] = false;
    bool produced = flush_pending(d);
    pthread_mutex_unlock(&d->lock);
    if (produced) dec_signal(c, d, 1);
    c->x[0] = 0;
}

static void dec_dtor(Cpu *c) {
    Decoder *d = self_state(c);
    if (!d) { c->x[0] = 0; return; }
    dec_stop(c);
    pthread_mutex_lock(&d->lock);
    if (d->ctx) avcodec_free_context(&d->ctx);
    for (int i = 0; i < NIN; i++) buf_put(d->in_mem[i], d->in_cap), d->in_mem[i] = NULL;
    for (int i = 0; i < NOUT; i++) buf_put(d->out_mem[i], d->out_cap), d->out_mem[i] = NULL;
    for (int i = 0; i < d->npending; i++) av_frame_free(&d->pending[i]);
    d->npending = d->nready = 0;
    av_frame_free(&d->frame);
    av_packet_free(&d->pkt);
    if (d->sws) sws_freeContext(d->sws), d->sws = NULL;
    free(d->rgba), d->rgba = NULL;
    pthread_mutex_unlock(&d->lock);
    movie_track(1, d, false);  // (d itself stays: the game's object may still point at it)
    c->x[0] = 0;
}

// Reboot: close what a movie left open (decoder threads, the file), new vtables in the next boot's HLE heap.
RT_ON_RESET(movie_reset) {
    for (int i = 0; i < MAX_MOVIE_OBJS; i++) {
        Extractor *e = g_movie_objs[0][i];
        if (e && e->fmt) avformat_close_input(&e->fmt);
        Decoder *d = g_movie_objs[1][i];
        if (d && d->ctx) avcodec_free_context(&d->ctx);
        g_movie_objs[0][i] = g_movie_objs[1][i] = NULL;
    }
    g_ex_vt = g_dec_vt = 0;
    g_nbuf_pool = 0;  // (the HLE heap starts over)
}

static void dec_get_counts(Cpu *c) {  // slot 14: (int*, int64*) queried after Configure
    if (c->x[1]) *(int32_t *)(uintptr_t)c->x[1] = 0;
    if (c->x[2]) *(int64_t *)(uintptr_t)c->x[2] = 0;
    c->x[0] = 0;
}

HLE_FUNC("_ZN5movie7DecoderC1ENS_11DecoderTypeENS_19DecoderOutputFormatENS_11DecoderModeEi", movie_decoder_ctor) {
    uint64_t vt = g_dec_vt;
    if (!vt) {
        HostFn f[19] = {dec_dtor, dec_dtor, dec_configure, dec_register_events, dec_get_output_format,
                        dec_start, dec_stop, ok, ok, dec_acquire_input, dec_get_input_buffer, dec_send_input,
                        dec_acquire_output, dec_get_output_buffer, dec_get_counts, dec_release_output, ok,
                        movie_log_slot, dec_get_output_buffer_format};
        vt = g_dec_vt = make_vtable(f, 19, "Decoder");
    }
    uint64_t *self = (uint64_t *)(uintptr_t)c->x[0];
    Decoder *d = calloc(1, sizeof *d);
    movie_track(1, d, true);
    pthread_mutex_init(&d->lock, NULL);
    self[0] = vt;
    self[1] = (uint64_t)(uintptr_t)d;
}
// TWEWY (older SDK): the constructor without the trailing int; the arguments are unused either way
HLE_FUNC("_ZN5movie7DecoderC1ENS_11DecoderTypeENS_19DecoderOutputFormatENS_11DecoderModeE", movie_decoder_ctor3) {
    LOG("[movie] Decoder ctor (3 args): type %llu output format %llu mode %llu\n", (unsigned long long)c->x[1],
        (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    movie_decoder_ctor(c);
}

// ------------------------------------------------------------------ direct calls
// The game calls movie::Extractor / movie::Decoder methods directly (an earlier game went through the vtable the
// constructors above install): each import maps onto the same host implementation, `this` in x0 as for a slot.
// Its movies live inside .pak files, read through the game's movie::ClientStreamReader:
//   slot 2 bool Open(const char *url, void **handle)      slot 3 size_t ReadAt(handle, int64 offset, void *, size_t)
//   slot 4 bool Close(handle)                              slot 5 bool GetSize(handle, int64 *size)
// FFmpeg reads through an AVIOContext whose callbacks call those on the current guest thread.
static uint64_t reader_call(int slot, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    Cpu *c = kernel_current_cpu();
    uint64_t saved[8];
    memcpy(saved, c->x, sizeof saved);
    uint64_t vt = *(uint64_t *)(uintptr_t)a0;
    c->x[0] = a0, c->x[1] = a1, c->x[2] = a2, c->x[3] = a3, c->x[4] = a4;
    guest_call(c, *(uint64_t *)(uintptr_t)(vt + 8 * slot));
    uint64_t r = c->x[0];
    memcpy(c->x, saved, sizeof saved);
    return r;
}

// The game's reader passes the buffer on to file system requests, whose buffer descriptors hold 39 address bits:
// FFmpeg's buffers (host heap, above that) would be cut short. Reads go through a buffer in the HLE heap instead.
#define BOUNCE_SIZE (256u << 10)
static int gs_read(void *opaque, uint8_t *buf, int n) {
    Extractor *e = opaque;
    if (e->pos >= e->size) return AVERROR_EOF;
    if (n > (int)BOUNCE_SIZE) n = (int)BOUNCE_SIZE;
    uint64_t got = reader_call(3, e->reader, e->handle, (uint64_t)e->pos, (uint64_t)(uintptr_t)e->bounce, (uint64_t)n);
    if (!got) return AVERROR_EOF;
    if (got > (uint64_t)n) got = (uint64_t)n;
    memcpy(buf, e->bounce, (size_t)got);
    {   // (debug) LARECOMP_MOVIE_DUMP=1: each source as read, at its offsets -> build/movie_<size>.mp4
        static int on = -1;
        if (on < 0) on = getenv("LARECOMP_MOVIE_DUMP") != NULL;
        if (on) {
            char path[64];
            snprintf(path, sizeof path, "build/movie_%lld.mp4", (long long)e->size);
            FILE *f = fopen(path, "r+b");
            if (!f) f = fopen(path, "w+b");
            if (f) { fseek(f, (long)e->pos, SEEK_SET); fwrite(buf, 1, (size_t)got, f); fclose(f); }
        }
    }
    e->pos += (int64_t)got;
    return (int)got;
}

static int64_t gs_seek(void *opaque, int64_t off, int whence) {
    Extractor *e = opaque;
    if (whence & AVSEEK_SIZE) return e->size;
    whence &= ~AVSEEK_FORCE;
    int64_t to = whence == SEEK_SET ? off : whence == SEEK_CUR ? e->pos + off : whence == SEEK_END ? e->size + off : -1;
    if (to < 0 || to > e->size) return -1;
    return e->pos = to;
}

static void ex_set_reader_source(Cpu *c) {
    Extractor *e = self_state(c);
    uint64_t reader = c->x[1];
    const char *url = c->x[2] ? (const char *)(uintptr_t)c->x[2] : "";
    uint64_t *slots = hle_alloc(16);  // (out parameters in guest-visible memory)
    if (!reader_call(2, reader, (uint64_t)(uintptr_t)url, (uint64_t)(uintptr_t)&slots[0], 0, 0)) {
        LOG("[movie] reader Open(\"%s\") failed\n", url);
        c->x[0] = 1;
        return;
    }
    e->reader = reader, e->handle = slots[0], e->pos = 0;
    if (!e->bounce) e->bounce = buf_get(BOUNCE_SIZE);
    reader_call(5, reader, e->handle, (uint64_t)(uintptr_t)&slots[1], 0, 0);
    e->size = (int64_t)slots[1];
    enum { AVIO_BUF = 64 << 10 };
    e->avio = avio_alloc_context(av_malloc(AVIO_BUF), AVIO_BUF, 0, e, gs_read, NULL, gs_seek);
    e->fmt = avformat_alloc_context();
    e->fmt->pb = e->avio;
    e->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (avformat_open_input(&e->fmt, NULL, NULL, NULL) < 0 || avformat_find_stream_info(e->fmt, NULL) < 0) {
        LOG("[movie] cannot read the game's movie (\"%s\", %lld bytes)\n", url, (long long)e->size);
        c->x[0] = 1;
        return;
    }
    e->pkt = av_packet_alloc();
    e->ntracks = 0;
    for (unsigned i = 0; i < e->fmt->nb_streams && e->ntracks < 16; i++) {
        enum AVMediaType t = e->fmt->streams[i]->codecpar->codec_type;
        if (t == AVMEDIA_TYPE_VIDEO || t == AVMEDIA_TYPE_AUDIO) e->map[e->ntracks++] = (int)i;
    }
    LOG("[movie] source \"%s\": %lld bytes, %s, %d tracks, %.1f s\n", url, (long long)e->size, e->fmt->iformat->name,
        e->ntracks, e->fmt->duration > 0 ? e->fmt->duration / 1e6 : 0.0);
    c->x[0] = 0;
}

static void ex_close_reader(Extractor *e) {
    if (e->fmt) avformat_close_input(&e->fmt);
    if (e->avio) { av_freep(&e->avio->buffer); avio_context_free(&e->avio); }
    if (e->reader && e->handle) reader_call(4, e->reader, e->handle, 0, 0, 0);
    e->reader = e->handle = 0;
    if (e->bounce) buf_put(e->bounce, BOUNCE_SIZE), e->bounce = NULL;
}

EX_LOCKED(ex_set_reader_source)
HLE_FUNC("_ZN5movie9ExtractorC1ENS_13ContainerTypeENS_9CacheSizeE", mpr_extractor_ctor) { movie_extractor_ctor(c); }
HLE_FUNC("_ZN5movie9ExtractorD1Ev", mpr_extractor_dtor) {
    pthread_mutex_lock(&ex_lock);
    Extractor *e = self_state(c);
    if (e) ex_close_reader(e), movie_track(0, e, false);
    pthread_mutex_unlock(&ex_lock);
    c->x[0] = 0;
}
HLE_FUNC("_ZN5movie9Extractor13SetDataSourceEPNS_18ClientStreamReaderEPKc", mpr_ex_set_data_source) { ex_set_reader_source_l(c); }
// TWEWY (older SDK): SetDataSource(const char *path), e.g. "rom:/Data/StreamingAssets/Movie/<movie>.mp4" - the slot-15
// path open (which takes the path in x2, after a DataSource*)
HLE_FUNC("_ZN5movie9Extractor13SetDataSourceEPKc", tw_ex_set_data_source) { c->x[2] = c->x[1]; ex_set_data_source_l(c); }
HLE_FUNC("_ZN5movie9Extractor13GetTrackCountEPi", mpr_ex_get_track_count) { ex_get_track_count_l(c); }
HLE_FUNC("_ZN5movie9Extractor21GetTrackConfigurationEiPNS_9MediaDataE", mpr_ex_get_track_config) { ex_get_track_config_l(c); }
HLE_FUNC("_ZN5movie9Extractor11SelectTrackEi", mpr_ex_select_track) { ex_select_track_l(c); }
// The data is read synchronously, so no sample means the end of the stream: the game waits for status
// MOVIE_STATUS_EOS there (CMoviePlayer: GetSampleTime == 0x2000 ends the movie) and an index past the track count
#define MOVIE_STATUS_EOS 0x2000
HLE_FUNC("_ZN5movie9Extractor29GetTrackIndexForAvailableDataEPm", mpr_ex_get_sample_track) {
    uint64_t out = c->x[1];
    ex_get_sample_track_l(c);
    if (c->x[0]) { *(uint64_t *)(uintptr_t)out = ~0ull; c->x[0] = MOVIE_STATUS_EOS; }
}
HLE_FUNC("_ZN5movie9Extractor4ReadEPNS_6BufferE", mpr_ex_read) {
    ex_read_l(c);
    if (c->x[0]) c->x[0] = MOVIE_STATUS_EOS;
}
HLE_FUNC("_ZN5movie9Extractor7AdvanceEv", mpr_ex_advance) { ex_advance_l(c); }
HLE_FUNC("_ZN5movie9Extractor13GetSampleTimeEPl", mpr_ex_get_sample_time) {
    ex_get_sample_time_l(c);
    if (c->x[0]) c->x[0] = MOVIE_STATUS_EOS;
}
HLE_FUNC("_ZN5movie9Extractor6SeekToEl", mpr_ex_seek) { ex_seek_l(c); }

HLE_FUNC("_ZN5movie7DecoderD1Ev", mpr_decoder_dtor) { dec_dtor(c); }
HLE_FUNC("_ZN5movie7Decoder9ConfigureEPNS_9MediaDataE", mpr_dec_configure) { dec_configure(c); }
HLE_FUNC("_ZN5movie7Decoder20RegisterClientEventsEPNS_13DecoderEventsE", mpr_dec_register_events) { dec_register_events(c); }
HLE_FUNC("_ZN5movie7Decoder15GetOutputFormatEPNS_9MediaDataE", mpr_dec_get_output_format) { dec_get_output_format(c); }
HLE_FUNC("_ZN5movie7Decoder5StartEv", mpr_dec_start) { dec_start(c); }
HLE_FUNC("_ZN5movie7Decoder4StopEv", mpr_dec_stop) { dec_stop(c); }
HLE_FUNC("_ZN5movie7Decoder23AcquireInputBufferIndexEPiS1_", mpr_dec_acquire_input) { dec_acquire_input(c); }
HLE_FUNC("_ZN5movie7Decoder14GetInputBufferEiPNS_6BufferE", mpr_dec_get_input_buffer) { dec_get_input_buffer(c); }
HLE_FUNC("_ZN5movie7Decoder24SendInputBufferForDecodeEiiilj", mpr_dec_send_input) { dec_send_input(c); }
HLE_FUNC("_ZN5movie7Decoder24AcquireOutputBufferIndexEPiPlPjS1_", mpr_dec_acquire_output) { dec_acquire_output(c); }
HLE_FUNC("_ZN5movie7Decoder15GetOutputBufferEiPNS_6BufferEPNS_9MediaDataE", mpr_dec_get_output_buffer) {
    uint64_t fmt = c->x[3];
    Decoder *d = self_state(c);  // (before the call: it returns its result in x0)
    dec_get_output_buffer(c);
    if (fmt && !c->x[0]) dec_output_format(d, md(fmt));
}
HLE_FUNC("_ZN5movie7Decoder24ReleaseOutputBufferIndexEi", mpr_dec_release_output) { dec_release_output(c); }
HLE_FUNC("_ZN5movie7Decoder19GetOutputBufferSizeEPiS1_", mpr_dec_output_buffer_size) {
    Decoder *d = self_state(c);  // (out: size of one output buffer, how many there are)
    if (c->x[1]) *(int32_t *)(uintptr_t)c->x[1] = (int32_t)d->out_cap;
    if (c->x[2]) *(int32_t *)(uintptr_t)c->x[2] = NOUT;
    c->x[0] = 0;
}
HLE_FUNC("_ZN5movie11SetCoreMaskEm", movie_set_core_mask) { c->x[0] = 0; }
