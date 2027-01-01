#pragma once
#include <stdint.h>
#ifdef __ANDROID__
void tlou_wait_begin(const char *kind, uintptr_t object, uint64_t mask);
void tlou_wait_end(void);
#else
#define tlou_wait_begin(kind, object, mask) ((void)0)
#define tlou_wait_end() ((void)0)
#endif
