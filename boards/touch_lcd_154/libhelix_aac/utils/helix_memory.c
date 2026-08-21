#include "helix_memory.h"

#include <stdlib.h>
#include <string.h>

void *helix_malloc(int size)
{
    if (size <= 0)
    {
        size = 1;
    }

    void *ptr = malloc((size_t)size);
    if (ptr)
    {
        memset(ptr, 0, (size_t)size);
    }
    return ptr;
}

void helix_free(void *ptr)
{
    free(ptr);
}

