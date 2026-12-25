/* Post-stall manoeuvres (cobra, kulbit).  Off by default.
 *
 * Credit: the behaviour and the parameter set follow the PC mod "ACZ Enhanced
 * Gunplay" (maneuvers.dll / maneuvers.ini) by Volcano Water, Gamingroach, and
 * SuperOstrich.  All credit to them; this is a separate implementation. */
#ifndef PS2_PSM_H
#define PS2_PSM_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float max_speed_kmh;     /* only below this speed can a manoeuvre start */
    float pitch_boost;       /* multiplies the base pitch rate */
    float base_pitch_deg_s;  /* an aircraft's stock pitch rate */
    float speed_drain;       /* fraction of speed lost per second */
    float speed_floor;       /* never drained below this fraction of the entry speed */
    float cobra_angle_deg;
    float kulbit_angle_deg;
    float max_time_s;        /* a manoeuvre is cut off after this long */
    float cooldown_s;        /* before the next manoeuvre */
    float pitch_threshold;   /* stick pull-up (0..1) that starts it */
} psm_params;

enum { PSM_IDLE, PSM_ACTIVE, PSM_RECOVER, PSM_COOLDOWN };
enum { PSM_COBRA = 0, PSM_KULBIT = 1 };

typedef struct {
    int phase, kind;
    int latch;               /* the press that started it is still held */
    int released;            /* let go since the start: a cobra, not a kulbit */
    float t;                 /* seconds in this phase */
    float total;             /* seconds since the start */
    float angle;             /* degrees the manoeuvre has added to the pitch */
    float entry_speed;
} psm_state;

typedef struct {
    int combo;               /* L1 and R1 both held */
    float pull;              /* stick pull-up, 0..1 */
    float speed_kmh;
    float dt;                /* seconds */
} psm_in;

typedef struct {
    int   active;            /* the manoeuvre owns the pitch this step */
    float speed_scale;       /* multiply the aircraft's speed by this */
} psm_out;

void psm_default_params(psm_params *p);
void psm_reset(psm_state *s);
void psm_step(const psm_params *p, psm_state *s, const psm_in *in, psm_out *out);

/* The runtime hook (ps2_psm_hook.c). */
void ps2_psm_attach(void);
int  ps2_psm_available(void);
unsigned ps2_psm_flight(void); /* the flight in progress, 0 when not flying */

#ifdef __cplusplus
}
#endif

#endif
