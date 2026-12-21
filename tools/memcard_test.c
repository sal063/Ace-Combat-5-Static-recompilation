/* Drives ps2_memcard.c the way the game does, for tools/test_memcard.py.
 *
 * Reads one card call per line from stdin, then exits without closing anything,
 * which is what a game closed at that point leaves behind:
 *
 *   info | mkdir PATH | open PATH FLAGS | write FD SIZE BYTE | close FD |
 *   flush FD | delete PATH
 *
 * Every call's result is printed. */
#include "ps2_runtime.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int ps2_memcard_rpc(ps2_ctx *ctx, u32 f, u32 send, int ssize, u32 recv, int rsize);

u8 *ps2_pt[PS2_PT_ENTRIES];
u8 *ps2_ram;
void ps2_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
}
void ps2_mkdir_p(const char *path);
u8   ps2_mmio_r8(u32 a) { (void)a; abort(); }
u16  ps2_mmio_r16(u32 a) { (void)a; abort(); }
u32  ps2_mmio_r32(u32 a) { (void)a; abort(); }
u64  ps2_mmio_r64(u32 a) { (void)a; abort(); }
void ps2_mmio_r128(ps2_reg128 *d, u32 a) { (void)d; (void)a; abort(); }
void ps2_mmio_w8(u32 a, u8 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w16(u32 a, u16 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w32(u32 a, u32 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w64(u32 a, u64 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w128(u32 a, const ps2_reg128 *v) { (void)a; (void)v; abort(); }

#ifdef _WIN32
#include <direct.h>
void ps2_mkdir_p(const char *path) { _mkdir(path); }
#else
#include <sys/stat.h>
void ps2_mkdir_p(const char *path) { mkdir(path, 0777); }
#endif

#define SEND 0x1000u
#define RECV 0x2000u
#define DATA 0x10000u
#define RAM  0x100000u

static int call(u32 f, int ssize) {
    ps2_memcard_rpc(NULL, f, SEND, ssize, RECV, 4);
    return (int)ps2_r32(RECV);
}

static int named(u32 f, const char *path, u32 flags) {
    memset(ps2_ram + SEND, 0, 1044);
    ps2_w32(SEND + 8, flags);
    memcpy(ps2_ram + SEND + 20, path, strlen(path) + 1);
    return call(f, 1044);
}

static int on_handle(u32 f, u32 fd, u32 size) {
    memset(ps2_ram + SEND, 0, 48);
    ps2_w32(SEND, fd);
    ps2_w32(SEND + 12, size);
    ps2_w32(SEND + 24, DATA);
    return call(f, 48);
}

int main(void) {
    char line[512], op[16], path[256];
    ps2_ram = calloc(1, RAM);
    for (u32 a = 0; a < RAM; a += PS2_PAGE_SIZE)
        ps2_pt[a >> PS2_PAGE_BITS] = ps2_ram + a;
    while (fgets(line, sizeof line, stdin)) {
        unsigned a = 0, b = 0, c = 0;
        int rc;
        if (sscanf(line, "%15s", op) != 1) continue;
        if (!strcmp(op, "info")) {
            memset(ps2_ram + SEND, 0, 48);
            ps2_w32(SEND + 28, DATA);
            rc = call(1, 48);
        } else if (!strcmp(op, "mkdir") && sscanf(line, "%*s %255s", path) == 1) {
            rc = named(2, path, 0x40);
        } else if (!strcmp(op, "open") && sscanf(line, "%*s %255s %u", path, &a) == 2) {
            rc = named(2, path, a);
        } else if (!strcmp(op, "delete") && sscanf(line, "%*s %255s", path) == 1) {
            rc = named(15, path, 0);
        } else if (!strcmp(op, "write") && sscanf(line, "%*s %u %u %u", &a, &b, &c) == 3
                   && b <= RAM - DATA) {
            memset(ps2_ram + DATA, (int)c, b);
            rc = on_handle(6, a, b);
        } else if (!strcmp(op, "close") && sscanf(line, "%*s %u", &a) == 1) {
            rc = on_handle(3, a, 0);
        } else if (!strcmp(op, "flush") && sscanf(line, "%*s %u", &a) == 1) {
            rc = on_handle(10, a, 0);
        } else {
            fprintf(stderr, "bad line: %s", line);
            return 2;
        }
        printf("%d\n", rc);
    }
    fflush(stdout);
    _Exit(0);
}
