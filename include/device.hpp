#pragma once
#include <cstddef>

// A device record belongs to one SDK pairing. The web cookie is independent.
struct Device {
    char node[64], preferred[160], sdk[80], access[2048], refresh[2048];
    double issued;
    bool active() const { return node[0] != 0; }
    bool due() const;
    int load();  // 1 present, 0 absent, -1 unreadable
    bool save() const;
    bool parse(const char *json);
    int rotate(); // 0 success, 401 revoked, -1 transient
    int fetch(char *id, size_t id_cap, char *token, size_t token_cap) const;
    static int forget();
};
