// compact_avxvnni.cpp - see compact_avxvnni.h. Its own translation unit, compiled with -march=x86-64-v3 -mavxvnni.
#include "compact_avxvnni.h"
#if defined(_MSC_VER) && !defined(__AVXVNNI__)
#define __AVXVNNI__ 1  // MSVC /arch:AVX512 does not define it (the intrinsic itself is in VS2019 immintrin.h)
#endif
#include "../avx2/compact_avx2.inl"

#if !defined(__AVXVNNI__)
#error "compact_avxvnni.cpp must be compiled with -mavxvnni"
#endif

namespace nc::cx::avxvnni {

const ek::AltKernel* alt_kernel() { return &ALT_KERNEL; }

} // namespace nc::cx::avxvnni
