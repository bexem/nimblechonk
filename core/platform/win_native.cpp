#include <cstdio>
// win_native.cpp — native Windows implementations of the five nc_platform_* helpers
// that core/platform/windows.h (Linux shim) declares and win_compat.cpp implements
// on Linux. Everything else the engine calls is real Win32 and needs no shim.
// Port spike: written for the NIMBLECHONK Windows build test, 2026-12-30.
#include <winsock2.h>

#include <windows.h>

#include <cstdlib>
#include <string>

// Winsock must be initialised before socket() is called; the Linux shim made this
// a no-op. A static initializer keeps every TU/test binary working without edits.
namespace {
struct WsaInit {
    WsaInit() {
        WSADATA d{};
        WSAStartup(MAKEWORD(2, 2), &d);
    }
};
WsaInit g_wsa_init;
} // namespace

void nc_platform_unpin_thread() {
    DWORD_PTR procMask = 0, sysMask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &procMask, &sysMask) && procMask)
        SetThreadAffinityMask(GetCurrentThread(), procMask);
}

void nc_platform_set_rt_io_thread(bool enable) {
    // No SCHED_FIFO equivalent needed for correctness; best-effort priority bump.
    SetThreadPriority(GetCurrentThread(), enable ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_NORMAL);
}

int nc_platform_physical_cores() {
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len) {
        void* buf = std::malloc(len);
        if (buf && GetLogicalProcessorInformationEx(RelationProcessorCore,
                                                    reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf), &len)) {
            int n = 0;
            for (DWORD off = 0; off + sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) <= len;) {
                const auto* e = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(
                    static_cast<const char*>(buf) + off);
                if (e->Relationship == RelationProcessorCore) n++;
                off += e->Size;
            }
            std::free(buf);
            if (n > 0) return n;
        } else {
            std::free(buf);
        }
    }
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    return static_cast<int>(si.dwNumberOfProcessors);
}

double nc_platform_mem_available_gib() {
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st)) return static_cast<double>(st.ullAvailPhys) / 1073741824.0;
    return 0.0;
}

double nc_platform_loadavg_1m() {
    // Windows has no loadavg; approximate with busy-fraction x logical cores measured
    // since the previous call (first call returns 0). Only used by the soft CPU guardrail.
    static FILETIME idle{}, kern{}, user{};
    static bool have = false;
    FILETIME i2{}, k2{}, u2{};
    if (!GetSystemTimes(&i2, &k2, &u2)) return 0.0;
    auto toull = [](const FILETIME* f) -> unsigned long long {
        return (static_cast<unsigned long long>(f->dwHighDateTime) << 32) | f->dwLowDateTime;
    };
    if (!have) { idle = i2; kern = k2; user = u2; have = true; return 0.0; }
    // GetSystemTimes: lpKernelTime INCLUDES lpIdleTime, so busy = (kernel - idle) + user.
    const unsigned long long totalNow = toull(&k2) + toull(&u2);
    const unsigned long long totalPrev = toull(&kern) + toull(&user);
    const unsigned long long idleNow = toull(&i2), idlePrev = toull(&idle);
    idle = i2; kern = k2; user = u2;
    const unsigned long long dtTotal = totalNow - totalPrev;
    const unsigned long long dtIdle = idleNow - idlePrev;
    const unsigned long long dtBusy = dtTotal > dtIdle ? dtTotal - dtIdle : 0;
    if (!dtTotal) return 0.0;
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    return static_cast<double>(dtBusy) / static_cast<double>(dtTotal) *
           static_cast<double>(si.dwNumberOfProcessors);
}

bool nc_platform_replace_file(const std::string& from, const std::string& to) {
    // MSVC rename() refuses to overwrite an existing destination (POSIX rename() replaces it).
    auto widen = [](const std::string& v) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, v.c_str(), -1, nullptr, 0);
        std::wstring w((size_t)std::max(0, n), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, v.c_str(), -1, w.data(), n);
        if (!w.empty() && w.back() == L'\0') w.pop_back();
        return w;
    };
    return MoveFileExW(widen(from).c_str(), widen(to).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

long nc_sysconf_compat(int name) {
    switch (name) {
        case 91501: return 4096;
        case 91502: {
            MEMORYSTATUSEX st{};
            st.dwLength = sizeof(st);
            return GlobalMemoryStatusEx(&st) ? static_cast<long>(st.ullTotalPhys >> 12) : 0;
        }
        case 91503: {
            SYSTEM_INFO si{};
            GetSystemInfo(&si);
            return static_cast<long>(si.dwNumberOfProcessors);
        }
        default: return -1;
    }
}

int statvfs(const char* path, struct statvfs* buf) {
    ULARGE_INTEGER freeBytes{}, totalBytes{}, totalFree{};
    const char* pth = (path && *path) ? path : nullptr;
    if (!GetDiskFreeSpaceExA(pth, &freeBytes, &totalBytes, &totalFree)) return -1;
    DWORD secPerClus = 0, bytesPerSec = 0, numFree = 0, numTotal = 0;
    if (!GetDiskFreeSpaceA(pth, &secPerClus, &bytesPerSec, &numFree, &numTotal)) return -1;
    memset(buf, 0, sizeof(*buf));
    buf->f_bsize = (unsigned long)bytesPerSec * secPerClus;
    buf->f_frsize = buf->f_bsize;
    if (buf->f_bsize) {
        buf->f_blocks = (unsigned long)(totalBytes.QuadPart / buf->f_bsize);
        buf->f_bfree = (unsigned long)(totalFree.QuadPart / buf->f_bsize);
        buf->f_bavail = (unsigned long)(freeBytes.QuadPart / buf->f_bsize);
    }
    return 0;
}
