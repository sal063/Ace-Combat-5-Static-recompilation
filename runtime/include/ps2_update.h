/* Asks GitHub whether a newer release of this project exists.  Nothing is
 * downloaded or installed. */
#ifndef PS2_UPDATE_H
#define PS2_UPDATE_H

#ifdef __cplusplus
extern "C" {
#endif

enum { PS2_UPDATE_IDLE, PS2_UPDATE_CHECKING, PS2_UPDATE_CURRENT, PS2_UPDATE_NEWER,
       PS2_UPDATE_FAILED };

void ps2_update_check(void);          /* starts a check on a thread of its own */
int ps2_update_state(void);           /* PS2_UPDATE_* */
const char *ps2_update_latest(void);  /* the newest release's tag, once known */

/* For the check and its test.  Compares up to three numbers of a tag such as
 * "V3.1"; 1 when tag is newer, 0 when not or when it is not a version. */
int ps2_update_is_newer(const char *tag, const char *current);
/* The tag at the end of a ".../releases/tag/<tag>" address; 0 when there is none. */
int ps2_update_tag(const char *address, char *out, unsigned cap);

#ifdef __cplusplus
}
#endif
#endif
