#ifndef MUSE_NET_H
#define MUSE_NET_H

#include <stddef.h>
#include <stdint.h>

// Initialize the 3DS SOC service (call once after Wi-Fi is up).
int net_init(void);
void net_exit(void);

// Resolve a host name to a dotted-quad IPv4 string. Returns 0 on success.
int net_resolve(const char *host, char *ip_out, size_t cap);

// Open a TCP connection to host:port with a timeout in milliseconds.
// Returns the socket fd (>= 0) or -1 on failure.
int net_tcp_connect(const char *host, int port, int timeout_ms);

// Human-readable detail for the most recent net_tcp_connect() failure.
const char *net_last_connect_error(void);

// Close a socket.
void net_close(int fd);

// Write/read helpers with timeout. Return bytes transferred, or -1 on error.
int net_write_all(int fd, const void *buf, size_t len, int timeout_ms);
// Returns >0 bytes read, 0 on timeout, -1 on error/close.
int net_read_some(int fd, void *buf, size_t len, int timeout_ms);

// Local IPv4 address as a dotted-quad string. Returns 0 on success.
int net_local_ip(char *out, size_t cap);

// Monotonic milliseconds (wraps ~49 days; compare with signed difference).
uint32_t net_now_ms(void);

#endif
