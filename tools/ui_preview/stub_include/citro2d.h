// Minimal host-side stand-in for <citro2d.h>, used only by tools/ui_preview.
// Implements the handful of citro2d calls made by source/ui.c on top of a
// software framebuffer so the UI can be previewed without the emulator.
#ifndef PREVIEW_CITRO2D_H
#define PREVIEW_CITRO2D_H

#include <3ds.h>

typedef enum { GPU_LA8 = 0, GPU_RGBA8 = 1 } GPU_TEXCOLOR;
typedef enum { GPU_NEAREST = 0, GPU_LINEAR = 1 } GPU_TEXFMT;
typedef enum { GPU_CLAMP_TO_EDGE = 0, GPU_REPEAT = 1 } GPU_TEXWRAP;
typedef enum { GFX_TOP = 0, GFX_BOTTOM = 1 } gfxScreen_t;
typedef enum { GFX_LEFT = 0, GFX_RIGHT = 1 } gfx3dSide_t;

#define C3D_FRAME_SYNCDRAW 0
#define C3D_DEFAULT_CMDBUF_SIZE (256 * 1024)
#define C2D_DEFAULT_MAX_OBJECTS 4096

#define C2D_Color32(r, g, b, a) \
    ((u32)(r) | ((u32)(g) << 8) | ((u32)(b) << 16) | ((u32)(a) << 24))

typedef struct { int w, h, fmt; void *data; const void *linear; } C3D_Tex;
typedef struct { int screen; } C3D_RenderTarget;

typedef struct {
    u16 width, height;
    float left, top, right, bottom;
} Tex3DS_SubTexture;

typedef struct {
    C3D_Tex *tex;
    Tex3DS_SubTexture *subtex;
} C2D_Image;

typedef struct {
    u32 color[4];
    float alpha[4];
} C2D_ImageTint;

void C3D_Init(int cmd_buf_size);
void C3D_Fini(void);
void C2D_Init(int max_objects);
void C2D_Prepare(void);
void C2D_Fini(void);
int C3D_TexInit(C3D_Tex *tex, int w, int h, GPU_TEXCOLOR fmt);
void C3D_TexUpload(C3D_Tex *tex, const void *data);
void C3D_TexFlush(C3D_Tex *tex);
void C3D_TexSetFilter(C3D_Tex *tex, GPU_TEXFMT mag, GPU_TEXFMT min);
void C3D_TexSetWrap(C3D_Tex *tex, GPU_TEXWRAP s, GPU_TEXWRAP t);
void C3D_TexDelete(C3D_Tex *tex);
C3D_RenderTarget *C2D_CreateScreenTarget(gfxScreen_t screen, gfx3dSide_t side);
void C2D_TargetClear(C3D_RenderTarget *target, u32 color);
void C2D_SceneBegin(C3D_RenderTarget *target);
void C2D_ViewReset(void);
void C2D_ViewTranslate(float x, float y);
void C2D_ViewRotate(float rotation);
void C2D_PlainImageTint(C2D_ImageTint *tint, u32 color, float alpha);
void C2D_DrawImageAt(C2D_Image img, float x, float y, float z, const C2D_ImageTint *tint,
                     float scaleX, float scaleY);
bool C2D_DrawRectangle(float x, float y, float z, float w, float h,
                       u32 clr0, u32 clr1, u32 clr2, u32 clr3);
void C2D_DrawRectSolid(float x, float y, float z, float w, float h, u32 clr);
void C2D_DrawCircleSolid(float x, float y, float z, float r, u32 clr);
void C3D_FrameBegin(int mode);
void C3D_FrameEnd(int flags);

#endif
