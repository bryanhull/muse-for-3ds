#ifndef MUSE_MOTION_H
#define MUSE_MOTION_H

// Auto-rotate from the 3DS motion sensors.
//
// The console has a 3-axis accelerometer and a 3-axis gyroscope. Which way is
// "down" is what tells us how the console is being held, and that is the
// accelerometer's job: at rest it measures the gravity vector in device
// coordinates (the gyro only measures rotation speed and would drift).
//
// Device axes (console held upright, screens facing you):
//   +X right, +Y up (towards the top screen), +Z out of the screens.
// Gravity therefore reads:
//   (0, -g, 0)  upright
//   (+g, 0, 0)  console turned 90 deg clockwise  (top screen on the right)
//   (-g, 0, 0)  console turned 90 deg counter-clockwise (top screen on left)
//   (0, 0, +/-g) lying flat: no in-plane direction, the current rotation is kept.
#define MOTION_UPRIGHT 0
#define MOTION_CW 1
#define MOTION_CCW 2

// Enables the accelerometer. Returns 0 ok, -1 unavailable.
int motion_init(void);
void motion_shutdown(void);
int motion_active(void);

// Feed the rotation currently on screen; returns the rotation the console is
// resting in once it has been held there for a moment, or -1 when nothing
// should change. `now_ms` is a free-running millisecond clock.
int motion_poll(unsigned now_ms, int current);

#endif
