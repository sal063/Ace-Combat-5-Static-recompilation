/* Follows the game's movie player for ps2_movie.c.
 *
 * The game: 002EFBA8(x, request) starts the movie whose index is at request +
 * 0x28 in the table at 004199D0 (40 bytes a movie: +0 archive path, +4 label,
 * +16 offset in the archive).  002F1648(player, ...) draws one picture as
 * 16-pixel-wide strips and sends them with sceDmaSend, from 002F1C74.  The
 * player holds its sceMpeg at +0x18, whose picture count is at +8.
 *
 * Each strip has a TEXFLUSH after its upload; the GS ignores its value, so the
 * movie, picture, and strip number are put there, just before the packet is
 * sent, and reach the renderer with the draw they belong to, however late that
 * is.  The game writes 0 there, so a movie without a replacement has any old
 * mark cleared. */
#include "ps2_movie.h"
#include "ps2_hook.h"

#include <stdlib.h>
#include <string.h>

#define MOVIE_START     0x002EFBA8u
#define MOVIE_DRAW      0x002F1648u
#define DMA_SEND        0x0032DA70u
#define DRAW_SEND_RA    0x002F1C74u
#define MOVIE_TABLE     0x004199D0u
#define MOVIE_ENTRY     40u
#define REQUEST_INDEX   0x28u
#define PLAYER_PICTURE  0x20u
#define GS_TEXFLUSH     0x3Fu

/* The game's offsets of each archive's movies, 32 words each. */
static const struct { const char *path; u32 offsets; } archives[PS2_MOVIE_ARCHIVES] = {
    { "MOVIE.PAC",    0x004198C0u },
    { "MOVIE_NE.PAC", 0x004199C0u },
    { "BRIEF.PAC",    0x00419940u },
};

static u32 playing;              /* tag of the movie's first picture, or 0 */
static u32 player;               /* from 002F1648, for the send that follows */
static u32 pictures;             /* shown since the movie started */
static u32 last_count;

static void guest_string(u32 at, char *out, u32 cap) {
    u32 i = 0;
    if (at && at < PS2_RAM_SIZE - cap)
        for (; i + 1u < cap && (out[i] = (char)ps2_r8(at + i)) != 0; i++) { }
    out[i] = 0;
}

/* The movie behind a table index, or -1. */
static int movie_of(u32 index, char *label, u32 label_cap) {
    char path[64];
    u32 entry = MOVIE_TABLE + index * MOVIE_ENTRY;
    if (index >= 128u) return -1;
    guest_string(ps2_r32(entry), path, sizeof path);
    guest_string(ps2_r32(entry + 4u), label, label_cap);
    for (u32 i = (u32)strlen(label); i && label[i - 1u] == ' '; i--) label[i - 1u] = 0;
    u32 offset = ps2_r32(entry + 16u);
    for (u32 a = 0; a < PS2_MOVIE_ARCHIVES; a++) {
        if (!strstr(path, archives[a].path)) continue;
        for (u32 n = 0; n < 32u; n++)
            if (offset && ps2_r32(archives[a].offsets + 4u * n) == offset)
                return (int)PS2_MOVIE_ID(a, n);
    }
    return -1;
}

/* The pictures of MOVIE 07 and 12 and MOVIE_NE 00 and 02 are marked 29.97 a
 * second on the disc, all others 30. */
static double picture_ms(u32 movie) {
    int ntsc = movie == PS2_MOVIE_ID(0, 7) || movie == PS2_MOVIE_ID(0, 12)
            || movie == PS2_MOVIE_ID(1, 0) || movie == PS2_MOVIE_ID(1, 2);
    return (ntsc ? 1001.0 : 1000.0) / 30.0;
}

static int before_start(ps2_ctx *ctx, void *user) {
    (void)user;
    char label[24], name[16];
    u32 index = ps2_r32(ctx->r[5].uw[0] + REQUEST_INDEX);
    int movie = movie_of(index, label, sizeof label);
    playing = 0;
    player = 0;
    pictures = 0;
    last_count = ~0u;
    if (movie < 0) {
        ps2_log("movie: entry %u starts, not in the archives' tables", index);
        return 0;
    }
    ps2_movie_name((u32)movie, name, sizeof name);
    if (ps2_movie_begin((u32)movie, picture_ms((u32)movie)))
        playing = PS2_MOVIE_TAG(movie, 0, 0);
    ps2_log("movie: %s (%s) starts, %s", name, label,
            playing ? "with a replacement picture" : "the game's own picture");
    return 0;
}

static int before_draw(ps2_ctx *ctx, void *user) {
    (void)user;
    player = ctx->r[4].uw[0];
    return 0;
}

/* Writes the marks into the strips of the chain about to be sent. */
static int before_send(ps2_ctx *ctx, void *user) {
    (void)user;
    if (ctx->r[31].uw[0] != DRAW_SEND_RA || !player) return 0;
    u32 count = ps2_r32(player + PLAYER_PICTURE);
    if (count != last_count)
        pictures += count > last_count ? count - last_count : 1u;
    last_count = count;
    int replace = playing && pictures && pictures <= 0xFFFFu;
    u32 first = playing + pictures - 1u, strip = 0;
    u32 tag = ctx->r[5].uw[0] & 0x1FFFFFFFu;
    for (u32 n = 0; n < 256u && tag && tag < PS2_RAM_SIZE - 0x200u; n++) {
        u32 lo = ps2_r32(tag), qwc = lo & 0xFFFFu, id = (lo >> 28) & 7u;
        if ((id == 1u || id == 7u) && qwc >= 2u) {      /* cnt, end: data follows */
            u32 a = tag + 16u;
            if (ps2_r32(a + 8u) == 0xEu && ps2_r32(a + 24u) == GS_TEXFLUSH
                && (ps2_r32(a + 20u) == 0u || ps2_r32(a + 20u) == PS2_MOVIE_MARK)) {
                ps2_w32(a + 16u, replace && strip < 64u ? first | (strip << 22) : 0u);
                ps2_w32(a + 20u, replace && strip < 64u ? PS2_MOVIE_MARK : 0u);
                strip++;
            }
        }
        if (id == 1u) tag += 16u + qwc * 16u;
        else if (id == 3u || id == 4u) tag += 16u;      /* ref, refs */
        else break;
    }
    if (!replace) return 0;
    ps2_movie_at(first);
    if (getenv("PS2_MOVIE_LOG"))
        ps2_log("movie: picture %u, %u strips", pictures - 1u, strip);
    return 0;
}

void ps2_movie_attach(void) {
    if (ps2_hook_init() != 0
        || ps2_hook_before(MOVIE_START, before_start, NULL, 0, "movie") < 0
        || ps2_hook_before(MOVIE_DRAW, before_draw, NULL, 0, "movie") < 0
        || ps2_hook_before(DMA_SEND, before_send, NULL, 0, "movie") < 0)
        ps2_log("movie: not available (PS2_HOOK_ENTRIES=ON is needed)");
}
