#ifndef PS2_EMBEDDED_H
#define PS2_EMBEDDED_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

const uint8_t *ps2_embedded_shader(const char *name, size_t *out_size);
const uint8_t *ps2_embedded_image(size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif
