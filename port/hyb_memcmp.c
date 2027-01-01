/* memcmp for the renderer's "did the camera, light or state change" checks (0.63 of a heavy battle frame's 47 ms, PSP test 65):
   newlib's takes about 9 instructions a word. Same results: the sign of the first byte that differs. */
#include <stddef.h>
typedef unsigned __attribute__((may_alias)) Word;
#ifndef MEMCMP
#define MEMCMP memcmp
#endif
int __attribute__((optimize("no-tree-loop-distribute-patterns"))) MEMCMP(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;
    if (!(((size_t)a | (size_t)b) & 3)) {
        const Word *x = a, *y = b;
        for (; n >= 16; n -= 16, x += 4, y += 4)
            if ((x[0] ^ y[0]) | (x[1] ^ y[1]) | (x[2] ^ y[2]) | (x[3] ^ y[3]))
                break;
        for (; n >= 4 && *x == *y; n -= 4)
            x++, y++;
        p = (const unsigned char *)x, q = (const unsigned char *)y;
    }
    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p - *q;
    return 0;
}
