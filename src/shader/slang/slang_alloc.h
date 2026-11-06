/* Private allocation checkpoints. Normal builds compile them away. */
#ifndef SLANG_ALLOC_H
#define SLANG_ALLOC_H
#include "main/glheader.h"
enum slang_allocation_phase {
    SLANG_ALLOC_PARSE = 1,
    SLANG_ALLOC_INLINE,
    SLANG_ALLOC_LINK,
    SLANG_ALLOC_POOL,
    SLANG_ALLOC_IR
};
#ifdef OSMESA_TEST_ALLOCATIONS
extern GLboolean _slang_allocation_allowed(enum slang_allocation_phase phase);
#else
#define _slang_allocation_allowed(phase) GL_TRUE
#endif
#endif
