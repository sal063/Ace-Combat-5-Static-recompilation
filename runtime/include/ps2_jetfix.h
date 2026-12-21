/* Replay headings: the game's two rotation blends, run rounding toward zero
 * as the console does.  On unless PS2_JET_FIX=0. */
#ifndef PS2_JETFIX_H
#define PS2_JETFIX_H

void ps2_jetfix_attach(void);      /* after the image is loaded */

/* Around whatever can run other guest or host code from inside a guest
 * function (preemption): restore this thread's own rounding mode, and set the
 * blend's again afterwards.  Both do nothing outside a blend. */
int  ps2_jetfix_pause(void);
void ps2_jetfix_resume(int paused);

void ps2_jetfix_report(void);      /* the PS2_TRACE_SLERP=1 counts */

#endif
