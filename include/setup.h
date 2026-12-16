#ifndef MUSE_SETUP_H
#define MUSE_SETUP_H
#include <stddef.h>
#include <stdint.h>

enum { SETUP_GADGET, SETUP_LAN, SETUP_SD };
enum { SETUP_MENU, SETUP_WAIT, SETUP_CONFIRM, SETUP_CARD };
typedef struct {
    int option, screen;
    char qr[64], ip[16], code[7];
    unsigned seconds;
} setup_view;

int setup_start(setup_view *view, uint32_t now);
int setup_poll(setup_view *view, uint32_t now); // -1 expired, 0 wait, 1 review
int setup_accept(setup_view *view, int remember);
void setup_stop(setup_view *view);
#endif
