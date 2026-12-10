/* abs_video.c -- the links' videos, inside the game's popup about them.
 *
 * A video comes from YouTube, streamed (abs_yt.c finds its streams,
 * abs_net.c fetches them: 720p H.264 video and AAC audio as two files in
 * 1 MiB ranges, or the 360p file with both), or from the SD card
 * (videos/<topic>.mp4). Nothing waits on the game's thread: a loader thread
 * resolves the video, starts the downloads (a thread each, into memory) and
 * opens FFmpeg on them (tools/ffmpeg: MP4, H.264, AAC), then decodes: one
 * thread for both files, taking sound while it runs low and pictures while
 * there is room for them. Reads wait for the downloads.
 *
 * The pictures stay YUV 4:2:0 (three textures, the overlay's shader makes them
 * RGB: abs_ov_yuv) and follow a clock started with the first; they are drawn
 * in the rectangle the popup leaves for them (abs_ctl.lua reports it), so the
 * video plays inside the game's own popup, its title and X around it. While
 * it loads the popup shows the game's spinner (the states go back to the
 * script). The sound goes through a ring and replaces the game's in its
 * output (abs_audio.c asks abs_video_mix).
 *
 * A pauses, B stops (on the touchscreen: a tap on the picture pauses, the
 * popup's X stops), the left stick (or the D-pad) goes 10 s back or on:
 * the split streams are fetched from wherever the reader is, so a jump ahead
 * fetches that part first; while the download is behind, the clock waits
 * (a spinner over the picture) instead of running on. A time bar shows
 * while paused, waiting or just after a seek. A picture goes up to the GPU
 * once, however many frames show it. The CPU is boosted while a video plays.
 *
 * This file is compiled with -fno-short-enums, as FFmpeg is. MIT.
 */
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "abs.h"
#include "abs_net.h"
#include "dcr_config.h"
#include "util.h"

#if !ABS_VIDEO /* built without FFmpeg: the popups offer no videos */
int abs_video_available(void) { return 0; }
int abs_video_play(const char *path) {
  debugPrintf("[video] %s: this build has no video decoder\n", path);
  return 0;
}
int abs_video_play_youtube(const char *id) { return abs_video_play(id); }
int abs_video_state(void) { return ABS_VS_IDLE; }
int abs_video_active(void) { return 0; }
void abs_video_stop(void) {}
void abs_video_set_rect(float x, float y, float w, float h) { (void)x, (void)y, (void)w, (void)h; }
void abs_video_input(uint64_t down, uint64_t held, float lsx) { (void)down, (void)held, (void)lsx; }
int abs_video_tap(float x, float y) { (void)x, (void)y; return 0; }
void abs_video_draw(void) {}
int abs_video_mix(int16_t *out, int frames, int rate) {
  (void)out, (void)frames, (void)rate;
  return 0;
}
#else

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

void dcr_boost_hold(int on); /* dcr_boost.c */

/* FFmpeg 7.1's h2645_sei.c resets the AOM film grain sets unconditionally,
 * but aom_film_grain.o is only built with HEVC, which this build leaves out;
 * without HEVC nothing ever fills them (their parser sits behind IS_HEVC(),
 * constant false), so there is nothing to reset. */
void ff_aom_uninit_film_grain_params(void *s);
void ff_aom_uninit_film_grain_params(void *s) { (void)s; }

#define NSLOT 6        /* pictures decoded ahead */
#define RING_SECONDS 6 /* sound decoded ahead */
#define RANGE (1 << 20)
#define YT_UA "User-Agent: com.google.android.youtube/20.10.38 (Linux; U; Android 11) gzip\r\n"

/* ------------------------------------------------------------ byte sources */
/* A split YouTube stream (its size known) is fetched in RANGE-sized pieces,
 * the next one always the first missing from where the reader is, so a
 * jump ahead (a seek) fetches that part first; the pieces fill a buffer the
 * size of the file. The 360p file comes in one request, from its start. */
typedef struct {
  FILE *file;               /* a card file, or ... */
  char *url;                /* ... a download into buf */
  int ranged;
  uint8_t *buf;
  int64_t size, have, cap;  /* size -1 until known; have: bytes fetched */
  uint8_t *piece;           /* ranged: which pieces are in */
  int npiece, cur;          /* cur: the piece being fetched (-1: none) */
  int64_t cur_have;         /* its bytes so far */
  volatile int done, failed;
  int refused_from;         /* ranged: YouTube refuses the pieces from this one on (-1: none) */
  volatile int hold, stop;  /* hold: not fetching yet (the 360p file kept ready); stop: no more */
  int64_t pos;
  Mutex lock;
  CondVar cv;
  Thread th;
  int th_on;
} Src;

typedef struct {
  uint8_t *plane[3];
  int stride[3];
  int w, h;                 /* this picture's size (720p, then 360p after a switch) */
  double pts;
  volatile int ready;
} Pic;

static struct {
  Mutex lock;
  volatile int state, stop, eof;
  char want[300];           /* the file path, or the video id */
  int from_yt;
  Thread loader;
  int loader_on;
  Src src[3];               /* [0] video (or both), [1] the sound of a split stream, [2] the
                               360p file kept ready while the split 720p streams play ... */
  int src_kind[3];          /* ... which of YouTube's links each is (KIND_*: for fresh links) */
  int split;                /* the 720p streams play; a seek, or their end (YouTube cuts them
                               off about a minute in), goes over to the 360p file */
  volatile int need_prog;   /* the reader came to the 720p streams' end */
  int alloc_w, alloc_h;     /* the pictures' buffers' size */
  int nsrc;
  AVFormatContext *fmt[3];
  AVIOContext *io[3];
  AVCodecContext *vdec, *adec;
  int vs, as;               /* the streams, in fmt[vfmt] / fmt[afmt] */
  int vfmt, afmt;
  double vtb, atb;
  double duration;          /* seconds (0: not known) */
  int w, h;
  Pic pic[NSLOT];
  int shown, uploaded;      /* the slot on screen; the one in the textures */
  double shown_pts;
  int started;
  u64 t0;
  u64 freeze_at;            /* the clock stopped (paused or waiting): since this tick */
  int paused, stalled;
  /* seeking: asked (input thread), carried out (loader), done (the clock
   * starts again at the first picture from there) */
  volatile int seek_req, seek_pending;
  double seek_to, seek_pts;
  u64 bar_until;            /* the time bar shows until this tick */
  volatile int aeof;
  int16_t *ring;
  size_t ring_cap, ring_r, ring_w;
  int arate;
  double apos;
  volatile int audio_go;
  /* the sound's clock: the time of the ring's first sound since a start or a
   * seek, the samples taken from it since, and when they were last taken
   * (the pictures follow it: they used to follow the console's clock while
   * the sound went its own way, and the two came apart) */
  double a_pts0;
  int64_t a_read;
  int a_valid;
  u64 a_tick;
  u64 av_said;
  float rx, ry, rw, rh;     /* the popup's rectangle (rw <= 0: full screen) */
  int boosted;
  int shown_count, dropped, stalls, seeks;
} V = {.shown = -1, .uploaded = -1, .vs = -1, .as = -1, .seek_pts = -1};

int abs_video_available(void) { return 1; }
int abs_video_state(void) { return V.state; }
int abs_video_active(void) {
  int s = V.state;
  return s >= ABS_VS_CONNECTING && s <= ABS_VS_PAUSED;
}

void abs_video_set_rect(float x, float y, float w, float h) {
  V.rx = x, V.ry = y, V.rw = w, V.rh = h;
}

static void src_signal(Src *s) {
  mutexLock(&s->lock);
  condvarWakeAll(&s->cv);
  mutexUnlock(&s->lock);
}

/* room for n more bytes (the size is known for ranged files) */
static int src_grow(Src *s, int64_t need) {
  if (need <= s->cap)
    return 1;
  int64_t cap = s->cap ? s->cap : (1 << 22);
  while (cap < need)
    cap *= 2;
  mutexLock(&s->lock);
  uint8_t *b = realloc(s->buf, (size_t)cap);
  if (b)
    s->buf = b, s->cap = cap;
  mutexUnlock(&s->lock);
  return b != NULL;
}

/* (lock held) the next piece to fetch: the first missing one from where the
 * reader is, then any before it; -1 when all are in */
static int next_piece(Src *s) {
  const int n = s->refused_from >= 0 ? s->refused_from : s->npiece;
  int from = s->pos < s->size ? (int)(s->pos / RANGE) : 0;
  for (int i = from; i < n; i++)
    if (!s->piece[i])
      return i;
  for (int i = 0; i < from && i < n; i++)
    if (!s->piece[i])
      return i;
  return -1;
}

/* YouTube refuses a stream link now and then (403), or it expires: fresh
 * ones from the player API, the same file (its size), as switch-newpipe does */
enum { KIND_VIDEO, KIND_AUDIO, KIND_PROG };
static Mutex g_refresh_lock;
static int refresh_url(Src *s) {
  if (!V.from_yt)
    return 0;
  mutexLock(&g_refresh_lock);
  AbsYtStreams yt;
  memset(&yt, 0, sizeof yt);
  char err[160];
  int ok = !V.stop && abs_yt_resolve(V.want, &yt, err, sizeof err) == 0;
  if (ok) {
    const int kind = V.src_kind[s == &V.src[0] ? 0 : 1];
    const char *u = kind == KIND_VIDEO ? yt.video_url : kind == KIND_AUDIO ? yt.audio_url : yt.prog_url;
    const int64_t len = kind == KIND_VIDEO ? yt.video_len : kind == KIND_AUDIO ? yt.audio_len : yt.prog_len;
    ok = u && len == s->size;
    char *copy = ok ? strdup(u) : NULL;
    if (copy) {
      free(s->url);
      s->url = copy;
    } else {
      ok = 0;
    }
  }
  abs_yt_free(&yt);
  mutexUnlock(&g_refresh_lock);
  debugPrintf("[video] fresh stream links%s\n", ok ? "" : ": none");
  return ok;
}

static void download_ranged(Src *s, uint8_t *tmp) {
  int tries = 0, refreshed = 0;
  while (!V.stop && !s->stop) {
    mutexLock(&s->lock);
    const int c = next_piece(s);
    s->cur = c, s->cur_have = 0;
    mutexUnlock(&s->lock);
    if (c < 0) {
      s->done = 1;
      break;
    }
    const int64_t start = (int64_t)c * RANGE;
    const int64_t len = (start + RANGE <= s->size ? RANGE : s->size - start);
    char url[8400];
    snprintf(url, sizeof url, "%s&range=%lld-%lld", s->url, (long long)start, (long long)(start + len - 1));
    int status = 0;
    AbsHttp *h = abs_http_open("GET", url, YT_UA, NULL, 0, &status);
    int64_t got = 0;
    if (h && (status == 200 || status == 206)) {
      int r;
      while (!V.stop && !s->stop && got < len && (r = abs_http_read(h, tmp, 65536)) > 0) {
        if (r > len - got)
          r = (int)(len - got);
        memcpy(s->buf + start + got, tmp, (size_t)r);
        mutexLock(&s->lock);
        got += r;
        s->cur_have = got;
        condvarWakeAll(&s->cv);
        mutexUnlock(&s->lock);
      }
    }
    abs_http_close(h);
    if (got == len) {
      mutexLock(&s->lock);
      s->piece[c] = 1;
      s->have += len;
      s->cur = -1;
      condvarWakeAll(&s->cv);
      mutexUnlock(&s->lock);
      tries = 0;
      continue;
    }
    /* broken off: the piece again (what came of it is the same bytes) */
    if (V.stop || s->stop)
      break;
    /* a split 720p stream refused past a piece (YouTube's cut-off about a
     * minute in, after fresh links too): it ends there -- the reader that
     * comes to it goes over to the 360p file */
    if (V.split && s != &V.src[2] && (status == 403 || status == 410) && refreshed >= 1) {
      mutexLock(&s->lock);
      s->refused_from = c;
      s->cur = -1;
      condvarWakeAll(&s->cv);
      mutexUnlock(&s->lock);
      debugPrintf("[video] the %s stream is refused from %lld bytes on (%d%%): its end\n",
                  s == &V.src[0] ? "720p picture" : "sound", (long long)start, (int)(start * 100 / s->size));
      continue;
    }
    if ((status == 403 || status == 410) && refreshed < 4 && refresh_url(s)) {
      refreshed++;
      continue;
    }
    if (++tries >= 4) {
      if (V.split && s != &V.src[2]) {
        /* a 720p stream that will not come: it ends here, and the 360p
         * file goes on from where it stopped */
        mutexLock(&s->lock);
        s->refused_from = c;
        s->cur = -1;
        condvarWakeAll(&s->cv);
        mutexUnlock(&s->lock);
        debugPrintf("[video] download failed at %lld (HTTP %d): the 360p file from there\n",
                    (long long)(start + got), status);
        tries = 0;
        continue;
      }
      debugPrintf("[video] download failed at %lld (HTTP %d)\n", (long long)(start + got), status);
      s->failed = 1;
      break;
    }
    svcSleepThread(300000000ll * tries);
  }
}

static void download_whole(Src *s, uint8_t *tmp) {
  int tries = 0;
  while (!V.stop && !s->done) {
    /* broken off: the rest of it */
    char hdr[256];
    if (s->have > 0)
      snprintf(hdr, sizeof hdr, YT_UA "Range: bytes=%lld-\r\n", (long long)s->have);
    else
      snprintf(hdr, sizeof hdr, YT_UA);
    int status = 0;
    AbsHttp *h = abs_http_open("GET", s->url, hdr, NULL, 0, &status);
    if (h && s->have > 0 && status == 200) {
      /* the server sent the whole file again: it cannot go on from there */
      abs_http_close(h);
      s->failed = 1;
      break;
    }
    if (!h || (status != 200 && status != 206)) {
      abs_http_close(h);
      if (V.stop)
        break;
      if (++tries >= 4) {
        debugPrintf("[video] download failed at %lld (HTTP %d)\n", (long long)s->have, status);
        s->failed = 1;
        break;
      }
      svcSleepThread(300000000ll * tries);
      continue;
    }
    if (s->size < 0 && abs_http_length(h) > 0) {
      s->size = abs_http_length(h);
      src_grow(s, s->size);
    }
    int r = 0;
    while (!V.stop && (r = abs_http_read(h, tmp, 65536)) > 0) {
      if (!src_grow(s, s->have + r)) {
        s->failed = 1;
        break;
      }
      memcpy(s->buf + s->have, tmp, (size_t)r);
      mutexLock(&s->lock);
      s->have += r;
      condvarWakeAll(&s->cv);
      mutexUnlock(&s->lock);
    }
    abs_http_close(h);
    if (s->failed)
      break;
    if (r < 0 && ++tries < 4) /* a broken connection: again from where it stopped */
      continue;
    if (r < 0) {
      s->failed = 1;
      break;
    }
    if (s->size < 0)
      s->size = s->have;
    s->done = 1;
  }
}

static void download(void *arg) {
  Src *s = arg;
  /* (the 360p file kept ready: fetched once the 720p streams play) */
  mutexLock(&s->lock);
  while (s->hold && !V.stop && !s->stop)
    condvarWaitTimeout(&s->cv, &s->lock, 100000000ll);
  mutexUnlock(&s->lock);
  uint8_t *tmp = malloc(65536);
  if (tmp)
    s->ranged ? download_ranged(s, tmp) : download_whole(s, tmp);
  else
    s->failed = 1;
  free(tmp);
  src_signal(s);
}

static int src_start(Src *s, const char *url, int64_t size, int ranged, int hold) {
  memset(s, 0, sizeof *s);
  mutexInit(&s->lock);
  condvarInit(&s->cv);
  s->cur = -1;
  s->refused_from = -1;
  s->hold = hold;
  size_t n = strlen(url) + 1;
  s->url = malloc(n);
  if (!s->url)
    return 0;
  memcpy(s->url, url, n);
  s->size = size > 0 ? size : -1;
  s->ranged = ranged && size > 0;
  if (s->size > 0 && !src_grow(s, s->size))
    return 0;
  if (s->ranged) {
    s->npiece = (int)((s->size + RANGE - 1) / RANGE);
    if (!(s->piece = calloc((size_t)s->npiece, 1)))
      return 0;
  }
  /* a core the game does not use; below the sound mixer */
  if (R_FAILED(threadCreate(&s->th, download, s, NULL, 0x10000, 0x2C, 2)) || R_FAILED(threadStart(&s->th)))
    return 0;
  s->th_on = 1;
  return 1;
}

static void src_free(Src *s) {
  if (s->th_on) {
    src_signal(s);
    threadWaitForExit(&s->th);
    threadClose(&s->th);
  }
  if (s->file)
    fclose(s->file);
  free(s->buf);
  free(s->url);
  free(s->piece);
  memset(s, 0, sizeof *s);
}

/* (lock held) bytes that can be read from p on, up to n */
static int64_t src_avail(const Src *s, int64_t p, int n) {
  if (!s->ranged)
    return s->have - p;
  if (p >= s->size)
    return 0;
  int c = (int)(p / RANGE);
  int64_t end;
  if (s->piece[c]) {
    end = (int64_t)(c + 1) * RANGE;
    while (end < s->size && end - p < n && s->piece[end / RANGE])
      end += RANGE;
  } else if (c == s->cur) {
    end = (int64_t)c * RANGE + s->cur_have;
  } else {
    return 0;
  }
  if (end > s->size)
    end = s->size;
  return end - p;
}

static int io_read(void *opaque, uint8_t *buf, int n) {
  Src *s = opaque;
  if (s->file) {
    size_t got = fread(buf, 1, (size_t)n, s->file);
    return got ? (int)got : AVERROR_EOF;
  }
  mutexLock(&s->lock);
  int64_t left;
  int refused = 0;
  while ((left = src_avail(s, s->pos, n)) <= 0 && !(s->size >= 0 && s->pos >= s->size) &&
         !(s->done && !s->ranged) && !s->failed && !V.stop &&
         !(refused = s->ranged && s->refused_from >= 0 && s->pos / RANGE >= s->refused_from))
    condvarWaitTimeout(&s->cv, &s->lock, 100000000ll);
  if (refused && left <= 0) {
    mutexUnlock(&s->lock);
    V.need_prog = 1; /* (the loader goes over to the 360p file) */
    return AVERROR(EIO);
  }
  int got = 0;
  if (left > 0) {
    got = left < n ? (int)left : n;
    memcpy(buf, s->buf + s->pos, (size_t)got);
    s->pos += got;
  }
  mutexUnlock(&s->lock);
  if (got)
    return got;
  return s->failed ? AVERROR(EIO) : AVERROR_EOF;
}

static int64_t io_seek(void *opaque, int64_t off, int whence) {
  Src *s = opaque;
  if (s->file) {
    if (whence == AVSEEK_SIZE) {
      long here = ftell(s->file);
      fseek(s->file, 0, SEEK_END);
      long size = ftell(s->file);
      fseek(s->file, here, SEEK_SET);
      return size;
    }
    whence &= ~AVSEEK_FORCE;
    if (fseek(s->file, (long)off, whence) != 0)
      return -1;
    return ftell(s->file);
  }
  /* a download: no size (the MP4 reader would look for an index at the end
   * of a fragmented file; the one at its start is enough) */
  if (whence == AVSEEK_SIZE)
    return -1;
  whence &= ~AVSEEK_FORCE;
  mutexLock(&s->lock);
  int64_t p = whence == SEEK_SET ? off : whence == SEEK_CUR ? s->pos + off : (s->size >= 0 ? s->size + off : -1);
  if (p < 0 || (s->size >= 0 && p > s->size)) {
    mutexUnlock(&s->lock);
    return -1;
  }
  s->pos = p;
  condvarWakeAll(&s->cv); /* the downloader picks its next piece from here */
  mutexUnlock(&s->lock);
  return p;
}

/* ------------------------------------------------------------ pictures */
static int free_slot(void) {
  for (int i = 0; i < NSLOT; i++)
    if (!V.pic[i].ready && i != V.shown)
      return i;
  return -1;
}

static void put_picture(const AVFrame *f) {
  if ((f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) || f->width != V.w ||
      f->height != V.h)
    return;
  const int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
  const double pts = ts == AV_NOPTS_VALUE ? 0 : (double)ts * V.vtb;
  if (V.seek_pts >= 0 && pts < V.seek_pts - 0.001)
    return; /* decoded on the way from the keyframe to where the seek went */
  int slot = -1;
  while (!V.stop && !V.seek_req) {
    mutexLock(&V.lock);
    slot = free_slot();
    mutexUnlock(&V.lock);
    if (slot >= 0)
      break;
    svcSleepThread(3000000ll);
  }
  if (slot < 0)
    return;
  Pic *p = &V.pic[slot];
  /* rows packed at the picture's own width: the buffers are sized for the
   * 720p stream, and the 360p file's pictures kept its 1280-wide rows --
   * rows wider than the picture go up to the textures one at a time
   * (abs_overlay.c), 720 calls a picture, each waiting on the GPU: every
   * frame of the game took 185 ms after a switch ("10 fps") */
  for (int i = 0; i < 3; i++) {
    const int pw = i ? (V.w + 1) / 2 : V.w, ph = i ? (V.h + 1) / 2 : V.h;
    p->stride[i] = pw;
    for (int y = 0; y < ph; y++)
      memcpy(p->plane[i] + (size_t)y * pw, f->data[i] + (size_t)y * f->linesize[i], (size_t)pw);
  }
  mutexLock(&V.lock);
  p->w = V.w, p->h = V.h;
  p->pts = pts;
  p->ready = 1;
  mutexUnlock(&V.lock);
}

/* ------------------------------------------------------------ sound */
static size_t ring_used(void) { return V.ring_cap ? (V.ring_w + V.ring_cap - V.ring_r) % V.ring_cap : 0; }

static void put_sound(const AVFrame *f) {
  if (!V.ring || f->nb_samples <= 0)
    return;
  const int ch = f->ch_layout.nb_channels;
  int i = 0;
  if (V.seek_pts >= 0) {
    /* after a seek: from where it went */
    const int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    if (ts != AV_NOPTS_VALUE) {
      const double skip = (V.seek_pts - (double)ts * V.atb) * f->sample_rate;
      if (skip >= f->nb_samples)
        return;
      if (skip > 0)
        i = (int)skip;
    }
  }
  if (!V.a_valid) {
    const int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    mutexLock(&V.lock);
    V.a_pts0 = (ts != AV_NOPTS_VALUE ? (double)ts * V.atb : 0.0) + (double)i / f->sample_rate;
    V.a_read = 0;
    V.a_tick = 0;
    V.a_valid = 1;
    mutexUnlock(&V.lock);
  }
  while (i < f->nb_samples && !V.stop && !V.seek_req) {
    mutexLock(&V.lock);
    size_t space = V.ring_cap - 1 - ring_used();
    mutexUnlock(&V.lock);
    if (!space) {
      svcSleepThread(5000000ll);
      continue;
    }
    /* (the mixer reads up to ring_w only: written first, then published
     * once for the lot) */
    size_t w = V.ring_w;
    for (; i < f->nb_samples && space; i++, space--) {
      int16_t *d = V.ring + w * 2;
      for (int c = 0; c < 2; c++) {
        const int k = c < ch ? c : 0;
        float s;
        switch (f->format) {
        case AV_SAMPLE_FMT_FLTP: s = ((const float *)f->extended_data[k])[i]; break;
        case AV_SAMPLE_FMT_FLT: s = ((const float *)f->extended_data[0])[i * ch + k]; break;
        case AV_SAMPLE_FMT_S16P: s = ((const int16_t *)f->extended_data[k])[i] / 32768.0f; break;
        case AV_SAMPLE_FMT_S16: s = ((const int16_t *)f->extended_data[0])[i * ch + k] / 32768.0f; break;
        case AV_SAMPLE_FMT_S32P: s = ((const int32_t *)f->extended_data[k])[i] / 2147483648.0f; break;
        default: s = 0; break;
        }
        int v = (int)(s * 32767.0f);
        d[c] = (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
      }
      w = (w + 1) % V.ring_cap;
    }
    mutexLock(&V.lock);
    V.ring_w = w;
    mutexUnlock(&V.lock);
  }
}

int abs_video_mix(int16_t *out, int frames, int rate) {
  int s = V.state;
  if (s < ABS_VS_CONNECTING || s > ABS_VS_PAUSED)
    return 0;
  memset(out, 0, (size_t)frames * 4);
  mutexLock(&V.lock);
  if (!V.audio_go || !V.ring || V.arate <= 0 || V.freeze_at) {
    mutexUnlock(&V.lock);
    return 1;
  }
  const double step = (double)V.arate / (double)rate;
  for (int i = 0; i < frames; i++) {
    if (ring_used() < 2)
      break;
    const size_t a = V.ring_r, b = (V.ring_r + 1) % V.ring_cap;
    const double t = V.apos;
    for (int c = 0; c < 2; c++)
      out[i * 2 + c] = (int16_t)(V.ring[a * 2 + c] * (1 - t) + V.ring[b * 2 + c] * t);
    V.apos += step;
    while (V.apos >= 1.0 && ring_used() >= 2) {
      V.apos -= 1.0;
      V.ring_r = (V.ring_r + 1) % V.ring_cap;
      V.a_read++;
    }
  }
  V.a_tick = armGetSystemTick();
  mutexUnlock(&V.lock);
  return 1;
}

static double now_s(void);

/* ------------------------------------------------------------ decoding */
static AVCodecContext *open_decoder(AVStream *st, int video) {
  const AVCodec *c = avcodec_find_decoder(st->codecpar->codec_id);
  AVCodecContext *ctx = c ? avcodec_alloc_context3(c) : NULL;
  if (!ctx || avcodec_parameters_to_context(ctx, st->codecpar) < 0) {
    avcodec_free_context(&ctx);
    return NULL;
  }
  if (video) {
    /* one core: the loop filter is skipped on pictures nothing refers to */
    ctx->flags2 |= AV_CODEC_FLAG2_FAST;
    ctx->skip_loop_filter = AVDISCARD_NONREF;
  }
  if (avcodec_open2(ctx, c, NULL) < 0) {
    avcodec_free_context(&ctx);
    return NULL;
  }
  return ctx;
}

static int open_fmt(int i) {
  unsigned char *buf = av_malloc(65536);
  V.io[i] = buf ? avio_alloc_context(buf, 65536, 0, &V.src[i], io_read, NULL, io_seek) : NULL;
  V.fmt[i] = avformat_alloc_context();
  if (!V.io[i] || !V.fmt[i])
    return 0;
  V.fmt[i]->pb = V.io[i];
  if (avformat_open_input(&V.fmt[i], NULL, NULL, NULL) < 0) {
    V.fmt[i] = NULL; /* freed by avformat_open_input */
    return 0;
  }
  return avformat_find_stream_info(V.fmt[i], NULL) >= 0;
}

/* one packet from fmt i, decoded; 0 at its end */
static int step(int i, AVPacket *pkt, AVFrame *fr) {
  if (av_read_frame(V.fmt[i], pkt) < 0) {
    AVCodecContext *decs[2] = {V.vfmt == i ? V.vdec : NULL, V.afmt == i ? V.adec : NULL};
    for (int k = 0; k < 2; k++) {
      if (!decs[k])
        continue;
      avcodec_send_packet(decs[k], NULL);
      while (!V.stop && avcodec_receive_frame(decs[k], fr) == 0)
        k ? put_sound(fr) : put_picture(fr);
    }
    return 0;
  }
  AVCodecContext *dec = (i == V.vfmt && pkt->stream_index == V.vs) ? V.vdec
                        : (i == V.afmt && pkt->stream_index == V.as) ? V.adec : NULL;
  if (dec && avcodec_send_packet(dec, pkt) >= 0)
    while (!V.stop && avcodec_receive_frame(dec, fr) == 0)
      dec == V.vdec ? put_picture(fr) : put_sound(fr);
  av_packet_unref(pkt);
  return 1;
}

/* One file with both (the 360p file, a file on the card): its sound is
 * decoded as soon as it is read, and its pictures' packets wait in this
 * queue for a free picture -- read in the file's order and decoded only
 * while there was room for pictures, the sound (a little behind them in the
 * file) ran dry, and fell further and further behind the pictures. */
#define VQ_MAX 512
static AVPacket *g_vq[VQ_MAX];
static int g_vq_r, g_vq_n;

static void vq_clear(void) {
  while (g_vq_n > 0) {
    av_packet_free(&g_vq[g_vq_r]);
    g_vq_r = (g_vq_r + 1) % VQ_MAX;
    g_vq_n--;
  }
  g_vq_r = 0;
}

static void decode(AVCodecContext *dec, const AVPacket *pkt, AVFrame *fr) {
  if (dec && avcodec_send_packet(dec, pkt) >= 0)
    while (!V.stop && avcodec_receive_frame(dec, fr) == 0)
      dec == V.vdec ? put_picture(fr) : put_sound(fr);
}

/* (one file) the next step: a waiting picture packet when there is room for
 * a picture; else the next packet read (sound decoded at once, pictures
 * queued) while the sound has room; at the file's end the decoders give out
 * what they hold. *rd_end: the file is read to its end. 0 at the end. */
static int step_one(AVPacket *pkt, AVFrame *fr, int *rd_end) {
  mutexLock(&V.lock);
  const int room = free_slot() >= 0;
  const int sound_room = !V.ring || ring_used() + (size_t)V.arate / 2 < V.ring_cap;
  mutexUnlock(&V.lock);
  if (room && g_vq_n > 0) {
    AVPacket *p = g_vq[g_vq_r];
    g_vq[g_vq_r] = NULL;
    g_vq_r = (g_vq_r + 1) % VQ_MAX;
    g_vq_n--;
    decode(V.vdec, p, fr);
    av_packet_free(&p);
    return 1;
  }
  if (!*rd_end && g_vq_n < VQ_MAX && sound_room) {
    if (av_read_frame(V.fmt[V.vfmt], pkt) < 0) {
      *rd_end = 1;
      if (V.adec)
        decode(V.adec, NULL, fr); /* the sound decoder's last */
      return 1;
    }
    if (pkt->stream_index == V.as && V.adec) {
      decode(V.adec, pkt, fr);
    } else if (pkt->stream_index == V.vs) {
      AVPacket *q = av_packet_alloc();
      if (q) {
        av_packet_move_ref(q, pkt);
        g_vq[(g_vq_r + g_vq_n) % VQ_MAX] = q;
        g_vq_n++;
      }
    }
    av_packet_unref(pkt);
    return 1;
  }
  if (*rd_end && g_vq_n == 0 && room) {
    decode(V.vdec, NULL, fr); /* the picture decoder's last */
    return 0;
  }
  svcSleepThread(3000000ll);
  return 1;
}

/* (loader) a seek asked for: to the keyframe before it, decoding on from
 * there without showing what comes before; the picture on screen stays
 * until the first one from there, and the clock starts again with it */
static void do_seek(void) {
  vq_clear();
  mutexLock(&V.lock);
  const double to = V.seek_to;
  mutexUnlock(&V.lock);
  int ok = av_seek_frame(V.fmt[V.vfmt], V.vs, (int64_t)(to / V.vtb), AVSEEK_FLAG_BACKWARD) >= 0;
  if (ok && V.afmt != V.vfmt && V.adec && V.atb > 0)
    ok = av_seek_frame(V.fmt[V.afmt], V.as, (int64_t)(to / V.atb), AVSEEK_FLAG_BACKWARD) >= 0;
  avcodec_flush_buffers(V.vdec);
  if (V.adec)
    avcodec_flush_buffers(V.adec);
  mutexLock(&V.lock);
  for (int i = 0; i < NSLOT; i++)
    if (i != V.shown)
      V.pic[i].ready = 0;
  V.ring_r = V.ring_w = 0;
  V.apos = 0;
  V.audio_go = 0;
  V.a_valid = 0;
  V.started = 0;
  V.stalled = 0;
  V.eof = 0;
  V.seek_pts = to;
  V.seeks++;
  V.seek_req = V.seek_to != to; /* another push came meanwhile: that one next */
  mutexUnlock(&V.lock);
  debugPrintf("[video] seek to %.1f s%s\n", to, ok ? "" : " (failed: from where it was)");
}

static void set_error(int code, const char *why) {
  debugPrintf("[video] %s\n", why);
  V.state = code;
}

static void close_fmt(int i) {
  if (V.fmt[i])
    avformat_close_input(&V.fmt[i]);
  if (V.io[i]) {
    av_freep(&V.io[i]->buffer);
    avio_context_free(&V.io[i]);
  }
}

/* (loader) from the 720p streams over to the 360p file, at `at` seconds: a
 * seek (the 360p file seeks anywhere; the 720p streams stop about a minute
 * in), or the 720p streams' end. The picture on screen stays until the first
 * one from the 360p file; the clock starts again with it. 0, or -1 when the
 * 360p file cannot be read. */
static int switch_to_prog(double at, const char *why) {
  Src *p = &V.src[2];
  for (int i = 0; i < 2; i++) {
    V.src[i].stop = 1; /* (their buffers go with the rest at the end) */
    src_signal(&V.src[i]);
  }
  mutexLock(&p->lock);
  p->hold = 0;
  condvarWakeAll(&p->cv);
  mutexUnlock(&p->lock);
  avcodec_free_context(&V.vdec);
  avcodec_free_context(&V.adec);
  close_fmt(0);
  close_fmt(1);
  V.split = 0;
  V.need_prog = 0;
  if (!open_fmt(2)) {
    set_error(p->failed ? ABS_VS_ERR_NETWORK : ABS_VS_ERR_DECODE, "the 360p file could not be read");
    return -1;
  }
  V.vfmt = V.afmt = 2;
  V.vs = av_find_best_stream(V.fmt[2], AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
  V.as = av_find_best_stream(V.fmt[2], AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
  V.vdec = V.vs >= 0 ? open_decoder(V.fmt[2]->streams[V.vs], 1) : NULL;
  V.adec = V.as >= 0 ? open_decoder(V.fmt[2]->streams[V.as], 0) : NULL;
  if (!V.vdec || V.vdec->width <= 0 || V.vdec->width > V.alloc_w || V.vdec->height > V.alloc_h) {
    set_error(ABS_VS_ERR_DECODE, "the 360p file's pictures cannot be shown");
    return -1;
  }
  V.vtb = av_q2d(V.fmt[2]->streams[V.vs]->time_base);
  V.atb = V.as >= 0 ? av_q2d(V.fmt[2]->streams[V.as]->time_base) : 0;
  mutexLock(&V.lock);
  V.w = V.vdec->width, V.h = V.vdec->height;
  if (V.adec && V.adec->sample_rate > 0 && V.adec->sample_rate != V.arate) {
    /* a ring for the new rate */
    free(V.ring);
    V.arate = V.adec->sample_rate;
    V.ring_cap = (size_t)(RING_SECONDS * V.arate);
    V.ring = malloc(V.ring_cap * 4);
    V.ring_r = V.ring_w = 0;
  }
  V.seek_to = at;
  V.seek_req = 0;
  mutexUnlock(&V.lock);
  debugPrintf("[video] over to the 360p file at %.1f s (%s): %dx%d\n", at, why, V.w, V.h);
  do_seek();
  return 0;
}

static void loader(void *arg) {
  (void)arg;
  AbsYtStreams yt;
  memset(&yt, 0, sizeof yt);
  char err[256] = "";
  V.state = ABS_VS_CONNECTING;
  if (V.from_yt) {
    if (!abs_net_online()) {
      set_error(ABS_VS_ERR_OFFLINE, "the console is not on the internet");
      return;
    }
    if (abs_yt_resolve(V.want, &yt, err, sizeof err)) {
      char m[600];
      snprintf(m, sizeof m, "%s: %s", V.want, err);
      set_error(ABS_VS_ERR_UNAVAILABLE, m);
      return;
    }
    if (V.stop)
      goto out;
    int ok;
    V.split = 0;
    if (yt.video_url && yt.prog_url && yt.prog_len > 0) {
      /* 720p, from the split streams, and the 360p file kept ready: YouTube
       * (October 2026) serves the split streams only about a minute in, and
       * the 360p file whole -- a seek, or the split streams' end, goes over
       * to it (switch_to_prog); it is fetched once the 720p streams play */
      V.nsrc = 2;
      V.split = 1;
      V.src_kind[0] = KIND_VIDEO, V.src_kind[1] = KIND_AUDIO, V.src_kind[2] = KIND_PROG;
      ok = src_start(&V.src[0], yt.video_url, yt.video_len, 1, 0) &&
           src_start(&V.src[1], yt.audio_url, yt.audio_len, 1, 0) &&
           src_start(&V.src[2], yt.prog_url, yt.prog_len, 1, 1);
      debugPrintf("[video] %s: %dp, %lld + %lld bytes; the 360p file (%lld bytes) for seeks and after the "
                  "first minute\n", V.want, yt.height, (long long)yt.video_len, (long long)yt.audio_len,
                  (long long)yt.prog_len);
    } else if (yt.prog_url && yt.prog_len > 0) {
      /* the 360p file in ranges: served whole; a seek goes straight there */
      V.nsrc = 1;
      V.src_kind[0] = KIND_PROG;
      ok = src_start(&V.src[0], yt.prog_url, yt.prog_len, 1, 0);
      debugPrintf("[video] %s: 360p, %lld bytes\n", V.want, (long long)yt.prog_len);
    } else if (yt.video_url) {
      /* no 360p file: the split streams (as long as YouTube gives them) */
      V.nsrc = 2;
      V.src_kind[0] = KIND_VIDEO, V.src_kind[1] = KIND_AUDIO;
      ok = src_start(&V.src[0], yt.video_url, yt.video_len, 1, 0) &&
           src_start(&V.src[1], yt.audio_url, yt.audio_len, 1, 0);
      debugPrintf("[video] %s: %dp, %lld + %lld bytes\n", V.want, yt.height, (long long)yt.video_len,
                  (long long)yt.audio_len);
    } else {
      /* the 360p file, its size not known: from its start */
      V.nsrc = 1;
      V.src_kind[0] = KIND_PROG;
      ok = src_start(&V.src[0], yt.prog_url, -1, 0, 0);
      debugPrintf("[video] %s: 360p\n", V.want);
    }
    if (!ok) {
      set_error(ABS_VS_ERR_NETWORK, "the download could not start");
      goto out;
    }
  } else {
    V.nsrc = 1;
    memset(&V.src[0], 0, sizeof V.src[0]);
    V.src[0].file = fopen(V.want, "rb");
    if (!V.src[0].file) {
      set_error(ABS_VS_ERR_UNAVAILABLE, "the video file could not be opened");
      goto out;
    }
  }
  V.state = ABS_VS_BUFFERING;
  av_log_set_level(AV_LOG_ERROR);
  for (int i = 0; i < V.nsrc; i++)
    if (!open_fmt(i)) {
      set_error(V.src[i].failed ? ABS_VS_ERR_NETWORK : ABS_VS_ERR_DECODE, "the video could not be read");
      goto out;
    }
  V.vfmt = 0, V.afmt = V.nsrc - 1;
  V.vs = av_find_best_stream(V.fmt[V.vfmt], AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
  V.as = av_find_best_stream(V.fmt[V.afmt], AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
  if (V.vs >= 0)
    V.vdec = open_decoder(V.fmt[V.vfmt]->streams[V.vs], 1);
  if (V.as >= 0)
    V.adec = open_decoder(V.fmt[V.afmt]->streams[V.as], 0);
  if (!V.vdec) {
    set_error(ABS_VS_ERR_DECODE, "no decoder for the video's pictures (H.264 or MPEG-4 needed)");
    goto out;
  }
  V.w = V.vdec->width, V.h = V.vdec->height;
  if (V.w <= 0 || V.h <= 0 || V.w > 1920 || V.h > 1088) {
    set_error(ABS_VS_ERR_DECODE, "the video is too big (1920x1080 at most)");
    goto out;
  }
  V.vtb = av_q2d(V.fmt[V.vfmt]->streams[V.vs]->time_base);
  V.atb = V.as >= 0 ? av_q2d(V.fmt[V.afmt]->streams[V.as]->time_base) : 0;
  {
    AVStream *st = V.fmt[V.vfmt]->streams[V.vs];
    V.duration = V.fmt[V.vfmt]->duration > 0 ? (double)V.fmt[V.vfmt]->duration / AV_TIME_BASE
                 : st->duration > 0            ? (double)st->duration * V.vtb
                                               : 0;
  }
  /* (sized for this first stream: the 360p file a switch goes over to is
   * smaller, and its pictures go in the same buffers) */
  for (int i = 0; i < NSLOT; i++)
    for (int k = 0; k < 3; k++) {
      const int pw = k ? (V.w + 1) / 2 : V.w, ph = k ? (V.h + 1) / 2 : V.h;
      V.pic[i].stride[k] = pw;
      if (!(V.pic[i].plane[k] = memalign(64, (size_t)pw * ph))) {
        set_error(ABS_VS_ERR_DECODE, "no memory for the pictures");
        goto out;
      }
    }
  V.alloc_w = V.w, V.alloc_h = V.h;
  if (V.adec) {
    V.arate = V.adec->sample_rate > 0 ? V.adec->sample_rate : 44100;
    mutexLock(&V.lock);
    V.ring_cap = (size_t)(RING_SECONDS * V.arate);
    V.ring = malloc(V.ring_cap * 4);
    mutexUnlock(&V.lock);
  }
  debugPrintf("[video] %dx%d %s, %s\n", V.w, V.h, avcodec_get_name(V.vdec->codec_id),
              V.adec ? avcodec_get_name(V.adec->codec_id) : "no sound");

  /* decode: sound while it runs low, pictures while there is room; at the
   * end, wait: a seek can still go back */
  {
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    int v_end = 0, a_end = V.afmt == V.vfmt || !V.adec;
    int rd_end = 0;
    V.aeof = a_end;
    while (pkt && fr && !V.stop) {
      if (V.split && (V.seek_req || V.need_prog)) {
        /* the 720p streams: a seek, or their end -- the 360p file from here */
        mutexLock(&V.lock);
        const int seek = V.seek_req;
        const double at = seek ? V.seek_to : V.started ? now_s() : V.shown_pts > 0 ? V.shown_pts : 0;
        mutexUnlock(&V.lock);
        if (switch_to_prog(at, seek ? "a seek" : "YouTube's 720p streams stop here") < 0)
          break;
        v_end = 0, a_end = 1, rd_end = 0;
        V.aeof = a_end;
        continue;
      }
      if (V.seek_req) {
        do_seek();
        v_end = 0, a_end = V.afmt == V.vfmt || !V.adec, rd_end = 0;
        V.aeof = a_end;
        continue;
      }
      if (v_end && a_end) {
        V.eof = 1;
        svcSleepThread(10000000ll);
        continue;
      }
      if (V.afmt == V.vfmt) {
        if (!step_one(pkt, fr, &rd_end))
          v_end = 1;
        continue;
      }
      mutexLock(&V.lock);
      size_t used = ring_used();
      int room = free_slot() >= 0;
      mutexUnlock(&V.lock);
      int sound_low = !a_end && used < (size_t)V.arate * 2;
      if (sound_low || (!room && !a_end && used < V.ring_cap - (size_t)V.arate)) {
        if (!step(V.afmt, pkt, fr))
          a_end = 1, V.aeof = 1;
      } else if (room && !v_end) {
        if (!step(V.vfmt, pkt, fr))
          v_end = 1;
      } else {
        svcSleepThread(3000000ll);
      }
    }
    av_frame_free(&fr);
    av_packet_free(&pkt);
  }
  debugPrintf("[video] decoded%s\n", V.stop ? " (stopped)" : "");
  V.eof = 1;
out:
  abs_yt_free(&yt);
}

static void free_all(void) {
  V.stop = 1;
  abs_net_abort_all(); /* a download or the player API waiting on the network lets go */
  for (int i = 0; i < 3; i++)
    if (V.src[i].th_on)
      src_signal(&V.src[i]);
  if (V.loader_on) {
    threadWaitForExit(&V.loader);
    threadClose(&V.loader);
    V.loader_on = 0;
  }
  for (int i = 0; i < 3; i++)
    src_free(&V.src[i]);
  mutexLock(&V.lock);
  V.audio_go = 0;
  mutexUnlock(&V.lock);
  avcodec_free_context(&V.vdec);
  avcodec_free_context(&V.adec);
  vq_clear();
  for (int i = 0; i < 3; i++)
    close_fmt(i);
  for (int i = 0; i < NSLOT; i++) {
    for (int k = 0; k < 3; k++) {
      free(V.pic[i].plane[k]);
      V.pic[i].plane[k] = NULL;
    }
    V.pic[i].ready = 0;
  }
  mutexLock(&V.lock);
  free(V.ring);
  V.ring = NULL;
  V.ring_cap = 0;
  mutexUnlock(&V.lock);
  V.shown = V.uploaded = -1;
  V.vs = V.as = -1;
  V.nsrc = 0;
  V.split = V.need_prog = 0;
  V.vfmt = V.afmt = 0;
  V.a_valid = 0;
  if (V.boosted) {
    dcr_boost_hold(0);
    V.boosted = 0;
  }
}

static int start(const char *what, int yt) {
  static int inited;
  if (!inited) {
    mutexInit(&V.lock);
    mutexInit(&g_refresh_lock);
    inited = 1;
  }
  free_all();
  V.stop = V.eof = V.aeof = 0;
  V.started = 0;
  V.freeze_at = 0;
  V.paused = V.stalled = 0;
  V.seek_req = V.seek_pending = 0;
  V.seek_pts = -1;
  V.bar_until = 0;
  V.duration = 0;
  V.apos = 0;
  V.ring_r = V.ring_w = 0;
  V.shown_count = V.dropped = V.stalls = V.seeks = 0;
  V.uploaded = -1;
  V.from_yt = yt;
  snprintf(V.want, sizeof V.want, "%s", what);
  V.state = ABS_VS_CONNECTING;
  /* the loader and decoder: core 1 (the game draws on core 0, its sound mixes
   * on 2), at the game's own priority (59, the lowest the NPDM allows: 0x3C
   * is refused as an invalid priority), so it shares a core by time slices
   * and a seek's burst of decoding never takes a frame from the game */
  if (R_FAILED(threadCreate(&V.loader, loader, NULL, NULL, 0x40000, 0x3B, 1)) || R_FAILED(threadStart(&V.loader))) {
    set_error(ABS_VS_ERR_DECODE, "no thread for the video");
    return 0;
  }
  V.loader_on = 1;
  dcr_boost_hold(1);
  V.boosted = 1;
  debugPrintf("[video] %s %s\n", yt ? "streaming" : "playing", what);
  return 1;
}

int abs_video_play(const char *path) { return start(path, 0); }
int abs_video_play_youtube(const char *id) { return start(id, 1); }

/* (any thread) the end is carried out where the pictures are drawn */
static volatile int g_stop_req;
void abs_video_stop(void) { g_stop_req = 1; }

/* The clock: seconds of the video, standing still while it is paused or
 * waits for the download (V.lock held for the changes). */
static void clock_freeze(void) {
  if (!V.freeze_at)
    V.freeze_at = armGetSystemTick();
}

static void clock_thaw(void) {
  if (V.freeze_at && !V.paused && !V.stalled) {
    V.t0 += armGetSystemTick() - V.freeze_at;
    V.freeze_at = 0;
  }
}

static double now_s(void) {
  u64 t = V.freeze_at ? V.freeze_at : armGetSystemTick();
  return (double)armTicksToNs(t - V.t0) / 1e9;
}

/* (V.lock held) The pictures follow the sound as it is heard: the time of
 * the ring's first sound, plus what has been taken from it, plus the time
 * since (a buffer's worth at most), less audout's queue (abs_audio.c: three
 * buffers of 1024 frames at 48 kHz, so what is mixed now is heard 64 ms
 * later). The pictures' clock used to be the console's clock alone: the
 * sound came 64 ms later than mixed, a seek's sound started a little before
 * its first picture, and the two came apart ("audio and video seem
 * desynced"). A little at a time, or at once when far out; a line in the
 * log every 10 s says how far. */
#define AO_LATENCY 0.064
static void follow_sound(void) {
  if (!V.adec || !V.ring || !V.a_valid || !V.a_tick || V.freeze_at || !V.audio_go || V.arate <= 0)
    return;
  if (V.eof && ring_used() < (size_t)(V.arate / 10))
    return; /* (the sound's end: the pictures run out on the clock) */
  const u64 now = armGetSystemTick();
  double since = (double)armTicksToNs(now - V.a_tick) / 1e9;
  if (since > 0.03)
    since = 0.03;
  const double heard = V.a_pts0 + ((double)V.a_read + V.apos) / V.arate + since - AO_LATENCY;
  if (heard < V.a_pts0)
    return; /* the first sound is not heard yet */
  const double err = heard - now_s();
  const double move = fabs(err) > 0.25 ? err : err * 0.08;
  if (move > 0)
    V.t0 -= armNsToTicks((u64)(move * 1e9));
  else
    V.t0 += armNsToTicks((u64)(-move * 1e9));
  if (armTicksToNs(now - V.av_said) > 10000000000ull) {
    V.av_said = now;
    debugPrintf("[video] a/v: the sound %+.0f ms from the pictures (the pictures follow it)\n", err * 1000.0);
  }
}

static void show_bar(void) { V.bar_until = armGetSystemTick() + armNsToTicks(2500000000ull); }

static void set_pause(int on) {
  mutexLock(&V.lock);
  if (on && !V.paused) {
    V.paused = 1;
    clock_freeze();
    V.state = ABS_VS_PAUSED;
  } else if (!on && V.paused) {
    V.paused = 0;
    clock_thaw();
    V.state = ABS_VS_PLAYING;
  }
  mutexUnlock(&V.lock);
  show_bar();
}

/* where the video is: the seek on its way, or the clock */
static double position(void) {
  if (V.seek_pending)
    return V.seek_to;
  return V.started ? now_s() : V.shown_pts;
}

static void seek_by(double delta) {
  if (V.duration <= 0 || !V.vdec)
    return;
  mutexLock(&V.lock);
  double to = position() + delta;
  if (to > V.duration - 1.0)
    to = V.duration - 1.0;
  if (to < 0)
    to = 0;
  V.seek_to = to;
  V.seek_pending = 1;
  V.seek_req = 1;
  mutexUnlock(&V.lock);
  show_bar();
}

void abs_video_input(uint64_t down, uint64_t held, float lsx) {
  const uint64_t k_a = dcr_config()->swap_ab ? HidNpadButton_B : HidNpadButton_A;
  const uint64_t k_b = dcr_config()->swap_ab ? HidNpadButton_A : HidNpadButton_B;
  if (down & (k_b | HidNpadButton_Plus)) {
    g_stop_req = 1;
    return;
  }
  const int s = V.state;
  if (s != ABS_VS_PLAYING && s != ABS_VS_PAUSED)
    return;
  if (down & k_a)
    set_pause(s == ABS_VS_PLAYING);
  /* 10 s back / on: a push of the stick or the D-pad, again while held */
  static int last;
  static u64 next;
  int dir = (held & HidNpadButton_Right) || lsx > 0.6f ? 1 : (held & HidNpadButton_Left) || lsx < -0.6f ? -1 : 0;
  u64 now = armGetSystemTick();
  if (dir && (dir != last || now >= next)) {
    seek_by(10.0 * dir);
    next = now + armNsToTicks(dir != last ? 450000000ull : 220000000ull);
  }
  last = dir;
}

/* The box the video plays in: the popup's, or the whole screen. */
static void video_box(float *x, float *y, float *w, float *h) {
  const int boxed = V.rw > 0 && V.rh > 0;
  *x = boxed ? V.rx : 0, *y = boxed ? V.ry : 0;
  *w = boxed ? V.rw : (float)abs_surface_w(), *h = boxed ? V.rh : (float)abs_surface_h();
}

/* A tap on the picture: pause / play (as A does); 1. Outside the video's
 * box: 0, the game's (abs_input.c passes it on: the popup's X stops the
 * video, as B does, and the rest of the popup takes no notice). */
int abs_video_tap(float x, float y) {
  float bx, by, bw, bh;
  video_box(&bx, &by, &bw, &bh);
  if (x < bx || x >= bx + bw || y < by || y >= by + bh)
    return 0;
  const int s = V.state;
  if (s == ABS_VS_PLAYING || s == ABS_VS_PAUSED) {
    set_pause(s == ABS_VS_PLAYING);
    show_bar();
  }
  return 1;
}

static void finish(int state, const char *why) {
  debugPrintf("[video] ended (%s): %d pictures shown, %d skipped late, %d waits for the download, %d seeks\n", why,
              V.shown_count, V.dropped, V.stalls, V.seeks);
  free_all();
  V.state = state;
}

static void fmt_time(char *out, size_t n, double t) {
  if (t < 0)
    t = 0;
  int s = (int)t;
  snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

/* the time bar along the bottom of the picture, and a spinner while it waits */
static void draw_controls(float bx, float by, float bw, float bh, int waiting, int bar) {
  const float k = (float)abs_surface_h() / 720.0f;
  if (waiting) {
    /* the dots of a spinner, going round */
    const float cx = bx + bw * 0.5f, cy = by + bh * 0.5f, r = 26 * k, d = 7 * k;
    const double t = (double)armTicksToNs(armGetSystemTick()) / 1e9;
    const int head = (int)(t * 10.0) % 8;
    abs_ov_rrect(cx - r - 2 * d, cy - r - 2 * d, 2 * (r + 2 * d), 2 * (r + 2 * d), r + 2 * d, 0x00000080u);
    for (int i = 0; i < 8; i++) {
      const float a = (float)i * 0.785398f;
      const int age = (head - i + 8) % 8;
      const uint32_t alpha = (uint32_t)(255 - age * 28);
      abs_ov_rrect(cx + cosf(a) * r - d * 0.5f, cy + sinf(a) * r - d * 0.5f, d, d, d * 0.5f, 0xffffff00u | alpha);
    }
  }
  if (!bar || V.duration <= 0)
    return;
  const double pos = position();
  const float h = 34 * k, pad = 12 * k, px = 15 * k;
  const float y = by + bh - h;
  abs_ov_rect(bx, y, bw, h, 0x000000a0u);
  char a[16], b[16], line[40];
  fmt_time(a, sizeof a, pos);
  fmt_time(b, sizeof b, V.duration);
  snprintf(line, sizeof line, "%s / %s", a, b);
  const float tw = abs_ov_text_width(px, line);
  abs_ov_text(bx + bw - pad - tw, y + (h - px) * 0.5f - 2 * k, px, 0xffffffffu, line);
  const float lx = bx + pad, lw = bw - 3 * pad - tw, ly = y + h * 0.5f - 2 * k;
  float f = (float)(pos / V.duration);
  if (f < 0)
    f = 0;
  if (f > 1)
    f = 1;
  abs_ov_rrect(lx, ly, lw, 4 * k, 2 * k, 0xffffff50u);
  abs_ov_rrect(lx, ly, lw * f, 4 * k, 2 * k, 0x8fd62effu); /* the game's green */
  abs_ov_rrect(lx + lw * f - 6 * k, ly - 4 * k, 12 * k, 12 * k, 6 * k, 0xffffffffu);
}

/* Inside abs_ov_begin/end, before the present. */
void abs_video_draw(void) {
  if (g_stop_req) {
    g_stop_req = 0;
    if (V.state != ABS_VS_IDLE)
      finish(ABS_VS_IDLE, "stopped");
    return;
  }
  const int s = V.state;
  if (s < ABS_VS_CONNECTING || s > ABS_VS_PAUSED)
    return;
  const float W = (float)abs_surface_w(), H = (float)abs_surface_h(), k = H / 720.0f;
  const int boxed = V.rw > 0 && V.rh > 0;
  if (!boxed)
    abs_ov_rect(0, 0, W, H, 0x000000ffu);
  if (s < ABS_VS_PLAYING && !V.started && V.shown < 0) {
    /* loading: the popup shows the game's spinner; full screen, a line */
    if (!boxed)
      abs_ov_text(W * 0.5f - abs_ov_text_width(24 * k, "Loading the video...") * 0.5f, H * 0.5f - 12 * k, 24 * k,
                  0xffffffc0u, "Loading the video...");
  }
  mutexLock(&V.lock);
  int due = -1;
  if (!V.started && V.vdec) {
    /* the start, or the start again after a seek: with a little sound in hand */
    double first = 1e9;
    int cand = -1;
    for (int i = 0; i < NSLOT; i++)
      if (V.pic[i].ready && i != V.shown && V.pic[i].pts < first)
        first = V.pic[i].pts, cand = i;
    if (cand >= 0 && (!V.ring || ring_used() > (size_t)(V.arate / 4) || V.aeof || V.eof)) {
      V.started = 1;
      V.t0 = armGetSystemTick() - armNsToTicks((u64)(first * 1e9));
      V.freeze_at = 0;
      if (V.paused)
        clock_freeze();
      V.audio_go = 1;
      if (!V.seek_req)
        V.seek_pending = 0;
      if (V.split && V.src[2].hold) {
        /* the 720p streams play: the 360p file comes in behind them */
        V.src[2].hold = 0;
        src_signal(&V.src[2]);
      }
      if (V.state != ABS_VS_PAUSED)
        V.state = ABS_VS_PLAYING;
      due = cand;
    }
  } else if (V.started) {
    follow_sound();
    const double t = now_s();
    for (int i = 0; i < NSLOT; i++)
      if (V.pic[i].ready && V.pic[i].pts <= t && (due < 0 || V.pic[i].pts > V.pic[due].pts))
        due = i;
    /* the download fell behind: the clock waits for it rather than run on
     * without pictures (or sound), and goes on when some are in hand */
    int newer = 0;
    for (int i = 0; i < NSLOT; i++)
      newer += V.pic[i].ready && i != V.shown && V.pic[i].pts > V.shown_pts;
    const size_t low = V.ring ? (size_t)(V.arate / 20) : 0, enough = V.ring ? (size_t)(V.arate / 2) : 0;
    const int sound_out = V.ring && !V.aeof && ring_used() < low;
    if (!V.stalled && !V.eof && ((!newer && t > V.shown_pts + 0.25) || sound_out)) {
      V.stalled = 1;
      V.stalls++;
      clock_freeze();
    } else if (V.stalled && (newer >= 2 || V.eof) && (!V.ring || V.aeof || ring_used() >= enough)) {
      V.stalled = 0;
      clock_thaw();
    }
  }
  if (due >= 0 && due != V.shown) {
    for (int i = 0; i < NSLOT; i++)
      if (V.pic[i].ready && i != due && i != V.shown && V.pic[i].pts < V.pic[due].pts) {
        V.pic[i].ready = 0;
        V.dropped++;
      }
    if (V.shown >= 0)
      V.pic[V.shown].ready = 0;
    V.shown_count++;
    V.shown = due;
    V.shown_pts = V.pic[due].pts;
  }
  int any_left = 0;
  for (int i = 0; i < NSLOT; i++)
    any_left |= V.pic[i].ready && i != V.shown;
  const int eof = V.eof, started = V.started;
  const int waiting = V.stalled || (V.seek_pending && !V.started) || (!V.started && V.shown >= 0);
  mutexUnlock(&V.lock);

  if (V.shown >= 0) {
    float bx = boxed ? V.rx : 0, by = boxed ? V.ry : 0, bw = boxed ? V.rw : W, bh = boxed ? V.rh : H;
    Pic *p = &V.pic[V.shown];
    const int pw = p->w > 0 ? p->w : V.w, ph = p->h > 0 ? p->h : V.h; /* (its own size: 720p or 360p) */
    float dw = bw, dh = bw * (float)ph / (float)pw;
    if (dh > bh)
      dh = bh, dw = bh * (float)pw / (float)ph;
    if (boxed)
      abs_ov_rect(bx, by, bw, bh, 0x000000ffu);
    const uint8_t *planes[3] = {p->plane[0], p->plane[1], p->plane[2]};
    /* a picture goes up to the textures once, however many frames show it */
    abs_ov_yuv(V.uploaded == V.shown ? NULL : planes, p->stride, pw, ph, bx + (bw - dw) * 0.5f,
               by + (bh - dh) * 0.5f, dw, dh);
    V.uploaded = V.shown;
    const int paused = V.state == ABS_VS_PAUSED;
    if (paused && !waiting) {
      /* paused: two bars in the middle, on a dimmed picture */
      float cx = bx + bw * 0.5f, cy = by + bh * 0.5f, u = 14 * k;
      abs_ov_rect(bx, by, bw, bh, 0x00000060u);
      abs_ov_rrect(cx - 2.6f * u, cy - 2.6f * u, 5.2f * u, 5.2f * u, 2.6f * u, 0x000000a0u);
      abs_ov_rrect(cx - 1.3f * u, cy - 1.5f * u, 0.9f * u, 3.0f * u, 0.3f * u, 0xffffffffu);
      abs_ov_rrect(cx + 0.4f * u, cy - 1.5f * u, 0.9f * u, 3.0f * u, 0.3f * u, 0xffffffffu);
    }
    draw_controls(bx, by, bw, bh, waiting, paused || waiting || armGetSystemTick() < V.bar_until);
  }
  if (V.src[V.vfmt].failed || V.src[V.afmt].failed) {
    if (!started || (!any_left && V.shown >= 0)) {
      finish(ABS_VS_ERR_NETWORK, "the download broke off");
      return;
    }
  }
  if (V.state >= 60 && V.state < 70) /* the loader failed */
    return;
  if (eof && !any_left && started && now_s() > V.shown_pts + 0.2 && (!V.ring || ring_used() < 2))
    finish(ABS_VS_ENDED, "the end");
  else if (eof && !started && !any_left)
    finish(V.shown >= 0 ? ABS_VS_ENDED : ABS_VS_ERR_DECODE, V.shown >= 0 ? "the end" : "no pictures in it");
}
#endif /* ABS_VIDEO */
