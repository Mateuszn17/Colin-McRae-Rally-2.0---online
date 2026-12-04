#pragma once

#include <cstddef>

// memcpy that returns false instead of crashing when `src` is not readable.
bool SafeCopy(void *dst, const void *src, size_t size);
