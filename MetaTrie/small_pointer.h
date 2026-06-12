#ifndef _INCLUDE_SMALL_POINTER_H_
#define _INCLUDE_SMALL_POINTER_H_

#include <assert.h>
#include <stdint.h>

// In x86_64, the most significant 16 bits of a pointer are identical to bit 47.
// Therefore, we can store a canonical pointer using just 48 bits.
typedef struct {
    uint32_t low_dword;
    uint16_t high_word;
} __attribute__((packed)) ct_small_pointer;

static inline ct_small_pointer ct_small_pointer_from_ptr(const void* ptr) {
    ct_small_pointer sp;
    uintptr_t address_as_uint = (uintptr_t)ptr;
    sp.low_dword = (uint32_t)address_as_uint;
    sp.high_word = (uint16_t)((address_as_uint >> 32) & 0xFFFFu);
    return sp;
}

static inline void* ct_small_pointer_to_ptr(ct_small_pointer sp) {
    uintptr_t result = (uintptr_t)sp.low_dword | (((uintptr_t)sp.high_word) << 32);
    // sign-extend if bit 47 is set
    if (result & 0x800000000000ULL)
        result |= 0xFFFF000000000000ULL;
    return (void*)result;
}

#endif

