#pragma once

#include <cstddef>

int lwip_send(int socket, const void* data, size_t size, int flags);
