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
 * The drive board's own program is not dumped (MAME's set has none), so what each level does is the user's choice:
 * level 0 gives a floor of centring and it rises linearly to the motor's torque cap at level 14 (cap x (level+1)/15).
 *
 * Bike side: the cabinet's real parts (Manx TT DX owner's manual, parts lists 91-95: 500 W servo, 20-tooth pinion on a
 * rack, ROSTA rubber spring on the centring shaft; the user's photo of the spring: ROSTA DR 27x60) and the rider's
 * body moving the way the game's own cabinet poses move it:
 *   - motor -> ROSTA 27x60 spring -> bike (the user's layout: the spring sits between the drive and the bike frame and
 *     turns with the drive shaft). The servo holds its side centred; the spring's twist is the bike's lean, so the bike
 *     meets the spring's torque (ROSTA's table, below) until that reaches the motor's cap, then the cap: past it the
 *     drive itself is pushed round. Cap: the user's menu range, 8-25 N.m at the drive shaft.
 *   - the rider's weight: measured from the game's 32 recorded cabinet tilt frames (the 15 rider parts weighted by
 *     Winter's body-segment masses; the cabinet's size from the Manx TT DX manual's 82 in height). As the bike pivots
 *     about its 45-degree axis and the bars slide the other way, the body's centre of mass drops a little; the outward
 *     torque is mass x g x WEIGHT_LEVER (metres, = -d height / d lean). Its inertia is mass x INERTIA_PER_KG.
 *   - the rider's hang-off: the body moved sideways on the seat by up to 20 cm (user's choice); it turns the bike by
 *     mass x g x HANG_LEVER per metre (the seat's sideways direction tips with the lean, measured from the frames).
 *     Small shifts that balance the bike move at 2 m/s; the share that pushes against the motor and spring grows at
 *     0.2 m/s, the full 20 cm in 1 s (user's choices), so a long push beats the motor. The rider aims for
 *     stick x full lean with the old model's 0.2 s critically damped feel (natural frequency 10 /s).
 *   - optional gyroscopic mode (user's choice: both effects): wheel spin from the game's speed (player bike + 0x1C,
 *     metres a second: the game shows it x 3.6 as km/h), rear radius 0.3109 m (the game's drive force code), front
 *     0.28835 m (the widest diameter across its wheel model's vertices, 6.0544 units, against the rear's 6.5278), inertia front 0.5, rear 0.7 kg.m^2 (published, DESIGN 2002
 *     motorcycle paper): steady-turn righting (I/r summed) x g x tan(lean) and lean-rate damping (I/r summed) x speed, the damping at half
 *     strength while the bike stands back up (user's choice: at full strength it held the bike down between corners);
 *     then both halved (user's choice).
 *   - hard end stops at full lean, 22.9 degrees (the rear guide's safety rubbers). The bike frame is taken as balanced
 *     on its pivot (user's choice: its own weight isn't in the manuals).
 * Kicks: rumble, strength (priority + 1) / 5, held 150 ms. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint8_t last_cmd = 0x3d;
static int locked = 1, level, airborne;
static float rumble_left, rumble_amp;
static float motor_nm = 8.0f, rider_kg = 145.0f * 0.45359237f, speed_ms;
static int gyro_on;

/* settings (menus, command line) */
static int motor_given;   /* --motor on the command line: the settings file doesn't override it */
void cabinet_set_motor_nm(float nm) { motor_nm = nm < 8 ? 8 : nm > 25 ? 25 : nm; }
void cabinet_load_motor_nm(float nm) { if (!motor_given) cabinet_set_motor_nm(nm); }
void cabinet_set_rider_kg(float kg) { rider_kg = kg; }
void cabinet_set_gyro(int on) { gyro_on = on != 0; }
void cabinet_set_speed(float ms) { speed_ms = ms > 0 ? ms : 0; }
float cabinet_motor_nm(void) { return motor_nm; }
float cabinet_rider_kg(void) { return rider_kg; }
int cabinet_gyro(void) { return gyro_on; }
void cabinet_set_motor(const char *s) { cabinet_set_motor_nm((float)atof(s)); motor_given = 1; }   /* --motor N (N.m) */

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
    if (raw == 0x3d) { locked = 1; level = 0; airborne = 0; return; }
    if (raw == 0x3f) { locked = 0; level = 0; airborne = 0; return; }   /* 0xC0, coin-in to start: the menus are steered by leaning */
    if (raw == 0x3e) { locked = 0; airborne = 0; return; }
    if (v >= 0x10 && v <= 0x1f) { locked = 0; airborne = v == 0x10; level = v >= 0x11 ? v - 0x11 : 0; return; }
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

/* measured tables, 1 degree apart from 0 to 23 degrees of lean (the mirrored left / right pair averaged) */
static const float WEIGHT_LEVER[24] = {   /* metres: the body's outward torque / (mass x g) */
    0.00000f, 0.00464f, 0.00927f, 0.01334f, 0.01730f, 0.02081f, 0.02414f, 0.02715f, 0.02996f, 0.03265f, 0.03522f, 0.03763f,
    0.03990f, 0.04208f, 0.04420f, 0.04628f, 0.04835f, 0.05044f, 0.05263f, 0.05492f, 0.05738f, 0.06038f, 0.06413f, 0.07058f };
static const float HANG_LEVER[24] = {     /* the bike's torque / (mass x g) per metre of sideways body shift */
    0.7455f, 0.7430f, 0.7404f, 0.7350f, 0.7290f, 0.7218f, 0.7141f, 0.7054f, 0.6961f, 0.6859f, 0.6750f, 0.6627f,
    0.6495f, 0.6354f, 0.6209f, 0.6052f, 0.5889f, 0.5710f, 0.5532f, 0.5349f, 0.5151f, 0.4934f, 0.4757f, 0.4624f };
static const float INERTIA_PER_KG = 0.065f;   /* m^2: the rider's parts' motion per radian of lean, Winter masses */
/* ROSTA DR 27x60 (ROSTA / Miki Pulley table, Rubmix 10): torque at 0, 5, 10 ... 30 degrees of twist, N.m */
static const float ROSTA_27x60[7] = { 0.0f, 7.0f, 16.0f, 26.3f, 40.3f, 59.3f, 85.5f };
static const float GYRO_I_OVER_R = 0.5f / 0.28835f + 0.7f / 0.3109f;   /* kg.m: front + rear wheel inertia / radius */

static float table(const float *t, int n, float step_deg, float a_rad)
{
    float x = a_rad * 57.29578f / step_deg;
    if (x <= 0) return t[0];
    if (x >= n - 1) return t[n - 1] + (t[n - 1] - t[n - 2]) * (x - (n - 1));
    int i = (int)x; return t[i] + (t[i + 1] - t[i]) * (x - i);
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float toward(float v, float target, float step) { return v + clampf(target - v, -step, step); }

/* stick -1..1 in, simulated lean -1..1 out (1 = full lean, the end stop) */
static float th, om, d_push, d_bal;   /* lean (rad), its rate, the rider's sideways shift: push and balance shares (m) */
float cabinet_step(float stick, float dt)
{
    const float FULL = 22.9f / 57.29578f, G = 9.81f, REACH = 0.20f, WN = 10.0f;
    if (dt > 0.1f) dt = 0.1f;
    if (rumble_left > 0) rumble_left -= dt;
    const float m = rider_kg, I = INERTIA_PER_KG * m;
    const float cap = airborne ? 0.0f : locked ? motor_nm : motor_nm * (float)(level + 1) / 15.0f;
    const float target = locked ? 0.0f : clampf(stick, -1, 1) * FULL;
    for (float left = dt; left > 0; left -= 0.001f) {
        float h = left < 0.001f ? left : 0.001f;
        float a = fabsf(th), s = th >= 0 ? 1.0f : -1.0f;
        float weight = s * m * G * table(WEIGHT_LEVER, 24, 1.0f, a);
        float hang = m * G * table(HANG_LEVER, 24, 1.0f, a);
        float spring = table(ROSTA_27x60, 7, 5.0f, a);
        float resist = -s * (spring < cap ? spring : cap);   /* the spring, up to what the motor holds */
        if (gyro_on && speed_ms > 0)   /* the whole gyro torque halved, its damping halved again while standing up (user's choices) */
            resist += 0.5f * (-GYRO_I_OVER_R * G * tanf(th) - (th * om > 0 ? 1.0f : 0.5f) * GYRO_I_OVER_R * speed_ms * om);
        /* the rider: the shift that would hold the aim, its share against the motor (slow) and the rest (fast) */
        float want = clampf((I * (WN * WN * (target - th) - 2.0f * WN * om) - weight - resist) / hang, -REACH, REACH);
        float push = clampf(-resist / hang, -REACH, REACH);
        d_push = toward(d_push, push, 0.2f * h);
        d_bal = toward(d_bal, want - push, 2.0f * h);
        float d = clampf(d_push + d_bal, -REACH, REACH);
        om += (weight + resist + hang * d) / I * h;
        th += om * h;
        if (th > FULL) { th = FULL; if (om > 0) om = 0; }
        if (th < -FULL) { th = -FULL; if (om < 0) om = 0; }
    }
    return th / FULL;
}

float cabinet_rumble(void)
{
    return rumble_left > 0 ? rumble_amp : 0.0f;
}
