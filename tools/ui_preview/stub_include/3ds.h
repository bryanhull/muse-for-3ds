// Minimal host-side stand-in for <3ds.h>, used only by tools/ui_preview.
#ifndef PREVIEW_3DS_H
#define PREVIEW_3DS_H

#include <stdint.h>
#include <stdbool.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

#define KEY_A       (1u << 0)
#define KEY_B       (1u << 1)
#define KEY_X       (1u << 10)
#define KEY_Y       (1u << 11)
#define KEY_UP      (1u << 6)
#define KEY_DOWN    (1u << 7)
#define KEY_LEFT    (1u << 5)
#define KEY_RIGHT   (1u << 4)
#define KEY_CPAD_RIGHT (1u << 28)
#define KEY_CPAD_LEFT  (1u << 29)
#define KEY_CPAD_UP    (1u << 30)
#define KEY_CPAD_DOWN  (1u << 31)
#define KEY_CSTICK_RIGHT (1u << 24)
#define KEY_CSTICK_LEFT  (1u << 25)
#define KEY_CSTICK_UP    (1u << 26)
#define KEY_CSTICK_DOWN  (1u << 27)

#endif
