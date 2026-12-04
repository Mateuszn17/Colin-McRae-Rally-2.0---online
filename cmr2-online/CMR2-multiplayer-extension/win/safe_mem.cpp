#include "safe_mem.h"

#include <windows.h>
#include <cstring>

// Structured exception handling: kept in its own function without C++ objects.
bool SafeCopy(void *dst, const void *src, size_t size)
{
    __try {
        memcpy(dst, src, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
