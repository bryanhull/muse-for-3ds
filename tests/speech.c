#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <ctype.h>
#define SPEECH_IMPLEMENTATION
#include "third_party/speech/speech.h"

int main(void) {
    int frames=0, audible=0;
    short *pcm=speech_gen(&frames,"Hello from Muse.",NULL);
    if (!pcm || frames<=0) return 1;
    for (int i=0; i<frames*2; ++i) if (pcm[i]) audible=1;
    speech_free(pcm,NULL);
    if (!audible) return 1;
    puts("PASS local speech produces non-silent stereo samples");
    return 0;
}
