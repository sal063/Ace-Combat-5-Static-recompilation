/* Replacement pictures for the game's movies.
 *
 * A file movie_replacements/NAME.mp4 or .webm (NAME = movieNN, movie_neNN, or
 * briefNN: the archive on the disc and the movie's number in it, from 00;
 * PS2_MOVIE_DIR moves the folder) is shown instead of that movie's picture.
 * It must hold the same pictures, one for one, or at a higher rate, where the
 * extra ones are passed over.  The sound, the subtitles, skipping, and the
 * timing stay the game's.  Without a file, or well past its end, the game's
 * own picture is drawn.
 *
 * ps2_movie_hook.c follows the game; here a thread decodes ahead of it. */
#include "ps2_movie.h"
#include "ps2_mfvideo.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Decoded pictures: some ahead of the game, and the last few it showed, since
 * the renderer draws a field or two behind. */
static double picture_ms = 1001.0 / 30.0;          /* of the movie wanted */
#define RING  12u
#define BACK  4u

static struct { u8 *px; u32 tag; } ring[RING];     /* tag 0: empty */
static u32 ring_w, ring_h;
static size_t ring_bytes;
static int borrowed = -1;
static u32 last_tag;             /* the file's last picture once it ended, or 0 */

/* The game holds a movie's last picture until its sound ends; so is the file's,
 * this many pictures at most, in case the file is only too short. */
#define HOLD  150u

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static u32 first_done;           /* want_serial whose first picture was tried */
static int first_ok;             /* and it decoded */
static int thread_up;
static u32 want;                 /* frame tag the game is at, 0: no movie */
static u32 want_serial;          /* changes when a movie starts */
static u32 late, shown;          /* for the log */

static const char *movie_dir(void) {
    const char *e = getenv("PS2_MOVIE_DIR");
    return e && *e ? e : "movie_replacements";
}

void ps2_movie_name(u32 movie, char *out, unsigned cap) {
    static const char *const archives[PS2_MOVIE_ARCHIVES] = { "movie", "movie_ne", "brief" };
    u32 a = movie >> 6;
    snprintf(out, cap, "%s%02u", a < PS2_MOVIE_ARCHIVES ? archives[a] : "unknown", movie & 63u);
}

static int movie_path(u32 number, char *out, size_t cap) {
    static const char *const kinds[] = { "mp4", "webm" };
    for (u32 i = 0; i < 2u; i++) {
        char name[16];
        ps2_movie_name(number, name, sizeof name);
        snprintf(out, cap, "%s/%s.%s", movie_dir(), name, kinds[i]);
        FILE *f = fopen(out, "rb");
        if (!f) continue;
        fclose(f);
        return 1;
    }
    return 0;
}

/* A slot for the next picture: empty, or too old to be drawn again. */
static int free_slot_locked(u32 at) {
    for (u32 i = 0; i < RING; i++) {
        if ((int)i == borrowed) continue;
        if (!ring[i].tag) return (int)i;
        if (PS2_MOVIE_PICTURE(ring[i].tag) + BACK < PS2_MOVIE_PICTURE(at)) return (int)i;
    }
    return -1;
}

static int ring_size_locked(u32 w, u32 h) {
    size_t bytes = (size_t)w * h * 4u;
    while (borrowed >= 0) pthread_cond_wait(&wake, &lock);
    for (u32 i = 0; i < RING; i++) ring[i].tag = 0;
    ring_w = w;
    ring_h = h;
    if (bytes == ring_bytes) return 1;
    ring_bytes = 0;
    for (u32 i = 0; i < RING; i++) {
        free(ring[i].px);
        ring[i].px = (u8 *)malloc(bytes);
        if (!ring[i].px) return 0;
    }
    ring_bytes = bytes;
    return 1;
}

static void *movie_main(void *unused) {
    (void)unused;
    ps2_mfv *v = NULL;
    u32 serial = 0, number = 0, next = 0;
    double ms = 0;
    char name[16] = "";
    pthread_mutex_lock(&lock);
    for (;;) {
        if (serial != want_serial) {                    /* another movie */
            char path[1024];
            unsigned w = 0, h = 0;
            serial = want_serial;
            number = PS2_MOVIE_NUMBER(want);
            ms = picture_ms;
            ps2_movie_name(number, name, sizeof name);
            next = 0;
            last_tag = 0;
            pthread_mutex_unlock(&lock);
            ps2_mfv_close(v);
            v = movie_path(number, path, sizeof path) ? ps2_mfv_open(path) : NULL;
            if (v) {
                ps2_mfv_size(v, &w, &h);
                ps2_log("movie: %s from '%s', %ux%u", name, path, w, h);
            } else {
                ps2_log("movie: '%s' cannot be played", path);
            }
            pthread_mutex_lock(&lock);
            if (v && !ring_size_locked(w, h)) {
                ps2_mfv_close(v);
                v = NULL;
            }
            if (!v && serial == want_serial) {
                for (u32 i = 0; i < RING; i++) ring[i].tag = 0;
                first_done = serial;
                first_ok = 0;
                pthread_cond_broadcast(&ready);
            }
            continue;
        }
        u32 at = want;
        int slot = v ? free_slot_locked(at) : -1;
        if (slot < 0) {
            pthread_cond_wait(&wake, &lock);
            continue;
        }
        int skip = next < PS2_MOVIE_PICTURE(at);        /* fell behind */
        ring[slot].tag = 0;
        pthread_mutex_unlock(&lock);
        int got = ps2_mfv_next(v, skip ? NULL : ring[slot].px, next * ms);
        if (got <= 0) {
            ps2_log("movie: %s %s after %u pictures; %u shown, %u of them late", name,
                    got ? "stopped with an error" : "read to its end", next, shown, late);
            ps2_mfv_close(v);
            v = NULL;
        }
        pthread_mutex_lock(&lock);
        if (!got && next) last_tag = PS2_MOVIE_TAG(number, next - 1u, 0);
        if (got > 0 && !skip && serial == want_serial)
            ring[slot].tag = PS2_MOVIE_TAG(number, next, 0);
        if (!next) {
            first_done = serial;
            first_ok = got > 0;
        }
        pthread_cond_broadcast(&ready);
        next++;
    }
    return NULL;
}

const u8 *ps2_movie_borrow(u32 tag, u32 *w, u32 *h, u32 *got) {
    int best = -1;
    tag = PS2_MOVIE_FRAME(tag);
    pthread_mutex_lock(&lock);
    for (u32 i = 0; i < RING; i++) {
        u32 t = ring[i].tag;
        if (!t || PS2_MOVIE_NUMBER(t) != PS2_MOVIE_NUMBER(tag) || t > tag) continue;
        if (best < 0 || t > ring[best].tag) best = (int)i;
    }
    if (best >= 0 && tag - ring[best].tag > (ring[best].tag == last_tag ? HOLD : RING))
        best = -1;
    if (best < 0) {
        pthread_mutex_unlock(&lock);
        return NULL;
    }
    shown++;
    if (ring[best].tag != tag && tag < (last_tag ? last_tag : ~0u)) {
        if (late++ < 8)
            ps2_log("movie: picture %u was not ready, %u shown", PS2_MOVIE_PICTURE(tag),
                    PS2_MOVIE_PICTURE(ring[best].tag));
    }
    borrowed = best;
    *w = ring_w;
    *h = ring_h;
    *got = ring[best].tag;
    const u8 *px = ring[best].px;
    pthread_mutex_unlock(&lock);
    return px;
}

void ps2_movie_return(void) {
    pthread_mutex_lock(&lock);
    borrowed = -1;
    pthread_cond_broadcast(&wake);
    pthread_mutex_unlock(&lock);
}

int ps2_movie_begin(u32 number, double ms) {
    char path[1024];
    if (number >= PS2_MOVIE_ARCHIVES * 64u || !movie_path(number, path, sizeof path)) return 0;
    if (!thread_up) {
        pthread_t th;
        if (pthread_create(&th, NULL, movie_main, NULL)) return 0;
        pthread_detach(th);
        thread_up = 1;
    }
    pthread_mutex_lock(&lock);
    shown = late = 0;
    picture_ms = ms;
    want = PS2_MOVIE_TAG(number, 0, 0);
    want_serial++;
    pthread_cond_broadcast(&wake);
    /* Opening a file takes a fifth of a second the first time.  The game waits
     * for it here, before its movie starts, so no original picture shows first. */
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec++;
    while (first_done != want_serial
           && !pthread_cond_timedwait(&ready, &lock, &until)) { }
    int ok = first_done != want_serial || first_ok;
    pthread_mutex_unlock(&lock);
    return ok;
}

void ps2_movie_at(u32 tag) {
    pthread_mutex_lock(&lock);
    if (want != tag) {
        want = tag;
        pthread_cond_broadcast(&wake);
    }
    pthread_mutex_unlock(&lock);
}
