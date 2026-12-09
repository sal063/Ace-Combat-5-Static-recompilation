/* JPEG decoding with Windows' own imaging component (WIC), so nothing has to
 * be downloaded.  Kept apart from the runtime's headers: <windows.h> and they
 * do not mix well.  See ps2_wic.h. */
#include "ps2_wic.h"

#include <stdlib.h>

#ifdef _WIN32
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

unsigned char *ps2_wic_load(const char *path, unsigned *w, unsigned *h) {
    static __thread IWICImagingFactory *factory;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *convert = NULL;
    unsigned char *out = NULL;
    wchar_t wide[2048];
    UINT iw = 0, ih = 0;
    if (!factory) {
        HRESULT r = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        if (FAILED(r) && r != RPC_E_CHANGED_MODE) return NULL;
        if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL,
                                    CLSCTX_INPROC_SERVER,
                                    &IID_IWICImagingFactory, (void **)&factory))) {
            factory = NULL;
            return NULL;
        }
    }
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 2048)) return NULL;
    if (FAILED(IWICImagingFactory_CreateDecoderFromFilename(
            factory, wide, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
            &decoder)))
        goto done;
    if (FAILED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame))) goto done;
    if (FAILED(IWICBitmapFrameDecode_GetSize(frame, &iw, &ih)) || !iw || !ih
        || iw > 4096 || ih > 4096)
        goto done;
    if (FAILED(IWICImagingFactory_CreateFormatConverter(factory, &convert))
        || FAILED(IWICFormatConverter_Initialize(
               convert, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppRGBA,
               WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)))
        goto done;
    out = (unsigned char *)malloc((size_t)iw * ih * 4u);
    if (out && FAILED(IWICFormatConverter_CopyPixels(convert, NULL, iw * 4u,
                                                     iw * ih * 4u, out))) {
        free(out);
        out = NULL;
    }
    if (out) {
        *w = iw;
        *h = ih;
    }
done:
    if (convert) IWICFormatConverter_Release(convert);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    return out;
}
#else
unsigned char *ps2_wic_load(const char *path, unsigned *w, unsigned *h) {
    (void)path; (void)w; (void)h;
    return NULL;                    /* PNG replacements still work */
}
#endif
