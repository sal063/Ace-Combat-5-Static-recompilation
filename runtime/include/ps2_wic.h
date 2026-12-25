#ifndef PS2_WIC_H
#define PS2_WIC_H
/* An image file as tightly packed RGBA (free it with free), or NULL.  Windows
 * only; used for JPEG. */
unsigned char *ps2_wic_load(const char *path, unsigned *w, unsigned *h);
#endif
