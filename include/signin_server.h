#ifndef MUSE_SIGNIN_SERVER_H
#define MUSE_SIGNIN_SERVER_H

// Tiny HTTP server on the console's Wi-Fi address that serves a one-field form
// ("paste your hatch_sess cookie") and saves the cookie to SD.

// Remember the last connection error so the sign-in page and /diag can show
// it (pass "" to clear).
void signin_server_set_error(const char *msg);

// Returns 0 on success, negative on failure.
int signin_server_start(int port);
void signin_server_stop(void);

// Non-blocking pump. Returns 1 when a valid cookie was received and saved
// (caller should then stop the server), 0 otherwise.
int signin_server_poll(void);

#endif
