#ifndef MUSE_ENVELOPE_H
#define MUSE_ENVELOPE_H
#include <stddef.h>
#include <stdint.h>
#define SETUP_MAX 6144
// Decode packet=<hex(nonce || ciphertext || tag)>. No plaintext fallback.
int setup_open(const char *body, size_t len, const uint8_t key[16], int gadget,
               char out[SETUP_MAX+1], char code[7]);
#endif
