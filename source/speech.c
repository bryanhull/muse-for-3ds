// Local English playback, one short phrase at a time. No device audio is sent.
#include <3ds.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include "speech.h"

// The upstream synthesizer assumes allocation always succeeds. Use a bounded
// per-phrase arena and abandon only this phrase if the cap is exceeded.
#define ARENA (2u*1024*1024)
static uint8_t *arena;
static size_t used;
static jmp_buf oom;
static void *reserve_audio(size_t n)
{
    if (!n || n>ARENA-used) longjmp(oom,1);
    void *p=arena+used;
    used+=(n+7)&~(size_t)7;
    return p;
}
#define SPEECH_MALLOC(ctx,size) reserve_audio(size)
#define SPEECH_FREE(ctx,ptr) ((void)0)
#define SPEECH_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../third_party/speech/speech.h"
#pragma GCC diagnostic pop

static ndspWaveBuf wave;
static int active;
static char words[6000];
static size_t cursor;

void speech_stop(void)
{
    if (active) {
        ndspChnWaveBufClear(0);
        ndspExit();
        active=0;
    }
    if (wave.data_vaddr) linearFree((void*)wave.data_vaddr);
    memset(&wave,0,sizeof wave);
    free(arena);
    arena=NULL;
    memset(words,0,sizeof words);
    cursor=0;
}

void speech_pump(void)
{
    if (!active || (wave.data_vaddr && wave.status!=NDSP_WBUF_DONE)) return;
    if (wave.data_vaddr) linearFree((void*)wave.data_vaddr);
    memset(&wave,0,sizeof wave);
    while (words[cursor]==' ') cursor++;
    if (!words[cursor]) { speech_stop(); return; }
    char phrase[52]={0};
    size_t n=0;
    while (n<sizeof phrase-1 && words[cursor+n]) n++;
    if (words[cursor+n]) {
        size_t split=n;
        while (split && words[cursor+split]!=' ') split--;
        if (split) n=split;
    }
    memcpy(phrase,words+cursor,n);
    cursor+=n;
    used=0;
    if (setjmp(oom)) { speech_stop(); return; }
    int frames=0;
    short *pcm=speech_gen(&frames,phrase,NULL);
    if (!pcm || frames<=0) { speech_stop(); return; }
    size_t bytes=(size_t)frames*4;
    void *dst=linearAlloc(bytes);
    if (!dst) { speech_stop(); return; }
    memcpy(dst,pcm,bytes);
    DSP_FlushDataCache(dst,bytes);
    wave.data_vaddr=dst;
    wave.nsamples=frames;
    ndspChnWaveBufAdd(0,&wave);
}

int speech_toggle(const char *text)
{
    if (active) { speech_stop(); return 0; }
    if (!text || !*text || R_FAILED(ndspInit())) return -1;
    active=1;
    arena=malloc(ARENA);
    if (!arena) { speech_stop(); return -1; }
    for (size_t i=0;text[i] && i<sizeof words-1;i++) {
        unsigned char c=text[i];
        words[i]=(c<128 && (isalpha(c) || strchr(".,!?'",c))) ? c : ' ';
    }
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetRate(0,44100);
    ndspChnSetFormat(0,NDSP_FORMAT_STEREO_PCM16);
    speech_pump();
    return active?1:-1;
}
