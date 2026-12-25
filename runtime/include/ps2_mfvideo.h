/* Video files through Windows' own decoder (Media Foundation), so no decoder
 * has to be shipped.  One reader belongs to one thread. */
#ifndef PS2_MFVIDEO_H
#define PS2_MFVIDEO_H

typedef struct ps2_mfv ps2_mfv;

/* NULL if the file is missing or cannot be decoded. */
ps2_mfv *ps2_mfv_open(const char *path);
void ps2_mfv_size(const ps2_mfv *v, unsigned *w, unsigned *h);
/* The next picture in display order as RGBA (w * h * 4 bytes, alpha 255), or
 * skipped when rgba is NULL.  Pictures more than 14 ms before `ms`, counted
 * from the first one, are passed over.  1: a picture, 0: the end, -1: an error. */
int  ps2_mfv_next(ps2_mfv *v, unsigned char *rgba, double ms);
void ps2_mfv_close(ps2_mfv *v);

#endif
