// motion.c - screen auto-rotate from the 3DS accelerometer.
//
// hidAccelRead() returns the gravity vector in device coordinates (about 512
// counts per g; only ratios and a small "no data" floor matter here). The
// in-plane component says which edge of the console is down, which maps
// directly onto the three UI orientations. A candidate has to stay put for
// SETTLE_MS before the screens turn, so a twist passes through the diagonal
// deadband without flickering and a brief knock does not flip the UI.

#include <math.h>

#include <3ds.h>

#include "motion.h"

#define NO_DATA_COUNTS 60.0f // below this the sensor is idle / no motion input
#define FLAT_RATIO 0.55f     // in-plane / total gravity; below: lying flat
#define AXIS_RATIO 0.75f     // cos(~41 deg): close enough to an axis to commit
#define SETTLE_MS 350u

static int s_on;
static int s_cand = -1;
static unsigned s_cand_since;

int motion_init(void)
{
    if (s_on)
        return 0;
    if (R_FAILED(HIDUSER_EnableAccelerometer()))
        return -1;
    s_on = 1;
    s_cand = -1;
    return 0;
}

void motion_shutdown(void)
{
    if (!s_on)
        return;
    HIDUSER_DisableAccelerometer();
    s_on = 0;
    s_cand = -1;
}

int motion_active(void)
{
    return s_on;
}

// Map the gravity vector to an orientation, or -1 when it doesn't clearly
// point at one (no data, lying flat, diagonal, or upside down).
static int classify(const accelVector *a)
{
    float ax = (float)a->x, ay = (float)a->y, az = (float)a->z;
    float mag = sqrtf(ax * ax + ay * ay + az * az);
    if (mag < NO_DATA_COUNTS)
        return -1;
    float h = sqrtf(ax * ax + ay * ay);
    if (h < FLAT_RATIO * mag)
        return -1;
    if (fabsf(ax) > AXIS_RATIO * h)
        return ax > 0.0f ? MOTION_CW : MOTION_CCW;
    if (fabsf(ay) > AXIS_RATIO * h && ay < 0.0f)
        return MOTION_UPRIGHT;
    return -1; // diagonal, or upside down (ay > 0)
}

int motion_poll(unsigned now_ms, int current)
{
    if (!s_on)
        return -1;
    accelVector a;
    hidAccelRead(&a);
    int cand = classify(&a);
    if (cand < 0 || cand == current) {
        s_cand = -1;
        return -1;
    }
    if (cand != s_cand) {
        s_cand = cand;
        s_cand_since = now_ms;
        return -1;
    }
    if ((unsigned)(now_ms - s_cand_since) < SETTLE_MS)
        return -1;
    s_cand = -1;
    return cand;
}
