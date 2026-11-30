#pragma once

#include <arpa/inet.h>
#include <cstdint>

#define IP4ADDR_STRLEN_MAX 16

struct ip4_addr_t {
    uint32_t addr;  // Network order
};

inline char *ip4addr_ntoa_r(const ip4_addr_t *addr, char *buffer, int length) {
    in_addr in;
    in.s_addr = addr->addr;
    return const_cast<char *>(inet_ntop(AF_INET, &in, buffer, static_cast<socklen_t>(length)));
}
