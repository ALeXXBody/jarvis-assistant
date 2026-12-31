#pragma once
#include <stdint.h>
#define MALLOC_CAP_INTERNAL 0x100u
uint32_t heap_caps_get_free_size(uint32_t caps);
