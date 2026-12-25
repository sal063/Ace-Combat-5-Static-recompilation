/* Update check: version comparison and reading the release's tag. */
#include "ps2_update.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void ps2_log(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void) {
    char t[32];
    CHECK(ps2_update_is_newer("V3.1", "3.0"));
    CHECK(ps2_update_is_newer("V3.10", "3.9"));
    CHECK(ps2_update_is_newer("v3.0.1", "3.0"));
    CHECK(ps2_update_is_newer("V4", "3.9.9"));
    CHECK(!ps2_update_is_newer("V3.0", "3.0"));
    CHECK(!ps2_update_is_newer("v3.0.0", "3.0"));
    CHECK(!ps2_update_is_newer("V2.9", "3.0"));
    CHECK(!ps2_update_is_newer("latest", "3.0"));
    CHECK(!ps2_update_is_newer("", "3.0"));
    CHECK(ps2_update_tag("https://example.com/a/b/releases/tag/v1.2", t, sizeof t)
          && !strcmp(t, "v1.2"));
    CHECK(!ps2_update_tag("https://example.com/a/b/releases", t, sizeof t));
    CHECK(!ps2_update_tag("https://example.com/a/b/releases/tag/", t, sizeof t));
    CHECK(!ps2_update_tag("https://example.com/a/b/releases/tag/v1%n", t, sizeof t));
    CHECK(!ps2_update_tag("https://example.com/releases/tag/0123456789012345678901234567890123456789", t, sizeof t));
    CHECK(ps2_update_state() == PS2_UPDATE_IDLE && !*ps2_update_latest());
    puts(fails ? "update check: FAILED" : "update check: all passed");
    return fails != 0;
}
