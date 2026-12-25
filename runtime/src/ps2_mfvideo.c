/* Media Foundation video reading.  Kept apart from the runtime's headers, as
 * ps2_wic.c is.  See ps2_mfvideo.h. */
#include "ps2_mfvideo.h"

#include <stdlib.h>

#ifdef _WIN32
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#define MFV_MAX_SIDE 4096u
#define MFV_STREAM   ((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM)

/* The three functions are looked up when a movie first needs them: Windows'
 * "N" editions come without Media Foundation, and the game must start there. */
static __typeof__(&MFStartup) mf_startup;
static __typeof__(&MFCreateMediaType) mf_media_type;
static __typeof__(&MFCreateSourceReaderFromURL) mf_reader;

static int find_mf(void) {
    HMODULE plat = LoadLibraryExW(L"mfplat.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE rw = LoadLibraryExW(L"mfreadwrite.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!plat || !rw) return 0;
    mf_startup = (__typeof__(mf_startup))(void *)GetProcAddress(plat, "MFStartup");
    mf_media_type = (__typeof__(mf_media_type))(void *)GetProcAddress(plat, "MFCreateMediaType");
    mf_reader = (__typeof__(mf_reader))(void *)GetProcAddress(rw, "MFCreateSourceReaderFromURL");
    return mf_startup && mf_media_type && mf_reader;
}

struct ps2_mfv {
    IMFSourceReader *reader;
    unsigned w, h;             /* the picture shown */
    unsigned left, top;        /* its corner in the decoded one */
    unsigned stride, rows;     /* the decoded one */
    int full_range, bt709;
    int begun;
    LONGLONG first;            /* the first picture's time, in 100 ns */
};

/* Reads the decoded format: at the start, and again when the decoder says it
 * changed.  The shown size must not change within a file. */
static int read_format(ps2_mfv *v) {
    IMFMediaType *t = NULL;
    UINT64 size = 0;
    UINT32 n = 0, stride = 0;
    MFVideoArea area;
    int ok = 0;
    if (FAILED(IMFSourceReader_GetCurrentMediaType(v->reader, MFV_STREAM, &t))) return 0;
    if (FAILED(IMFMediaType_GetUINT64(t, &MF_MT_FRAME_SIZE, &size))) goto done;
    unsigned fw = (unsigned)(size >> 32), fh = (unsigned)size;
    unsigned w = fw, h = fh, left = 0, top = 0;
    if (SUCCEEDED(IMFMediaType_GetBlob(t, &MF_MT_MINIMUM_DISPLAY_APERTURE,
                                       (UINT8 *)&area, sizeof area, &n))
        && n == sizeof area && area.Area.cx > 0 && area.Area.cy > 0
        && area.OffsetX.value >= 0 && area.OffsetY.value >= 0
        && (unsigned)area.OffsetX.value + (unsigned)area.Area.cx <= fw
        && (unsigned)area.OffsetY.value + (unsigned)area.Area.cy <= fh) {
        left = (unsigned)area.OffsetX.value & ~1u;
        top = (unsigned)area.OffsetY.value & ~1u;
        w = (unsigned)area.Area.cx;
        h = (unsigned)area.Area.cy;
    }
    if (!w || !h || w > MFV_MAX_SIDE || h > MFV_MAX_SIDE) goto done;
    if (v->w && (v->w != w || v->h != h)) goto done;
    if (FAILED(IMFMediaType_GetUINT32(t, &MF_MT_DEFAULT_STRIDE, &stride))
        || (INT32)stride < (INT32)fw)
        stride = fw;
    v->w = w; v->h = h; v->left = left; v->top = top;
    v->stride = stride; v->rows = fh;
    n = 0;
    v->full_range = SUCCEEDED(IMFMediaType_GetUINT32(t, &MF_MT_VIDEO_NOMINAL_RANGE, &n))
                    && n == MFNominalRange_0_255;
    n = 0;
    if (SUCCEEDED(IMFMediaType_GetUINT32(t, &MF_MT_YUV_MATRIX, &n)) && n)
        v->bt709 = n == MFVideoTransferMatrix_BT709;
    else
        v->bt709 = h >= 720u;
    ok = 1;
done:
    IMFMediaType_Release(t);
    return ok;
}

ps2_mfv *ps2_mfv_open(const char *path) {
    static __thread int started;
    wchar_t wide[2048];
    IMFMediaType *want = NULL;
    ps2_mfv *v;
    if (!started) {
        HRESULT r = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        if (FAILED(r) && r != RPC_E_CHANGED_MODE) return NULL;
        if (!find_mf() || FAILED(mf_startup(MF_VERSION, MFSTARTUP_LITE))) return NULL;
        started = 1;
    }
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 2048)) return NULL;
    v = (ps2_mfv *)calloc(1, sizeof *v);
    if (!v) return NULL;
    if (FAILED(mf_reader(wide, NULL, &v->reader))) {
        v->reader = NULL;
        goto fail;
    }
    IMFSourceReader_SetStreamSelection(v->reader, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(IMFSourceReader_SetStreamSelection(v->reader, MFV_STREAM, TRUE))
        || FAILED(mf_media_type(&want)))
        goto fail;
    IMFMediaType_SetGUID(want, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(want, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
    HRESULT r = IMFSourceReader_SetCurrentMediaType(v->reader, MFV_STREAM, NULL, want);
    IMFMediaType_Release(want);
    if (FAILED(r) || !read_format(v)) goto fail;
    return v;
fail:
    ps2_mfv_close(v);
    return NULL;
}

void ps2_mfv_size(const ps2_mfv *v, unsigned *w, unsigned *h) {
    *w = v->w;
    *h = v->h;
}

static inline unsigned char clip8(int x) {
    return (unsigned char)(x < 0 ? 0 : x > 255 ? 255 : x);
}

static void to_rgba(const ps2_mfv *v, const unsigned char *y0,
                    const unsigned char *c0, long pitch, unsigned char *out) {
    /* 16.16 fixed point: BT.709 or BT.601, video or full range */
    const double kr = v->bt709 ? 0.2126 : 0.299, kb = v->bt709 ? 0.0722 : 0.114;
    const double kg = 1.0 - kr - kb;
    const double ys = v->full_range ? 1.0 : 255.0 / 219.0;
    const double cs = v->full_range ? 1.0 : 255.0 / 224.0;
    const int yo = v->full_range ? 0 : 16;
    const int ky = (int)(ys * 65536.0 + 0.5);
    const int rv = (int)(2.0 * (1.0 - kr) * cs * 65536.0 + 0.5);
    const int bu = (int)(2.0 * (1.0 - kb) * cs * 65536.0 + 0.5);
    const int gu = (int)(2.0 * (1.0 - kb) * kb / kg * cs * 65536.0 + 0.5);
    const int gv = (int)(2.0 * (1.0 - kr) * kr / kg * cs * 65536.0 + 0.5);
    for (unsigned r = 0; r < v->h; r++) {
        const unsigned char *y = y0 + (long)(v->top + r) * pitch + v->left;
        const unsigned char *c = c0 + (long)((v->top + r) / 2u) * pitch + v->left;
        unsigned char *o = out + (size_t)r * v->w * 4u;
        for (unsigned x = 0; x < v->w; x++) {
            int l = ((int)y[x] - yo) * ky + 32768;
            int u = (int)c[x & ~1u] - 128, w = (int)c[x | 1u] - 128;
            o[x * 4u]      = clip8((l + rv * w) >> 16);
            o[x * 4u + 1u] = clip8((l - gu * u - gv * w) >> 16);
            o[x * 4u + 2u] = clip8((l + bu * u) >> 16);
            o[x * 4u + 3u] = 255;
        }
    }
}

static int copy_sample(const ps2_mfv *v, IMFSample *s, unsigned char *rgba) {
    IMFMediaBuffer *b = NULL;
    IMF2DBuffer *b2 = NULL;
    BYTE *p = NULL;
    LONG pitch = 0;
    DWORD len = 0;
    int ok = 0;
    if (FAILED(IMFSample_ConvertToContiguousBuffer(s, &b))) return 0;
    if (SUCCEEDED(IMFMediaBuffer_QueryInterface(b, &IID_IMF2DBuffer, (void **)&b2))
        && SUCCEEDED(IMF2DBuffer_Lock2D(b2, &p, &pitch))) {
        if (pitch >= (LONG)(v->left + v->w)) {
            to_rgba(v, p, p + (size_t)pitch * v->rows, pitch, rgba);
            ok = 1;
        }
        IMF2DBuffer_Unlock2D(b2);
    } else if (SUCCEEDED(IMFMediaBuffer_Lock(b, &p, NULL, &len))) {
        if (len >= (size_t)v->stride * v->rows * 3u / 2u) {
            to_rgba(v, p, p + (size_t)v->stride * v->rows, (long)v->stride, rgba);
            ok = 1;
        }
        IMFMediaBuffer_Unlock(b);
    }
    if (b2) IMF2DBuffer_Release(b2);
    IMFMediaBuffer_Release(b);
    return ok;
}

int ps2_mfv_next(ps2_mfv *v, unsigned char *rgba, double ms) {
    for (;;) {
        IMFSample *s = NULL;
        DWORD flags = 0;
        LONGLONG time = 0;
        if (FAILED(IMFSourceReader_ReadSample(v->reader, MFV_STREAM, 0, NULL, &flags,
                                              &time, &s))
            || (flags & MF_SOURCE_READERF_ERROR)) {
            if (s) IMFSample_Release(s);
            return -1;
        }
        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && !read_format(v)) {
            if (s) IMFSample_Release(s);
            return -1;
        }
        if (s) {
            if (!v->begun) { v->begun = 1; v->first = time; }
            if ((double)(time - v->first) / 1e4 < ms - 14.0) {
                IMFSample_Release(s);
                continue;
            }
            int ok = !rgba || copy_sample(v, s, rgba);
            IMFSample_Release(s);
            return ok ? 1 : -1;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return 0;
    }
}

void ps2_mfv_close(ps2_mfv *v) {
    if (!v) return;
    if (v->reader) IMFSourceReader_Release(v->reader);
    free(v);
}
#else
ps2_mfv *ps2_mfv_open(const char *path) { (void)path; return NULL; }
void ps2_mfv_size(const ps2_mfv *v, unsigned *w, unsigned *h) { (void)v; *w = *h = 0; }
int  ps2_mfv_next(ps2_mfv *v, unsigned char *rgba, double ms) { (void)v; (void)rgba; (void)ms; return -1; }
void ps2_mfv_close(ps2_mfv *v) { (void)v; }
#endif
