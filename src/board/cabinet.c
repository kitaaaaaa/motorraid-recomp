/* Simulated Manx TT Deluxe bike cabinet (Manx TT DX build: M2_MANX + M2_DX).
 *
 * Drive board side, measured from the game (see memory note manx-ffb-protocol):
 *   - one command byte per frame on I/O register 4; the force value is 0xFF minus the byte
 *   - 0x3D (0xC2) boot/attract/race end -> bike centred and locked; 0x3F (0xC0) coin-in and 0x3E (0xC1) game start
 *     -> unlocked (the menus are steered by leaning)
 *   - values 0x10..0x1F: continuous motor level (0x11 + 0..14; 0x10 = airborne, no force)
 *   - values 0x20 and up: one-off kicks, played as pad rumble scaled by the game's own priority
 *   - reply on I/O register 3: 0xCE = ready; 0xCD once the game's centring command (the calibrated centre
 *     byte at 0x5BBA12) has been received -- the Deluxe start-up check in F_5F530
 *
 * Bike side (user's choices): a rigid bike with inertia, rider, weight and a torque-limited motor (cabinet_step);
 * motor stiffness at level 14 is 0.176 / 0.5 / 1.0 of the rider's (light / medium / heavy, which without the
 * weight would hold 85% / 2/3 / 1/2 lean at full stick). Kicks: rumble, strength (priority + 1) / 5, held 150 ms. */
#include <math.h>
#include <stdint.h>
#include <string.h>

static uint8_t last_cmd = 0x3d;
static int locked = 1, level;
static float lean, motor_k14 = 0.5f;   /* medium */
static float rumble_left, rumble_amp;

void cabinet_set_motor(const char *s)
{
    if (!strcmp(s, "light")) motor_k14 = 0.17647f;        /* 1 / (1 + k) = 0.85 */
    else if (!strcmp(s, "medium")) motor_k14 = 0.5f;      /* 2/3 */
    else if (!strcmp(s, "heavy")) motor_k14 = 1.0f;       /* 1/2 */
}

static int kick_priority(int v)   /* priorities the game passes with each kick (measured) */
{
    switch (v) {
    case 0x4f: return 4;                       /* jump landing (also fast slide start) */
    case 0x47: case 0x60: return 3;            /* slide start / end */
    case 0x36: case 0x28: case 0x20: return 2; /* wall hit, onto / off gravel */
    case 0x27: return 1;                       /* hard braking */
    default: return 0;                         /* gear changes, race start pulses */
    }
}

void cabinet_command(uint8_t raw)
{
    last_cmd = raw;
    int v = 0xff - raw;
    if (raw == 0x3d) { locked = 1; level = 0; return; }
    if (raw == 0x3f) { locked = 0; level = 0; return; }   /* 0xC0, coin-in to start: the menus are steered by leaning */
    if (raw == 0x3e) { locked = 0; return; }
    if (v >= 0x10 && v <= 0x1f) { locked = 0; level = v >= 0x11 ? v - 0x11 : 0; return; }
    if (v >= 0x20 && v < 0xc0) {
        float a = (float)(kick_priority(v) + 1) / 5.0f;
        if (rumble_left <= 0 || a >= rumble_amp) rumble_amp = a;
        rumble_left = 0.15f;
    }
}

uint8_t cabinet_reply(uint8_t centre_byte)
{
    return last_cmd == centre_byte ? 0xcd : 0xce;
}

/* stick -1..1 in, simulated lean -1..1 out (1 = full lean, the end stop).
 * Rigid bike on a pivot, user's choices: inertia 1; rider pulls towards stick * full lean like a spring Kr,
 * up to Kr (their full strength); friction c = 2 * sqrt(Kr) (critically damped: the ~0.2 s feel);
 * weight tips it outward with 25% of the rider's strength at full lean (proportional to lean);
 * motor pulls upright with stiffness motor_k14 * level / 14 * Kr, capped at 100% of the rider's strength;
 * hard end stops at full lean. Locked: no rider, motor at full stiffness holds it centred. */
static float vel;
float cabinet_step(float stick, float dt)
{
    const float Kr = 100.0f, C = 20.0f, WEIGHT = 0.25f * Kr, MOTOR_MAX = 1.0f * Kr;
    if (dt > 0.1f) dt = 0.1f;
    if (rumble_left > 0) rumble_left -= dt;
    float km = locked ? Kr : motor_k14 * (float)level / 14.0f * Kr;
    for (float left = dt; left > 0; left -= 0.001f) {
        float h = left < 0.001f ? left : 0.001f;
        float rider = locked ? 0.0f : Kr * (stick - lean);
        if (rider > Kr) rider = Kr;
        if (rider < -Kr) rider = -Kr;
        float motor = -km * lean;
        if (motor > MOTOR_MAX) motor = MOTOR_MAX;
        if (motor < -MOTOR_MAX) motor = -MOTOR_MAX;
        float acc = rider + motor + WEIGHT * lean - C * vel;
        vel += acc * h;
        lean += vel * h;
        if (lean > 1.0f) { lean = 1.0f; if (vel > 0) vel = 0; }
        if (lean < -1.0f) { lean = -1.0f; if (vel < 0) vel = 0; }
    }
    return lean;
}

float cabinet_rumble(void)
{
    return rumble_left > 0 ? rumble_amp : 0.0f;
}
