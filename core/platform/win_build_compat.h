#pragma once
#define _CRT_RAND_S 1  // declare rand_s (used by reporter.cpp's id generation)
// win_build_compat.h — forced-include compatibility header for the MSVC build.
// Lives in core/platform/ but is NOT the Linux shim: on Windows the real SDK
// headers are used and this file only bridges GCC-isms + declares nc_platform_*.
// Port spike, 2026-12-30.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>

#include <immintrin.h>
#include <intrin.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <direct.h>
#include <string>
#include <fcntl.h>
#include <io.h>
#include <malloc.h>
#include <sys/stat.h>

#if defined(_MSC_VER) && _MSC_VER < 1930
// (VS2019 immintrin declares _mm256_dpbusd_avx_epi32 even under /arch:AVX2; no shim needed.)
// VS2019 lacks the AVX512-BF16 conversion intrinsics used by bf16_gemm_avx512.cpp
// (_mm256_dpbusd_avx_epi32 IS declared by VS2019 immintrin, so no shim for it).
#if defined(__AVX512F__)
static inline __m256i nc_cvtneps_pbh16(__m512 a) {
    const __m512i bits = _mm512_castps_si512(a);
    const __m512i rounded = _mm512_add_epi32(bits, _mm512_add_epi32(_mm512_set1_epi32(0x7FFF),
        _mm512_and_si512(_mm512_srli_epi32(bits, 16), _mm512_set1_epi32(1))));
    return _mm512_cvtepi32_epi16(_mm512_srli_epi32(rounded, 16));
}
static inline __m256bh _mm512_cvtneps_pbh(__m512 a) {
    __m256bh out;
    const __m256i p = nc_cvtneps_pbh16(a);
    memcpy(&out, &p, sizeof(p));
    return out;
}
static inline __m512bh _mm512_cvtne2ps_pbh(__m512 a, __m512 b) {
    // b converts to the low 16 bf16, a to the high 16 (matches the caller's lo/hi layout).
    unsigned short tmp[32];
    const __m256i lo = nc_cvtneps_pbh16(b), hi = nc_cvtneps_pbh16(a);
    memcpy(tmp, &lo, 32);
    memcpy(tmp + 16, &hi, 32);
    __m512bh out;
    memcpy(&out, tmp, 64);
    return out;
}
#endif
#endif

// MSVC has no ssize_t; the tree uses it for recv/send/write results.
typedef long long ssize_t;
typedef int pid_t;
static inline void* aligned_alloc(size_t alignment, size_t size) { return _aligned_malloc(size, alignment); }
static inline int nc_unsetenv_compat(const char* name) { return SetEnvironmentVariableA(name, nullptr) ? 0 : -1; }
#define unsetenv nc_unsetenv_compat

// nc_platform_* helpers (declared by the Linux shim windows.h; implemented by win_native.cpp).
void nc_platform_unpin_thread();
bool nc_platform_replace_file(const std::string& from, const std::string& to);
void nc_platform_set_rt_io_thread(bool enable);
int nc_platform_physical_cores();
double nc_platform_mem_available_gib();
double nc_platform_loadavg_1m();

// GCC-isms used across the tree.
#define __attribute__(x)
#if defined(_MSC_VER) && defined(__AVX2__) && !defined(__FMA__)
// MSVC never defines __FMA__; expert_kernel.h guards act_ps_avx2 on it.
#define __FMA__ 1
#endif
static inline int nc_builtin_ctz(unsigned x) { unsigned long i = 0; _BitScanForward(&i, x); return static_cast<int>(i); }
static inline int nc_builtin_ctzll(unsigned long long x) { unsigned long i = 0; _BitScanForward64(&i, x); return static_cast<int>(i); }
static inline int nc_builtin_clz(unsigned x) { unsigned long i = 0; _BitScanReverse(&i, x); return 31 - static_cast<int>(i); }
static inline int nc_builtin_clzll(unsigned long long x) { unsigned long i = 0; _BitScanReverse64(&i, x); return 63 - static_cast<int>(i); }
#define __builtin_ctz(x) nc_builtin_ctz(static_cast<unsigned>(x))
#define __builtin_ctzll(x) nc_builtin_ctzll(static_cast<unsigned long long>(x))
#define __builtin_clz(x) nc_builtin_clz(static_cast<unsigned>(x))
#define __builtin_clzll(x) nc_builtin_clzll(static_cast<unsigned long long>(x))
#define __builtin_popcount(x) __popcnt(static_cast<unsigned>(x))
#define __builtin_popcountll(x) __popcnt64(static_cast<unsigned long long>(x))
#define __builtin_popcountl(x) __popcnt(static_cast<unsigned>(x))
#define __builtin_expf(x) expf(x)
#define __builtin_expect(x, y) (x)
#define sched_yield() SwitchToThread()
#define popen _popen
#define pclose _pclose
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#define access _access
#define chmod _chmod
static inline int nc_setenv_compat(const char* k, const char* v, int) { return _putenv_s(k, v); }
#define setenv nc_setenv_compat
#define mkdir(path, mode) _mkdir(path)
static inline void gmtime_r(const time_t* t, struct tm* out) { gmtime_s(out, t); }
static inline void localtime_r(const time_t* t, struct tm* out) { localtime_s(out, t); }
#ifndef MSG_DONTWAIT
#define MSG_DONTWAIT 0
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef POLLRDHUP
#define POLLRDHUP POLLHUP
#endif
#ifndef F_OK
#define F_OK 0
#endif
#ifndef R_OK
#define R_OK 2
#endif
#ifndef W_OK
#define W_OK 4
#endif
#ifndef SIGPIPE
#define SIGPIPE 13  // no SIGPIPE on Windows; signal(13, SIG_IGN) is a harmless no-op there
#endif
#define fseeko _fseeki64
#define ftello _ftelli64
// sysconf() subset used by http_server.cpp / t_compact.cpp (values are private).
#define _SC_PAGESIZE 91501
#define _SC_PHYS_PAGES 91502
#define _SC_NPROCESSORS_ONLN 91503
long nc_sysconf_compat(int name);
#define sysconf nc_sysconf_compat
// statvfs(): MSVC has no such call; doctor (v1.2.5) uses f_bavail/f_frsize for free space.
struct statvfs {
    unsigned long f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail, f_fsid, f_flag, f_namemax;
};
int statvfs(const char* path, struct statvfs* buf);
