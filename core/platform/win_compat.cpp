// Linux POSIX implementation of Win32 compatibility layer for ChonkStream.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "windows.h"
#include "psapi.h"
#include "shellapi.h"
#include "bcrypt.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <liburing.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

thread_local DWORD g_last_err = 0;

DWORD errno_to_win32(int e) {
    switch (e) {
    case 0: return ERROR_SUCCESS;
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EACCES:
    case EPERM: return ERROR_ACCESS_DENIED;
    case EBADF: return ERROR_INVALID_HANDLE;
    case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
    case EEXIST: return ERROR_ALREADY_EXISTS;
    case EINVAL: return ERROR_INVALID_PARAMETER;
    default: return (DWORD)e;
    }
}

std::string w_to_u8(const wchar_t* s, int len = -1) {
    if (!s) return {};
    size_t n = (len < 0) ? wcslen(s) : (size_t)len;
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        uint32_t cp = (uint32_t)s[i];
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::wstring u8_to_w(const char* s, int len = -1) {
    if (!s) return {};
    size_t n = (len < 0) ? strlen(s) : (size_t)len;
    std::wstring out;
    out.reserve(n);
    for (size_t i = 0; i < n;) {
        uint8_t c = (uint8_t)s[i];
        uint32_t cp = 0;
        if (c < 0x80) { cp = c; i += 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < n) {
            cp = ((c & 0x1Fu) << 6) | ((uint8_t)s[i + 1] & 0x3Fu);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
            cp = ((c & 0x0Fu) << 12) | (((uint8_t)s[i + 1] & 0x3Fu) << 6) | ((uint8_t)s[i + 2] & 0x3Fu);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
            cp = ((c & 0x07u) << 18) | (((uint8_t)s[i + 1] & 0x3Fu) << 12) | (((uint8_t)s[i + 2] & 0x3Fu) << 6) | ((uint8_t)s[i + 3] & 0x3Fu);
            i += 4;
        } else { cp = c; i += 1; }
        out.push_back((wchar_t)cp);
    }
    return out;
}

std::string norm_path_u8(const std::string& in) {
    std::string s = in;
    if (s.rfind("\\\\?\\", 0) == 0) s = s.substr(4);
    for (char& c : s) if (c == '\\') c = '/';
    while (s.size() > 1 && s[0] == '/' && s[1] == '/') s.erase(s.begin());
    return s;
}

std::string norm_path_w(LPCWSTR w) {
    return norm_path_u8(w_to_u8(w));
}

// ---- Global wait coordinator for WaitForMultipleObjects ----
std::mutex g_wait_mu;
std::condition_variable g_wait_cv;

enum class HandleKind { File, Event, Semaphore, Timer, Iocp, Find };

struct IocpPacket {
    DWORD bytes = 0;
    ULONG_PTR key = 0;
    LPOVERLAPPED ov = nullptr;
    DWORD err = 0;
};

struct WinHandle;

struct IoOp {
    int fd = -1;
    int fd_buf = -1; // fallback non-O_DIRECT fd
    bool is_write = false;
    void* buf = nullptr;
    DWORD len = 0;
    uint64_t off = 0;
    DWORD done_bytes = 0;
    LPOVERLAPPED ov = nullptr;
    WinHandle* iocp = nullptr;
    ULONG_PTR key = 0;
    WinHandle* ev = nullptr;
    bool used_buf_fallback = false;
};

static ssize_t do_pread_exact(int fd, int fd_buf, void* buf, size_t len, uint64_t off, int* out_errno);
static ssize_t do_pwrite_exact(int fd, int fd_buf, const void* buf, size_t len, uint64_t off, int* out_errno);
static void complete_io_op(IoOp* op, int fatal_err);

struct IoUringEngine {
    static constexpr unsigned kQueueDepth = 512;
    static constexpr unsigned kMaxChunk = 0x7ffff000u;

    struct io_uring ring{};
    std::mutex sq_mu;
    bool started = false;
    bool ring_ok = false;

    std::mutex rt_mu;
    bool rt_enabled = false;
    bool reaper_ready = false;
    pthread_t reaper_tid{};

    // Fallback thread pool used only if io_uring_queue_init fails (e.g. restricted container)
    std::mutex fb_mu;
    std::condition_variable fb_cv;
    std::deque<IoOp*> fb_q;

    static void apply_rt_sched(pthread_t tid, bool enable) {
        struct sched_param sp{};
        if (enable) {
            sp.sched_priority = 10;
            // Best-effort: silently succeeds or fails without error if RLIMIT_RTPRIO / CAP_SYS_NICE is absent
            (void)pthread_setschedparam(tid, SCHED_FIFO, &sp);
        } else {
            sp.sched_priority = 0;
            (void)pthread_setschedparam(tid, SCHED_OTHER, &sp);
        }
    }

    void set_rt_io_thread(bool enable) {
        std::lock_guard<std::mutex> lk(rt_mu);
        rt_enabled = enable;
        if (reaper_ready) {
            apply_rt_sched(reaper_tid, enable);
        }
    }

    void ensure() {
        std::lock_guard<std::mutex> lk(sq_mu);
        if (started) return;
        started = true;
        // Temporarily unpin calling thread while initializing io_uring so kernel iou-wrk-* workers
        // do not inherit a single-core engine affinity mask (C11).
        cpu_set_t prev_set;
        CPU_ZERO(&prev_set);
        bool had_aff = (pthread_getaffinity_np(pthread_self(), sizeof(prev_set), &prev_set) == 0);
        nc_platform_unpin_thread();
        int rc = io_uring_queue_init(kQueueDepth, &ring, 0);
        if (rc == 0) {
            // Pin io_uring's lazily-spawned iou-wrk-* kernel threads off CPU 0 and off the engine core (C11)
            {
                cpu_set_t iowq_set;
                CPU_ZERO(&iowq_set);
                if (pthread_getaffinity_np(pthread_self(), sizeof(iowq_set), &iowq_set) == 0) {
                    (void)io_uring_register_iowq_aff(&ring, sizeof(iowq_set), &iowq_set);
                }
            }
            // Probe io_uring_enter with a NOP SQE: containers/seccomp may allow io_uring_setup
            // while blocking io_uring_enter (EPERM/ENOSYS), which would otherwise hang callers.
            bool enter_ok = false;
            struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
            if (sqe) {
                io_uring_prep_nop(sqe);
                io_uring_sqe_set_data(sqe, nullptr);
                int sret = io_uring_submit_and_wait(&ring, 1);
                if (sret >= 0) {
                    struct io_uring_cqe* cqe = nullptr;
                    if (io_uring_peek_cqe(&ring, &cqe) == 0 && cqe) {
                        enter_ok = (cqe->res == 0);
                        io_uring_cqe_seen(&ring, cqe);
                    }
                }
            }
            if (enter_ok) {
                ring_ok = true;
                std::thread([this] { nc_platform_unpin_thread(); reaper(); }).detach();
                if (had_aff) pthread_setaffinity_np(pthread_self(), sizeof(prev_set), &prev_set);
                return;
            }
            io_uring_queue_exit(&ring);
        }
        ring_ok = false;
        constexpr int kFallbackThreads = 8;
        for (int i = 0; i < kFallbackThreads; ++i) {
            std::thread([this] { nc_platform_unpin_thread(); fallback_worker(); }).detach();
        }
        if (had_aff) pthread_setaffinity_np(pthread_self(), sizeof(prev_set), &prev_set);
    }

    static void prep_op(struct io_uring_sqe* sqe, IoOp* op) {
        int use_fd = op->used_buf_fallback ? op->fd_buf : op->fd;
        void* ptr = (uint8_t*)op->buf + op->done_bytes;
        unsigned rem = (unsigned)std::min<DWORD>(op->len - op->done_bytes, kMaxChunk);
        uint64_t off = op->off + op->done_bytes;
        if (op->is_write) io_uring_prep_write(sqe, use_fd, ptr, rem, off);
        else io_uring_prep_read(sqe, use_fd, ptr, rem, off);
        io_uring_sqe_set_data(sqe, op);
    }

    static int submit_flush_locked(struct io_uring* r) {
        int sret;
        while ((sret = io_uring_submit(r)) == -EINTR || sret == -EAGAIN || sret == -EBUSY) {
            sched_yield();
        }
        return sret;
    }

    struct io_uring_sqe* get_sqe_locked() {
        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (sqe) return sqe;
        if (submit_flush_locked(&ring) < 0) return nullptr;
        for (int retry = 0; !sqe && retry < 1000; ++retry) {
            sched_yield();
            if (submit_flush_locked(&ring) < 0) return nullptr;
            sqe = io_uring_get_sqe(&ring);
        }
        return sqe;
    }

    bool submit_one(IoOp* op) {
        std::lock_guard<std::mutex> lk(sq_mu);
        struct io_uring_sqe* sqe = get_sqe_locked();
        if (!sqe) return false;
        prep_op(sqe, op);
        return submit_flush_locked(&ring) >= 0;
    }

    void submit_batch(const std::vector<IoOp*>& ops, std::vector<IoOp*>& failed) {
        std::lock_guard<std::mutex> lk(sq_mu);
        std::vector<IoOp*> queued;
        queued.reserve(ops.size());
        for (IoOp* op : ops) {
            struct io_uring_sqe* sqe = get_sqe_locked();
            if (!sqe) {
                failed.push_back(op);
                continue;
            }
            prep_op(sqe, op);
            queued.push_back(op);
        }
        if (!queued.empty() && submit_flush_locked(&ring) < 0) {
            for (IoOp* op : queued) failed.push_back(op);
        }
    }

    void submit(IoOp* op) {
        if (op->len == 0) {
            complete_io_op(op, 0);
            return;
        }
        ensure();
        if (ring_ok) {
            if (!submit_one(op)) complete_io_op(op, EAGAIN);
        } else {
            {
                std::lock_guard<std::mutex> lk(fb_mu);
                fb_q.push_back(op);
            }
            fb_cv.notify_one();
        }
    }

    void reaper() {
        // Pin strictly-bounded io_uring CQE reaper to core 0 (spare OS core outside AVX-512 workers 1..N)
        {
            cpu_set_t set;
            CPU_ZERO(&set);
            CPU_SET(0, &set);
            (void)pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
            (void)pthread_setname_np(pthread_self(), "nc_uring_cqe");
            std::lock_guard<std::mutex> lk(rt_mu);
            reaper_tid = pthread_self();
            reaper_ready = true;
            if (rt_enabled) apply_rt_sched(reaper_tid, true);
        }
        std::vector<IoOp*> retry_ops;
        std::vector<IoOp*> failed_ops;
        retry_ops.reserve(64);
        for (;;) {
            struct io_uring_cqe* cqe = nullptr;
            int ret = io_uring_wait_cqe(&ring, &cqe);
            if (ret < 0) {
                if (ret == -EINTR || ret == -EAGAIN) continue;
                sched_yield();
                continue;
            }
            retry_ops.clear();
            unsigned head = 0;
            unsigned count = 0;
            io_uring_for_each_cqe(&ring, head, cqe) {
                count++;
                auto* op = static_cast<IoOp*>(io_uring_cqe_get_data(cqe));
                int res = cqe->res;
                if (!op) continue;
                if (res == -EINVAL && !op->used_buf_fallback && op->fd_buf >= 0) {
                    op->used_buf_fallback = true;
                    retry_ops.push_back(op);
                } else if (res == -EINTR || res == -EAGAIN) {
                    retry_ops.push_back(op);
                } else if (res > 0) {
                    op->done_bytes += (DWORD)res;
                    if (op->done_bytes < op->len) {
                        retry_ops.push_back(op);
                    } else {
                        complete_io_op(op, 0);
                    }
                } else if (res == 0) {
                    complete_io_op(op, 0);
                } else {
                    complete_io_op(op, -res);
                }
            }
            io_uring_cq_advance(&ring, count);
            if (!retry_ops.empty()) {
                failed_ops.clear();
                submit_batch(retry_ops, failed_ops);
                for (IoOp* op : failed_ops) complete_io_op(op, EAGAIN);
            }
        }
    }

    void fallback_worker() {
        for (;;) {
            IoOp* op = nullptr;
            {
                std::unique_lock<std::mutex> lk(fb_mu);
                fb_cv.wait(lk, [this] { return !fb_q.empty(); });
                op = fb_q.front();
                fb_q.pop_front();
            }
            int err_no = 0;
            ssize_t n = op->is_write
                ? do_pwrite_exact(op->fd, op->fd_buf, op->buf, op->len, op->off, &err_no)
                : do_pread_exact(op->fd, op->fd_buf, op->buf, op->len, op->off, &err_no);
            if (n >= 0) op->done_bytes = (DWORD)n;
            complete_io_op(op, (n < 0) ? err_no : 0);
        }
    }
};

IoUringEngine g_io_engine;

struct WinHandle {
    HandleKind kind;
    // File
    int fd = -1;
    int fd_buf = -1;
    std::string path;
    bool direct = false;
    bool overlapped = false;
    bool delete_on_close = false;
    WinHandle* iocp = nullptr;
    ULONG_PTR iocp_key = 0;
    // Event
    bool manual_reset = false;
    bool signaled = false;
    // Semaphore
    int sem_count = 0;
    int sem_max = 0;
    // Timer
    bool timer_armed = false;
    std::chrono::steady_clock::time_point timer_due{};
    // IOCP
    std::mutex iocp_mu;
    std::condition_variable iocp_cv;
    std::deque<IocpPacket> iocp_q;
    // Find
    std::vector<std::string> find_items;
    size_t find_idx = 0;
    std::string find_dir;

    explicit WinHandle(HandleKind k) : kind(k) {}
};

// Track pending OVERLAPPED state (for GetOverlappedResult)
struct OvState {
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    DWORD bytes = 0;
    DWORD err = 0;
};
std::mutex g_ov_mu;
std::unordered_map<LPOVERLAPPED, std::shared_ptr<OvState>> g_ov_map;

std::shared_ptr<OvState> ov_begin(LPOVERLAPPED ov) {
    auto st = std::make_shared<OvState>();
    std::lock_guard<std::mutex> lk(g_ov_mu);
    g_ov_map[ov] = st;
    ov->Internal = ERROR_IO_PENDING;
    ov->InternalHigh = 0;
    return st;
}

void ov_finish(LPOVERLAPPED ov, DWORD bytes, DWORD err) {
    ov->Internal = err;
    ov->InternalHigh = bytes;
    std::shared_ptr<OvState> st;
    {
        std::lock_guard<std::mutex> lk(g_ov_mu);
        auto it = g_ov_map.find(ov);
        if (it != g_ov_map.end()) st = it->second;
    }
    if (st) {
        std::lock_guard<std::mutex> lk(st->mu);
        st->bytes = bytes;
        st->err = err;
        st->done = true;
        st->cv.notify_all();
    }
}

static ssize_t do_pread_exact(int fd, int fd_buf, void* buf, size_t len, uint64_t off, int* out_errno) {
    size_t total = 0;
    int use_fd = fd;
    while (total < len) {
        ssize_t r = pread(use_fd, (uint8_t*)buf + total, len - total, (off_t)(off + total));
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno == EINVAL && use_fd == fd && fd_buf >= 0) {
                use_fd = fd_buf;
                continue;
            }
            if (out_errno) *out_errno = errno;
            return -1;
        }
        if (r == 0) break;
        total += (size_t)r;
    }
    if (out_errno) *out_errno = 0;
    return (ssize_t)total;
}

static ssize_t do_pwrite_exact(int fd, int fd_buf, const void* buf, size_t len, uint64_t off, int* out_errno) {
    size_t total = 0;
    int use_fd = fd;
    while (total < len) {
        ssize_t r = pwrite(use_fd, (const uint8_t*)buf + total, len - total, (off_t)(off + total));
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno == EINVAL && use_fd == fd && fd_buf >= 0) {
                use_fd = fd_buf;
                continue;
            }
            if (out_errno) *out_errno = errno;
            return -1;
        }
        total += (size_t)r;
    }
    if (out_errno) *out_errno = 0;
    return (ssize_t)total;
}

static void complete_io_op(IoOp* op, int fatal_err) {
    DWORD got = op->done_bytes;
    DWORD werr = fatal_err
        ? errno_to_win32(fatal_err)
        : (got == 0 && op->len > 0 ? ERROR_HANDLE_EOF : ERROR_SUCCESS);
    if (!op->iocp) ov_finish(op->ov, got, werr);
    else { op->ov->Internal = werr; op->ov->InternalHigh = got; }
    if (op->ev) {
        {
            std::lock_guard<std::mutex> lk(g_wait_mu);
            op->ev->signaled = true;
        }
        g_wait_cv.notify_all();
    }
    if (op->iocp) {
        {
            std::lock_guard<std::mutex> lk(op->iocp->iocp_mu);
            op->iocp->iocp_q.push_back({got, op->key, op->ov, werr});
        }
        op->iocp->iocp_cv.notify_one();
    }
    delete op;
}

// Track mmap allocations for VirtualAlloc / VirtualFree
std::mutex g_vm_mu;
std::unordered_map<void*, size_t> g_vm_sizes;

// Track loaded dlopen handles by short name
std::mutex g_dl_mu;
void* g_libcuda = nullptr;
void* g_libnvml = nullptr;
void* g_libnvrtc = nullptr;

// Minimal standalone SHA-256 for BCrypt*
struct Sha256 {
    uint32_t h[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    uint8_t buf[64]{};
    size_t blen = 0;
    uint64_t total = 0;
    static inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90beffafu,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = ((uint32_t)p[4*i] << 24) | ((uint32_t)p[4*i+1] << 16) | ((uint32_t)p[4*i+2] << 8) | p[4*i+3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i-15], 7) ^ rotr(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = rotr(w[i-2], 17) ^ rotr(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    void update(const uint8_t* data, size_t n) {
        total += n;
        while (n > 0) {
            size_t take = std::min(n, 64 - blen);
            memcpy(buf + blen, data, take);
            blen += take; data += take; n -= take;
            if (blen == 64) { block(buf); blen = 0; }
        }
    }
    void finish(uint8_t out[32]) {
        uint64_t bits = total * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (blen != 56) update(&zero, 1);
        uint8_t lenb[8];
        for (int i = 0; i < 8; ++i) lenb[i] = (uint8_t)(bits >> (56 - 8*i));
        update(lenb, 8);
        for (int i = 0; i < 8; ++i) {
            out[4*i] = (uint8_t)(h[i] >> 24);
            out[4*i+1] = (uint8_t)(h[i] >> 16);
            out[4*i+2] = (uint8_t)(h[i] >> 8);
            out[4*i+3] = (uint8_t)h[i];
        }
    }
};

} // namespace

DWORD GetLastError() { return g_last_err; }
void SetLastError(DWORD err) { g_last_err = err; }

BOOL QueryPerformanceCounter(LARGE_INTEGER* out) {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    out->QuadPart = (LONGLONG)ts.tv_sec * 1000000000LL + (LONGLONG)ts.tv_nsec;
    return TRUE;
}
BOOL QueryPerformanceFrequency(LARGE_INTEGER* out) {
    out->QuadPart = 1000000000LL;
    return TRUE;
}
void Sleep(DWORD ms) {
    if (ms == 0) sched_yield();
    else usleep((useconds_t)ms * 1000u);
}
BOOL SwitchToThread() { sched_yield(); return TRUE; }

HMODULE LoadLibraryA(LPCSTR name) {
    if (!name) return nullptr;
    std::string s = norm_path_u8(name);
    std::lock_guard<std::mutex> lk(g_dl_mu);
    if (s.find("nvcuda") != std::string::npos) {
        if (!g_libcuda) g_libcuda = dlopen("libcuda.so.1", RTLD_NOW | RTLD_GLOBAL);
        if (!g_libcuda) g_libcuda = dlopen("libcuda.so", RTLD_NOW | RTLD_GLOBAL);
        return g_libcuda;
    }
    if (s.find("nvml") != std::string::npos) {
        if (!g_libnvml) g_libnvml = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!g_libnvml) g_libnvml = dlopen("libnvidia-ml.so", RTLD_NOW | RTLD_LOCAL);
        return g_libnvml;
    }
    if (s.find("nvrtc") != std::string::npos) {
        if (!g_libnvrtc) {
            const char* cands[] = {
                s.c_str(),
                "/opt/cuda/lib64/libnvrtc.so",
                "/opt/cuda/targets/x86_64-linux/lib/libnvrtc.so",
                "libnvrtc.so",
                "libnvrtc.so.13",
                "libnvrtc.so.12",
            };
            for (const char* c : cands) {
                g_libnvrtc = dlopen(c, RTLD_NOW | RTLD_GLOBAL);
                if (g_libnvrtc) break;
            }
        }
        return g_libnvrtc;
    }
    if (s.find("kernelbase") != std::string::npos || s.find("kernel32") != std::string::npos) return nullptr;
    return dlopen(s.c_str(), RTLD_NOW | RTLD_LOCAL);
}
HMODULE LoadLibraryW(LPCWSTR name) { return LoadLibraryA(w_to_u8(name).c_str()); }
HMODULE LoadLibraryExA(LPCSTR name, HANDLE, DWORD) { return LoadLibraryA(name); }
HMODULE LoadLibraryExW(LPCWSTR name, HANDLE, DWORD) { return LoadLibraryW(name); }
HMODULE GetModuleHandleA(LPCSTR name) { return LoadLibraryA(name); }
HMODULE GetModuleHandleW(LPCWSTR name) { return LoadLibraryW(name); }
void* GetProcAddress(HMODULE mod, LPCSTR sym) {
    if (!mod || !sym) return nullptr;
    return dlsym(mod, sym);
}
BOOL FreeLibrary(HMODULE) { return TRUE; }
BOOL SetDllDirectoryA(LPCSTR) { return TRUE; }

DWORD GetCurrentProcessId() { return (DWORD)getpid(); }
DWORD GetCurrentThreadId() { return (DWORD)syscall(SYS_gettid); }
HANDLE GetCurrentProcess() { return (HANDLE)(uintptr_t)0xFFFFFFFFull; }
HANDLE GetCurrentThread() { return (HANDLE)(uintptr_t)pthread_self(); }

BOOL GetProcessHandleCount(HANDLE, DWORD* count) {
    if (count) *count = 64;
    return TRUE;
}
BOOL GetProcessWorkingSetSize(HANDLE, SIZE_T* min_ws, SIZE_T* max_ws) {
    if (min_ws) *min_ws = 64ull << 20;
    if (max_ws) *max_ws = 24ull << 30;
    return TRUE;
}
BOOL SetProcessWorkingSetSize(HANDLE, SIZE_T, SIZE_T) { return TRUE; }

BOOL GetProcessAffinityMask(HANDLE, DWORD_PTR* proc_mask, DWORD_PTR* sys_mask) {
    cpu_set_t set;
    CPU_ZERO(&set);
    DWORD_PTR pm = 0, sm = 0;
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        for (int i = 0; i < 64; ++i) if (CPU_ISSET(i, &set)) pm |= (1ull << i);
    }
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    sm = (n == 64) ? ~0ull : ((1ull << n) - 1ull);
    if (!pm) pm = sm;
    if (proc_mask) *proc_mask = pm;
    if (sys_mask) *sys_mask = sm;
    return TRUE;
}

static std::atomic<DWORD_PTR> g_initial_proc_mask{0};
static std::atomic<DWORD_PTR> g_engine_pin_mask{0};

DWORD_PTR SetThreadAffinityMask(HANDLE, DWORD_PTR mask) {
    if (!mask) return 0;
    cpu_set_t old_set;
    CPU_ZERO(&old_set);
    DWORD_PTR old_mask = 0;
    if (pthread_getaffinity_np(pthread_self(), sizeof(old_set), &old_set) == 0) {
        for (int i = 0; i < 64; ++i) if (CPU_ISSET(i, &old_set)) old_mask |= (1ull << i);
    }
    if (old_mask && (old_mask & (old_mask - 1)) != 0) {
        DWORD_PTR expected = 0;
        g_initial_proc_mask.compare_exchange_strong(expected, old_mask, std::memory_order_relaxed);
    }
    if ((mask & (mask - 1)) == 0 && old_mask && (old_mask & (old_mask - 1)) != 0) {
        DWORD_PTR expected = 0;
        g_engine_pin_mask.compare_exchange_strong(expected, mask, std::memory_order_relaxed);
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < 64; ++i) if ((mask >> i) & 1ull) CPU_SET(i, &set);
    pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
    return old_mask ? old_mask : mask;
}

void nc_platform_unpin_thread() {
    DWORD_PTR m = g_initial_proc_mask.load(std::memory_order_relaxed);
    if (!m) {
        DWORD_PTR sysm = 0;
        GetProcessAffinityMask(GetCurrentProcess(), &m, &sysm);
        if (!m || (m & (m - 1)) == 0) m = sysm;
    }
    // Keep CPU 0 free for OS/GPU IRQs and keep the engine's pinned core free for CUDA dispatch
    if (__builtin_popcountll((unsigned long long)m) >= 4) {
        DWORD_PTR filtered = m & ~1ull;
        DWORD_PTR eng = g_engine_pin_mask.load(std::memory_order_relaxed);
        if (eng && __builtin_popcountll((unsigned long long)(filtered & ~eng)) >= 2) {
            filtered &= ~eng;
        }
        if (filtered) m = filtered;
    }
    if (!m) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < 64; ++i) if ((m >> i) & 1ull) CPU_SET(i, &set);
    pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
}

bool nc_platform_replace_file(const std::string& from, const std::string& to) {
    return std::rename(from.c_str(), to.c_str()) == 0;
}
BOOL SetThreadPriority(HANDLE, int) { return TRUE; }

// Logical CPUs of the efficiency cores of a hybrid Intel processor ("16-27"), 0 on every other processor.
static DWORD_PTR efficiency_cpu_mask() {
    std::ifstream f("/sys/devices/cpu_atom/cpus");
    DWORD_PTR mask = 0;
    for (int a; f >> a;) {
        int b = a;
        if (f.peek() == '-') { f.get(); f >> b; }
        for (int i = a; i <= b && i < 64; ++i) mask |= 1ull << i;
        if (f.peek() == ',') f.get();
    }
    return mask;
}

BOOL GetLogicalProcessorInformationEx(LOGICAL_PROCESSOR_RELATIONSHIP rel, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX buf, DWORD* len) {
    if (!len) return FALSE;
    if (rel != RelationProcessorCore) { *len = 0; return FALSE; }
    // Group logical CPUs by physical core_id via /sys/devices/system/cpu/cpuN/topology/core_id
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu < 1) ncpu = 1;
    if (ncpu > 64) ncpu = 64;
    std::map<std::pair<int,int>, DWORD_PTR> cores;
    for (int i = 0; i < (int)ncpu; ++i) {
        int pkg = 0, cid = i;
        std::ifstream f1("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/topology/physical_package_id");
        if (f1) f1 >> pkg;
        std::ifstream f2("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/topology/core_id");
        if (f2) f2 >> cid;
        cores[{pkg, cid}] |= (1ull << i);
    }
    const DWORD entry_sz = (DWORD)sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX);
    const DWORD need = (DWORD)cores.size() * entry_sz;
    if (!buf || *len < need) {
        *len = need;
        g_last_err = ERROR_INSUFFICIENT_BUFFER;
        return FALSE;
    }
    const DWORD_PTR ecpus = efficiency_cpu_mask();
    size_t idx = 0;
    for (const auto& [k, mask] : cores) {
        auto* p = &buf[idx++];
        memset(p, 0, sizeof(*p));
        p->Relationship = RelationProcessorCore;
        p->Size = entry_sz;
        p->Processor.GroupCount = 1;
        p->Processor.GroupMask[0].Group = 0;
        p->Processor.GroupMask[0].Mask = mask;
        p->Processor.EfficiencyClass = ecpus && !(mask & ecpus) ? 1 : 0;   // higher = more performant
    }
    *len = need;
    return TRUE;
}

BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX* st) {
    if (!st) return FALSE;
    memset(st, 0, sizeof(*st));
    st->dwLength = sizeof(*st);
    uint64_t total_kb = 0, avail_kb = 0, swap_tot = 0, swap_free = 0;
    std::ifstream f("/proc/meminfo");
    std::string k; uint64_t v; std::string unit;
    while (f >> k >> v) {
        std::getline(f, unit);
        if (k == "MemTotal:") total_kb = v;
        else if (k == "MemAvailable:") avail_kb = v;
        else if (k == "SwapTotal:") swap_tot = v;
        else if (k == "SwapFree:") swap_free = v;
    }
    st->ullTotalPhys = total_kb * 1024ull;
    st->ullAvailPhys = avail_kb * 1024ull;
    st->ullTotalPageFile = (total_kb + swap_tot) * 1024ull;
    st->ullAvailPageFile = (avail_kb + swap_free) * 1024ull;
    st->ullTotalVirtual = 128ull << 40;
    st->ullAvailVirtual = 128ull << 40;
    st->dwMemoryLoad = total_kb ? (DWORD)(100ull * (total_kb - avail_kb) / total_kb) : 0;
    return TRUE;
}

BOOL GetProcessMemoryInfo(HANDLE, PROCESS_MEMORY_COUNTERS* p, DWORD cb) {
    if (!p || cb < sizeof(PROCESS_MEMORY_COUNTERS)) return FALSE;
    memset(p, 0, cb);
    p->cb = cb;
    uint64_t rss_kb = 0, peak_kb = 0;
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("VmRSS:", 0) == 0) sscanf(line.c_str() + 6, "%llu", (unsigned long long*)&rss_kb);
        else if (line.rfind("VmHWM:", 0) == 0) sscanf(line.c_str() + 6, "%llu", (unsigned long long*)&peak_kb);
    }
    p->WorkingSetSize = rss_kb * 1024ull;
    p->PeakWorkingSetSize = peak_kb * 1024ull;
    p->PagefileUsage = rss_kb * 1024ull;
    if (cb >= sizeof(PROCESS_MEMORY_COUNTERS_EX)) {
        reinterpret_cast<PROCESS_MEMORY_COUNTERS_EX*>(p)->PrivateUsage = rss_kb * 1024ull;
    }
    return TRUE;
}

LPVOID VirtualAlloc(LPVOID, SIZE_T size, DWORD, DWORD) {
    if (size == 0) size = 4096;
    size_t aligned = (size + 4095ull) & ~4095ull;
    void* p = mmap(nullptr, aligned, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { g_last_err = ERROR_NOT_ENOUGH_MEMORY; return nullptr; }
    if (aligned >= (2ull << 20)) madvise(p, aligned, MADV_HUGEPAGE);
    std::lock_guard<std::mutex> lk(g_vm_mu);
    g_vm_sizes[p] = aligned;
    return p;
}
BOOL VirtualFree(LPVOID addr, SIZE_T size, DWORD) {
    if (!addr) return TRUE;
    size_t sz = size;
    {
        std::lock_guard<std::mutex> lk(g_vm_mu);
        auto it = g_vm_sizes.find(addr);
        if (it != g_vm_sizes.end()) { sz = it->second; g_vm_sizes.erase(it); }
    }
    if (sz == 0) return TRUE;
    return munmap(addr, sz) == 0 ? TRUE : FALSE;
}
BOOL VirtualLock(LPVOID addr, SIZE_T size) {
    if (addr && size > 0) {
        madvise(addr, size, MADV_WILLNEED);
        mlock(addr, size);
    }
    return TRUE; // don't fail if RLIMIT_MEMLOCK is low
}
BOOL VirtualUnlock(LPVOID addr, SIZE_T size) {
    munlock(addr, size);
    return TRUE;
}

int MultiByteToWideChar(UINT, DWORD, LPCSTR src, int src_len, LPWSTR dst, int dst_len) {
    if (!src) return 0;
    std::wstring w = u8_to_w(src, src_len);
    int need = (int)w.size() + (src_len < 0 ? 1 : 0);
    if (dst_len == 0) return need;
    if (dst_len < need) { g_last_err = ERROR_INSUFFICIENT_BUFFER; return 0; }
    memcpy(dst, w.data(), w.size() * sizeof(wchar_t));
    if (src_len < 0) dst[w.size()] = L'\0';
    return need;
}

int WideCharToMultiByte(UINT, DWORD, LPCWSTR src, int src_len, LPSTR dst, int dst_len, LPCSTR, BOOL*) {
    if (!src) return 0;
    std::string u = w_to_u8(src, src_len);
    int need = (int)u.size() + (src_len < 0 ? 1 : 0);
    if (dst_len == 0) return need;
    if (dst_len < need) { g_last_err = ERROR_INSUFFICIENT_BUFFER; return 0; }
    memcpy(dst, u.data(), u.size());
    if (src_len < 0) dst[u.size()] = '\0';
    return need;
}

DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD len) {
    std::string k = w_to_u8(name);
    const char* v = getenv(k.c_str());
    if (!v) { g_last_err = ERROR_FILE_NOT_FOUND; return 0; }
    std::wstring w = u8_to_w(v);
    if (w.size() + 1 > len) return (DWORD)(w.size() + 1);
    memcpy(buf, w.data(), w.size() * sizeof(wchar_t));
    buf[w.size()] = L'\0';
    return (DWORD)w.size();
}
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR val) {
    std::string k = w_to_u8(name);
    if (!val) { unsetenv(k.c_str()); return TRUE; }
    std::string v = w_to_u8(val);
    return setenv(k.c_str(), v.c_str(), 1) == 0 ? TRUE : FALSE;
}
int _wputenv_s(LPCWSTR name, LPCWSTR val) {
    return SetEnvironmentVariableW(name, val) ? 0 : -1;
}

DWORD GetCurrentDirectoryW(DWORD len, LPWSTR buf) {
    char tmp[PATH_MAX];
    if (!getcwd(tmp, sizeof(tmp))) return 0;
    std::wstring w = u8_to_w(tmp);
    if (!buf || len == 0 || w.size() + 1 > len) return (DWORD)(w.size() + 1);
    memcpy(buf, w.data(), w.size() * sizeof(wchar_t));
    buf[w.size()] = L'\0';
    return (DWORD)w.size();
}
BOOL SetCurrentDirectoryW(LPCWSTR path) {
    std::string p = norm_path_w(path);
    return chdir(p.c_str()) == 0 ? TRUE : FALSE;
}
DWORD GetFullPathNameW(LPCWSTR path, DWORD len, LPWSTR buf, LPWSTR* file_part) {
    std::string p = norm_path_w(path);
    std::string abs;
    if (!p.empty() && p[0] == '/') abs = p;
    else {
        char cwd[PATH_MAX];
        abs = (getcwd(cwd, sizeof(cwd)) ? std::string(cwd) : std::string()) + "/" + p;
    }
    char rp[PATH_MAX];
    if (realpath(abs.c_str(), rp)) abs = rp;
    std::wstring w = u8_to_w(abs.c_str());
    if (!buf || len == 0 || w.size() + 1 > len) return (DWORD)(w.size() + 1);
    memcpy(buf, w.data(), w.size() * sizeof(wchar_t));
    buf[w.size()] = L'\0';
    if (file_part) {
        wchar_t* slash = wcsrchr(buf, L'/');
        *file_part = slash ? slash + 1 : buf;
    }
    return (DWORD)w.size();
}

DWORD GetModuleFileNameA(HMODULE, LPSTR buf, DWORD len) {
    ssize_t n = readlink("/proc/self/exe", buf, len > 0 ? len - 1 : 0);
    if (n < 0) return 0;
    buf[n] = '\0';
    return (DWORD)n;
}
DWORD GetModuleFileNameW(HMODULE, LPWSTR buf, DWORD len) {
    char tmp[PATH_MAX];
    DWORD n = GetModuleFileNameA(nullptr, tmp, sizeof(tmp));
    if (!n) return 0;
    std::wstring w = u8_to_w(tmp, (int)n);
    DWORD cp = (DWORD)std::min<size_t>(w.size(), len ? len - 1 : 0);
    memcpy(buf, w.data(), cp * sizeof(wchar_t));
    if (len) buf[cp] = L'\0';
    return cp;
}

static std::wstring g_cmdline;
LPWSTR GetCommandLineW() {
    if (g_cmdline.empty()) {
        std::ifstream f("/proc/self/cmdline", std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(f)), {});
        std::string out;
        size_t i = 0;
        while (i < raw.size()) {
            size_t j = raw.find('\0', i);
            if (j == std::string::npos) j = raw.size();
            if (!out.empty()) out.push_back(' ');
            out.push_back('"');
            out.append(raw, i, j - i);
            out.push_back('"');
            i = j + 1;
        }
        g_cmdline = u8_to_w(out.c_str());
    }
    return g_cmdline.data();
}
LPWSTR* CommandLineToArgvW(LPCWSTR, int* num_args) {
    std::ifstream f("/proc/self/cmdline", std::ios::binary);
    std::string raw((std::istreambuf_iterator<char>(f)), {});
    std::vector<std::wstring> args;
    size_t i = 0;
    while (i < raw.size()) {
        size_t j = raw.find('\0', i);
        if (j == std::string::npos) j = raw.size();
        args.push_back(u8_to_w(raw.c_str() + i, (int)(j - i)));
        i = j + 1;
    }
    if (num_args) *num_args = (int)args.size();
    size_t ptr_bytes = (args.size() + 1) * sizeof(LPWSTR);
    size_t str_chars = 0;
    for (auto& a : args) str_chars += a.size() + 1;
    uint8_t* mem = (uint8_t*)malloc(ptr_bytes + str_chars * sizeof(wchar_t));
    LPWSTR* arr = (LPWSTR*)mem;
    wchar_t* cur = (wchar_t*)(mem + ptr_bytes);
    for (size_t k = 0; k < args.size(); ++k) {
        arr[k] = cur;
        memcpy(cur, args[k].data(), args[k].size() * sizeof(wchar_t));
        cur[args[k].size()] = L'\0';
        cur += args[k].size() + 1;
    }
    arr[args.size()] = nullptr;
    return arr;
}
void LocalFree(void* p) { free(p); }

DWORD GetFileAttributesW(LPCWSTR path) {
    std::string p = norm_path_w(path);
    struct stat st{};
    if (stat(p.c_str(), &st) != 0) { g_last_err = errno_to_win32(errno); return INVALID_FILE_ATTRIBUTES; }
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES) {
    std::string p = norm_path_w(path);
    if (mkdir(p.c_str(), 0755) == 0) return TRUE;
    g_last_err = errno_to_win32(errno);
    return FALSE;
}
BOOL DeleteFileA(LPCSTR path) {
    std::string p = norm_path_u8(path ? path : "");
    if (unlink(p.c_str()) == 0) return TRUE;
    g_last_err = errno_to_win32(errno);
    return FALSE;
}
BOOL DeleteFileW(LPCWSTR path) { return DeleteFileA(norm_path_w(path).c_str()); }
BOOL MoveFileExW(LPCWSTR src, LPCWSTR dst, DWORD) {
    std::string s = norm_path_w(src), d = norm_path_w(dst);
    if (rename(s.c_str(), d.c_str()) == 0) return TRUE;
    g_last_err = errno_to_win32(errno);
    return FALSE;
}
BOOL GetDiskFreeSpaceExW(LPCWSTR dir, ULARGE_INTEGER* free_avail, ULARGE_INTEGER* total, ULARGE_INTEGER* total_free) {
    std::string p = norm_path_w(dir);
    struct statvfs sv{};
    if (statvfs(p.empty() ? "." : p.c_str(), &sv) != 0) { g_last_err = errno_to_win32(errno); return FALSE; }
    if (free_avail) free_avail->QuadPart = (ULONGLONG)sv.f_bavail * sv.f_frsize;
    if (total) total->QuadPart = (ULONGLONG)sv.f_blocks * sv.f_frsize;
    if (total_free) total_free->QuadPart = (ULONGLONG)sv.f_bfree * sv.f_frsize;
    return TRUE;
}

static HANDLE find_impl(const std::string& pat_in) {
    std::string pat = norm_path_u8(pat_in);
    size_t slash = pat.rfind('/');
    std::string dir = (slash == std::string::npos) ? "." : pat.substr(0, slash ? slash : 1);
    std::string mask = (slash == std::string::npos) ? pat : pat.substr(slash + 1);
    DIR* d = opendir(dir.c_str());
    if (!d) { g_last_err = errno_to_win32(errno); return INVALID_HANDLE_VALUE; }
    auto* h = new WinHandle(HandleKind::Find);
    h->find_dir = dir;
    while (struct dirent* e = readdir(d)) {
        if (fnmatch(mask.c_str(), e->d_name, 0) == 0) h->find_items.push_back(e->d_name);
    }
    closedir(d);
    std::sort(h->find_items.begin(), h->find_items.end());
    if (h->find_items.empty()) { delete h; g_last_err = ERROR_FILE_NOT_FOUND; return INVALID_HANDLE_VALUE; }
    return h;
}
static void fill_find_a(WinHandle* h, WIN32_FIND_DATAA* fd) {
    memset(fd, 0, sizeof(*fd));
    const std::string& nm = h->find_items[h->find_idx];
    strncpy(fd->cFileName, nm.c_str(), MAX_PATH - 1);
    struct stat st{};
    if (stat((h->find_dir + "/" + nm).c_str(), &st) == 0) {
        fd->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        fd->nFileSizeLow = (DWORD)(st.st_size & 0xFFFFFFFFull);
        fd->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
    }
}
static void fill_find_w(WinHandle* h, WIN32_FIND_DATAW* fd) {
    memset(fd, 0, sizeof(*fd));
    const std::string& nm = h->find_items[h->find_idx];
    std::wstring w = u8_to_w(nm.c_str());
    size_t cp = std::min<size_t>(w.size(), MAX_PATH - 1);
    memcpy(fd->cFileName, w.data(), cp * sizeof(wchar_t));
    fd->cFileName[cp] = L'\0';
    struct stat st{};
    if (stat((h->find_dir + "/" + nm).c_str(), &st) == 0) {
        fd->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        fd->nFileSizeLow = (DWORD)(st.st_size & 0xFFFFFFFFull);
        fd->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
    }
}
HANDLE FindFirstFileA(LPCSTR pat, WIN32_FIND_DATAA* fd) {
    HANDLE h = find_impl(pat ? pat : "");
    if (h == INVALID_HANDLE_VALUE) return h;
    fill_find_a((WinHandle*)h, fd);
    ((WinHandle*)h)->find_idx = 1;
    return h;
}
BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA* fd) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh->find_idx >= wh->find_items.size()) return FALSE;
    fill_find_a(wh, fd);
    wh->find_idx++;
    return TRUE;
}
HANDLE FindFirstFileW(LPCWSTR pat, WIN32_FIND_DATAW* fd) {
    HANDLE h = find_impl(norm_path_w(pat));
    if (h == INVALID_HANDLE_VALUE) return h;
    fill_find_w((WinHandle*)h, fd);
    ((WinHandle*)h)->find_idx = 1;
    return h;
}
BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW* fd) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh->find_idx >= wh->find_items.size()) return FALSE;
    fill_find_w(wh, fd);
    wh->find_idx++;
    return TRUE;
}
BOOL FindClose(HANDLE h) {
    if (h && h != INVALID_HANDLE_VALUE) delete (WinHandle*)h;
    return TRUE;
}

HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD, LPSECURITY_ATTRIBUTES, DWORD disp, DWORD flags, HANDLE) {
    std::string p = norm_path_w(path);
    int oflags = 0;
    if ((access & GENERIC_READ) && (access & GENERIC_WRITE)) oflags |= O_RDWR;
    else if (access & GENERIC_WRITE) oflags |= O_WRONLY;
    else oflags |= O_RDONLY;
    switch (disp) {
    case CREATE_NEW: oflags |= O_CREAT | O_EXCL; break;
    case CREATE_ALWAYS: oflags |= O_CREAT | O_TRUNC; break;
    case OPEN_ALWAYS: oflags |= O_CREAT; break;
    case TRUNCATE_EXISTING: oflags |= O_TRUNC; break;
    case OPEN_EXISTING: default: break;
    }
    bool want_direct = (flags & FILE_FLAG_NO_BUFFERING) != 0;
    int fd = -1, fd_buf = -1;
    if (want_direct) {
        fd = open(p.c_str(), oflags | O_DIRECT, 0644);
        if (fd < 0) fd = open(p.c_str(), oflags, 0644);
        else {
            // Also keep a buffered fd for fallback if an unaligned read ever occurs
            int bflags = oflags & ~(O_CREAT | O_TRUNC | O_EXCL);
            fd_buf = open(p.c_str(), bflags, 0644);
        }
    } else {
        fd = open(p.c_str(), oflags, 0644);
    }
    if (fd < 0) { g_last_err = errno_to_win32(errno); return INVALID_HANDLE_VALUE; }
    auto* h = new WinHandle(HandleKind::File);
    h->fd = fd;
    h->fd_buf = fd_buf;
    h->path = p;
    h->direct = want_direct;
    h->overlapped = (flags & FILE_FLAG_OVERLAPPED) != 0;
    h->delete_on_close = (flags & FILE_FLAG_DELETE_ON_CLOSE) != 0;
    return h;
}

BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER* sz) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh == INVALID_HANDLE_VALUE || wh->kind != HandleKind::File) return FALSE;
    struct stat st{};
    if (fstat(wh->fd, &st) != 0) { g_last_err = errno_to_win32(errno); return FALSE; }
    sz->QuadPart = (LONGLONG)st.st_size;
    return TRUE;
}
BOOL GetFileInformationByHandleEx(HANDLE, FILE_INFO_BY_HANDLE_CLASS cls, LPVOID info, DWORD len) {
    if (cls == FileStorageInfo && info && len >= sizeof(FILE_STORAGE_INFO)) {
        auto* si = (FILE_STORAGE_INFO*)info;
        memset(si, 0, sizeof(*si));
        si->LogicalBytesPerSector = 4096;
        si->PhysicalBytesPerSectorForAtomicity = 4096;
        si->PhysicalBytesPerSectorForPerformance = 4096;
        si->FileSystemEffectivePhysicalBytesPerSectorForAtomicity = 4096;
        return TRUE;
    }
    return FALSE;
}
BOOL SetFileInformationByHandle(HANDLE h, FILE_INFO_BY_HANDLE_CLASS cls, LPVOID info, DWORD len) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh == INVALID_HANDLE_VALUE || wh->kind != HandleKind::File) return FALSE;
    if (cls == FileEndOfFileInfo && info && len >= sizeof(FILE_END_OF_FILE_INFO)) {
        auto* eof = (FILE_END_OF_FILE_INFO*)info;
        return ftruncate(wh->fd, (off_t)eof->EndOfFile.QuadPart) == 0 ? TRUE : FALSE;
    }
    if (cls == FileIoPriorityHintInfo) return TRUE;
    return FALSE;
}
BOOL FlushFileBuffers(HANDLE h) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh == INVALID_HANDLE_VALUE || wh->kind != HandleKind::File) return FALSE;
    return fsync(wh->fd) == 0 ? TRUE : FALSE;
}

BOOL ReadFile(HANDLE h, LPVOID buf, DWORD len, LPDWORD got, LPOVERLAPPED ov) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh == INVALID_HANDLE_VALUE || wh->kind != HandleKind::File) { g_last_err = ERROR_INVALID_HANDLE; return FALSE; }
    if (!ov) {
        ssize_t r = read(wh->fd, buf, len);
        if (r < 0) { g_last_err = errno_to_win32(errno); return FALSE; }
        if (got) *got = (DWORD)r;
        return TRUE;
    }
    uint64_t off = ((uint64_t)ov->OffsetHigh << 32) | (uint64_t)ov->Offset;
    // Synchronous handle with OVERLAPPED passed only to supply a positional file offset (Win32 pread semantics)
    if (!wh->overlapped) {
        uint8_t* dst = (uint8_t*)buf;
        DWORD total = 0;
        int cur_fd = wh->fd;
        while (total < len) {
            ssize_t r = pread(cur_fd, dst + total, (size_t)(len - total), (off_t)(off + total));
            if (r < 0) {
                if (errno == EINTR) continue;
                if (errno == EINVAL && cur_fd == wh->fd && wh->fd_buf >= 0) {
                    cur_fd = wh->fd_buf;
                    continue;
                }
                DWORD err = errno_to_win32(errno);
                ov->Internal = err;
                ov->InternalHigh = total;
                if (got) *got = total;
                g_last_err = err;
                return FALSE;
            }
            if (r == 0) break;
            total += (DWORD)r;
        }
        ov->Internal = (total == 0 && len > 0) ? ERROR_HANDLE_EOF : ERROR_SUCCESS;
        ov->InternalHigh = total;
        if (got) *got = total;
        if (total == 0 && len > 0) { g_last_err = ERROR_HANDLE_EOF; return FALSE; }
        g_last_err = ERROR_SUCCESS;
        return TRUE;
    }
    uintptr_t raw_ev = (uintptr_t)ov->hEvent;
    bool skip_iocp = (raw_ev & 1u) != 0;
    WinHandle* ev = (WinHandle*)(raw_ev & ~(uintptr_t)1u);
    if (ev) {
        std::lock_guard<std::mutex> lk(g_wait_mu);
        ev->signaled = false;
    }
    WinHandle* iocp = (!skip_iocp && wh->iocp) ? wh->iocp : nullptr;
    if (!iocp) ov_begin(ov);
    else { ov->Internal = ERROR_IO_PENDING; ov->InternalHigh = 0; }
    auto* op = new IoOp{};
    op->fd = wh->fd;
    op->fd_buf = wh->fd_buf;
    op->is_write = false;
    op->buf = buf;
    op->len = len;
    op->off = off;
    op->done_bytes = 0;
    op->ov = ov;
    op->iocp = iocp;
    op->key = wh->iocp_key;
    op->ev = ev;
    op->used_buf_fallback = false;
    g_io_engine.submit(op);
    g_last_err = ERROR_IO_PENDING;
    return FALSE;
}

BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD len, LPDWORD written, LPOVERLAPPED ov) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh == INVALID_HANDLE_VALUE || wh->kind != HandleKind::File) { g_last_err = ERROR_INVALID_HANDLE; return FALSE; }
    if (!ov) {
        ssize_t r = write(wh->fd, buf, len);
        if (r < 0) { g_last_err = errno_to_win32(errno); return FALSE; }
        if (written) *written = (DWORD)r;
        return TRUE;
    }
    uint64_t off = ((uint64_t)ov->OffsetHigh << 32) | (uint64_t)ov->Offset;
    // Synchronous handle with OVERLAPPED passed only to supply a positional file offset (Win32 pwrite semantics)
    if (!wh->overlapped) {
        const uint8_t* src = (const uint8_t*)buf;
        DWORD total = 0;
        int cur_fd = wh->fd;
        while (total < len) {
            ssize_t r = pwrite(cur_fd, src + total, (size_t)(len - total), (off_t)(off + total));
            if (r < 0) {
                if (errno == EINTR) continue;
                if (errno == EINVAL && cur_fd == wh->fd && wh->fd_buf >= 0) {
                    cur_fd = wh->fd_buf;
                    continue;
                }
                DWORD err = errno_to_win32(errno);
                ov->Internal = err;
                ov->InternalHigh = total;
                if (written) *written = total;
                g_last_err = err;
                return FALSE;
            }
            if (r == 0) break;
            total += (DWORD)r;
        }
        ov->Internal = ERROR_SUCCESS;
        ov->InternalHigh = total;
        if (written) *written = total;
        g_last_err = ERROR_SUCCESS;
        return TRUE;
    }
    uintptr_t raw_ev = (uintptr_t)ov->hEvent;
    bool skip_iocp = (raw_ev & 1u) != 0;
    WinHandle* ev = (WinHandle*)(raw_ev & ~(uintptr_t)1u);
    if (ev) {
        std::lock_guard<std::mutex> lk(g_wait_mu);
        ev->signaled = false;
    }
    WinHandle* iocp = (!skip_iocp && wh->iocp) ? wh->iocp : nullptr;
    if (!iocp) ov_begin(ov);
    else { ov->Internal = ERROR_IO_PENDING; ov->InternalHigh = 0; }
    auto* op = new IoOp{};
    op->fd = wh->fd;
    op->fd_buf = wh->fd_buf;
    op->is_write = true;
    op->buf = const_cast<void*>(buf);
    op->len = len;
    op->off = off;
    op->done_bytes = 0;
    op->ov = ov;
    op->iocp = iocp;
    op->key = wh->iocp_key;
    op->ev = ev;
    op->used_buf_fallback = false;
    g_io_engine.submit(op);
    g_last_err = ERROR_IO_PENDING;
    return FALSE;
}

BOOL GetOverlappedResult(HANDLE, LPOVERLAPPED ov, LPDWORD got, BOOL wait) {
    std::shared_ptr<OvState> st;
    {
        std::lock_guard<std::mutex> lk(g_ov_mu);
        auto it = g_ov_map.find(ov);
        if (it != g_ov_map.end()) st = it->second;
    }
    if (!st) {
        if (got) *got = (DWORD)ov->InternalHigh;
        g_last_err = (DWORD)ov->Internal;
        return g_last_err == ERROR_SUCCESS ? TRUE : FALSE;
    }
    std::unique_lock<std::mutex> lk(st->mu);
    if (!st->done) {
        if (!wait) { g_last_err = ERROR_IO_INCOMPLETE; return FALSE; }
        st->cv.wait(lk, [&] { return st->done; });
    }
    if (got) *got = st->bytes;
    g_last_err = st->err;
    bool ok = (st->err == ERROR_SUCCESS);
    lk.unlock();
    {
        std::lock_guard<std::mutex> lk2(g_ov_mu);
        g_ov_map.erase(ov);
    }
    return ok ? TRUE : FALSE;
}

BOOL CancelIoEx(HANDLE, LPOVERLAPPED) { return TRUE; }

BOOL CloseHandle(HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE) return TRUE;
    auto* wh = (WinHandle*)h;
    if (wh->kind == HandleKind::File) {
        int fd = wh->fd;
        int fd_buf = wh->fd_buf;
        wh->fd = -1;
        wh->fd_buf = -1;
        if (fd >= 0) close(fd);
        if (fd_buf >= 0) close(fd_buf);
        if (wh->delete_on_close && !wh->path.empty()) unlink(wh->path.c_str());
    }
    delete wh;
    return TRUE;
}

HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manual_reset, BOOL init_state, LPCWSTR) {
    auto* h = new WinHandle(HandleKind::Event);
    h->manual_reset = manual_reset != 0;
    h->signaled = init_state != 0;
    return h;
}
BOOL SetEvent(HANDLE h) {
    if (!h) return FALSE;
    {
        std::lock_guard<std::mutex> lk(g_wait_mu);
        ((WinHandle*)h)->signaled = true;
    }
    g_wait_cv.notify_all();
    return TRUE;
}
BOOL ResetEvent(HANDLE h) {
    if (!h) return FALSE;
    std::lock_guard<std::mutex> lk(g_wait_mu);
    ((WinHandle*)h)->signaled = false;
    return TRUE;
}

HANDLE CreateSemaphoreW(LPSECURITY_ATTRIBUTES, LONG init_cnt, LONG max_cnt, LPCWSTR) {
    auto* h = new WinHandle(HandleKind::Semaphore);
    h->sem_count = init_cnt;
    h->sem_max = max_cnt;
    return h;
}
BOOL ReleaseSemaphore(HANDLE h, LONG rel_cnt, PLONG prev_cnt) {
    if (!h) return FALSE;
    {
        std::lock_guard<std::mutex> lk(g_wait_mu);
        auto* wh = (WinHandle*)h;
        if (prev_cnt) *prev_cnt = wh->sem_count;
        wh->sem_count = std::min(wh->sem_max, wh->sem_count + (int)rel_cnt);
    }
    g_wait_cv.notify_all();
    return TRUE;
}

HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD) {
    return new WinHandle(HandleKind::Timer);
}
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG, void*, void*, BOOL) {
    if (!h || !due) return FALSE;
    auto* wh = (WinHandle*)h;
    int64_t rel_100ns = (due->QuadPart < 0) ? -due->QuadPart : 0;
    {
        std::lock_guard<std::mutex> lk(g_wait_mu);
        wh->timer_armed = true;
        wh->timer_due = std::chrono::steady_clock::now() + std::chrono::nanoseconds(rel_100ns * 100LL);
    }
    g_wait_cv.notify_all();
    return TRUE;
}

static bool handle_ready_locked(WinHandle* wh, std::chrono::steady_clock::time_point now) {
    if (wh->kind == HandleKind::Event) return wh->signaled;
    if (wh->kind == HandleKind::Semaphore) return wh->sem_count > 0;
    if (wh->kind == HandleKind::Timer) return wh->timer_armed && now >= wh->timer_due;
    return true;
}
static void handle_consume_locked(WinHandle* wh) {
    if (wh->kind == HandleKind::Event && !wh->manual_reset) wh->signaled = false;
    else if (wh->kind == HandleKind::Semaphore) wh->sem_count--;
    else if (wh->kind == HandleKind::Timer) wh->timer_armed = false;
}

DWORD WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL wait_all, DWORD ms) {
    if (count == 0 || !handles) return WAIT_FAILED;
    std::unique_lock<std::mutex> lk(g_wait_mu);
    auto has_deadline = (ms != INFINITE);
    auto deadline = has_deadline ? std::chrono::steady_clock::now() + std::chrono::milliseconds(ms)
                                 : std::chrono::steady_clock::time_point::max();
    for (;;) {
        auto now = std::chrono::steady_clock::now();
        if (wait_all) {
            bool all = true;
            for (DWORD i = 0; i < count; ++i)
                if (!handle_ready_locked((WinHandle*)handles[i], now)) { all = false; break; }
            if (all) {
                for (DWORD i = 0; i < count; ++i) handle_consume_locked((WinHandle*)handles[i]);
                return WAIT_OBJECT_0;
            }
        } else {
            for (DWORD i = 0; i < count; ++i) {
                if (handle_ready_locked((WinHandle*)handles[i], now)) {
                    handle_consume_locked((WinHandle*)handles[i]);
                    return WAIT_OBJECT_0 + i;
                }
            }
        }
        if (has_deadline && now >= deadline) return WAIT_TIMEOUT;
        // Also respect earliest armed waitable timer
        auto wake = deadline;
        for (DWORD i = 0; i < count; ++i) {
            auto* wh = (WinHandle*)handles[i];
            if (wh->kind == HandleKind::Timer && wh->timer_armed && wh->timer_due < wake) wake = wh->timer_due;
        }
        if (wake == std::chrono::steady_clock::time_point::max()) g_wait_cv.wait(lk);
        else g_wait_cv.wait_until(lk, wake);
    }
}
DWORD WaitForSingleObject(HANDLE h, DWORD ms) { return WaitForMultipleObjects(1, &h, FALSE, ms); }

HANDLE CreateIoCompletionPort(HANDLE file, HANDLE existing_port, ULONG_PTR key, DWORD) {
    WinHandle* port = existing_port ? (WinHandle*)existing_port : new WinHandle(HandleKind::Iocp);
    if (file && file != INVALID_HANDLE_VALUE) {
        auto* f = (WinHandle*)file;
        f->iocp = port;
        f->iocp_key = key;
    }
    return port;
}
BOOL PostQueuedCompletionStatus(HANDLE port, DWORD bytes, ULONG_PTR key, LPOVERLAPPED ov) {
    if (!port) return FALSE;
    auto* p = (WinHandle*)port;
    {
        std::lock_guard<std::mutex> lk(p->iocp_mu);
        p->iocp_q.push_back({bytes, key, ov, ERROR_SUCCESS});
    }
    p->iocp_cv.notify_one();
    return TRUE;
}
BOOL GetQueuedCompletionStatus(HANDLE port, LPDWORD bytes, ULONG_PTR* key, LPOVERLAPPED* ov, DWORD ms) {
    if (!port) return FALSE;
    auto* p = (WinHandle*)port;
    std::unique_lock<std::mutex> lk(p->iocp_mu);
    if (p->iocp_q.empty()) {
        if (ms == 0) {
            if (ov) *ov = nullptr;
            g_last_err = WAIT_TIMEOUT;
            return FALSE;
        }
        if (ms == INFINITE) p->iocp_cv.wait(lk, [&] { return !p->iocp_q.empty(); });
        else {
            if (!p->iocp_cv.wait_for(lk, std::chrono::milliseconds(ms), [&] { return !p->iocp_q.empty(); })) {
                if (ov) *ov = nullptr;
                g_last_err = WAIT_TIMEOUT;
                return FALSE;
            }
        }
    }
    IocpPacket pkt = p->iocp_q.front();
    p->iocp_q.pop_front();
    lk.unlock();
    if (bytes) *bytes = pkt.bytes;
    if (key) *key = pkt.key;
    if (ov) *ov = pkt.ov;
    g_last_err = pkt.err;
    return pkt.err == ERROR_SUCCESS ? TRUE : FALSE;
}

// BCrypt SHA-256
NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE* out, LPCWSTR, LPCWSTR, ULONG) {
    if (out) *out = (void*)1;
    return 0;
}
NTSTATUS BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE, ULONG) { return 0; }
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE, BCRYPT_HASH_HANDLE* out, BYTE*, ULONG, BYTE*, ULONG, ULONG) {
    *out = new Sha256();
    return 0;
}
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE h, BYTE* input, ULONG len, ULONG) {
    ((Sha256*)h)->update(input, len);
    return 0;
}
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE h, BYTE* out, ULONG len, ULONG) {
    uint8_t digest[32];
    ((Sha256*)h)->finish(digest);
    memcpy(out, digest, std::min<size_t>(32, len));
    return 0;
}
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE h) {
    delete (Sha256*)h;
    return 0;
}

FILE* _wfopen(LPCWSTR path, LPCWSTR mode) {
    std::string p = norm_path_w(path);
    std::string m = w_to_u8(mode);
    return fopen(p.c_str(), m.c_str());
}
int _wcsicmp(LPCWSTR a, LPCWSTR b) {
    if (!a || !b) return a == b ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        wint_t ca = towlower((wint_t)*a++);
        wint_t cb = towlower((wint_t)*b++);
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    return *a == *b ? 0 : (*a < *b ? -1 : 1);
}
int _putenv_s(LPCSTR name, LPCSTR val) {
    if (!name) return -1;
    if (!val || !*val) { unsetenv(name); return 0; }
    return setenv(name, val, 1) == 0 ? 0 : -1;
}
BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR val) {
    if (!name) return FALSE;
    if (!val) { unsetenv(name); return TRUE; }
    return setenv(name, val, 1) == 0 ? TRUE : FALSE;
}
DWORD FormatMessageA(DWORD, LPCVOID, DWORD msg_id, DWORD, LPSTR buf, DWORD size, void*) {
    if (!buf || size == 0) return 0;
    int n = snprintf(buf, size, "error %u", (unsigned)msg_id);
    return n > 0 ? (DWORD)std::min<int>(n, (int)size - 1) : 0;
}
DWORD ExpandEnvironmentStringsW(LPCWSTR src, LPWSTR dst, DWORD size) {
    if (!src) return 0;
    std::wstring s(src);
    if (!dst || size == 0 || s.size() + 1 > size) return (DWORD)(s.size() + 1);
    memcpy(dst, s.data(), s.size() * sizeof(wchar_t));
    dst[s.size()] = L'\0';
    return (DWORD)(s.size() + 1);
}
BOOL RemoveDirectoryW(LPCWSTR path) {
    std::string p = norm_path_w(path);
    if (rmdir(p.c_str()) == 0) return TRUE;
    g_last_err = errno_to_win32(errno);
    return FALSE;
}
BOOL MoveFileW(LPCWSTR src, LPCWSTR dst) {
    return MoveFileExW(src, dst, 0);
}
BOOL CopyFileW(LPCWSTR src, LPCWSTR dst, BOOL fail_if_exists) {
    std::string s = norm_path_w(src), d = norm_path_w(dst);
    if (fail_if_exists && access(d.c_str(), F_OK) == 0) { g_last_err = ERROR_ALREADY_EXISTS; return FALSE; }
    int in_fd = open(s.c_str(), O_RDONLY);
    if (in_fd < 0) { g_last_err = errno_to_win32(errno); return FALSE; }
    int out_fd = open(d.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) { close(in_fd); g_last_err = errno_to_win32(errno); return FALSE; }
    char buf[65536];
    ssize_t r;
    bool ok = true;
    while ((r = read(in_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(out_fd, buf + off, r - off);
            if (w <= 0) { ok = false; break; }
            off += w;
        }
        if (!ok) break;
    }
    if (r < 0) ok = false;
    close(in_fd);
    close(out_fd);
    return ok ? TRUE : FALSE;
}
HANDLE ReOpenFile(HANDLE orig, DWORD access, DWORD share, DWORD flags) {
    auto* wh = (WinHandle*)orig;
    if (!wh || wh == INVALID_HANDLE_VALUE || wh->kind != HandleKind::File || wh->path.empty()) {
        g_last_err = ERROR_INVALID_HANDLE;
        return INVALID_HANDLE_VALUE;
    }
    std::wstring wp = u8_to_w(wh->path.c_str());
    return CreateFileW(wp.c_str(), access, share, nullptr, OPEN_EXISTING, flags, nullptr);
}
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, LARGE_INTEGER* new_pos, DWORD method) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh == INVALID_HANDLE_VALUE || wh->kind != HandleKind::File) { g_last_err = ERROR_INVALID_HANDLE; return FALSE; }
    int whence = SEEK_SET;
    if (method == FILE_CURRENT) whence = SEEK_CUR;
    else if (method == FILE_END) whence = SEEK_END;
    off_t p = lseek(wh->fd, (off_t)dist.QuadPart, whence);
    if (p < 0) { g_last_err = errno_to_win32(errno); return FALSE; }
    if (new_pos) new_pos->QuadPart = (LONGLONG)p;
    return TRUE;
}
BOOL SetEndOfFile(HANDLE h) {
    auto* wh = (WinHandle*)h;
    if (!wh || wh == INVALID_HANDLE_VALUE || wh->kind != HandleKind::File) { g_last_err = ERROR_INVALID_HANDLE; return FALSE; }
    off_t p = lseek(wh->fd, 0, SEEK_CUR);
    if (p < 0 || ftruncate(wh->fd, p) != 0) { g_last_err = errno_to_win32(errno); return FALSE; }
    return TRUE;
}
BOOL TerminateProcess(HANDLE, UINT code) { _exit((int)code); return TRUE; }
BOOL CreateProcessA(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCSTR, STARTUPINFOA*, PROCESS_INFORMATION*) {
    g_last_err = ERROR_INVALID_PARAMETER;
    return FALSE;
}
BOOL CreateProcessW(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR, STARTUPINFOW*, PROCESS_INFORMATION*) {
    g_last_err = ERROR_INVALID_PARAMETER;
    return FALSE;
}
BOOL GetExitCodeProcess(HANDLE, LPDWORD code) {
    if (code) *code = 0;
    return TRUE;
}
SIZE_T VirtualQuery(LPCVOID, MEMORY_BASIC_INFORMATION* buf, SIZE_T len) {
    if (buf && len >= sizeof(*buf)) memset(buf, 0, sizeof(*buf));
    return 0;
}

void nc_platform_set_rt_io_thread(bool enable) {
    g_io_engine.set_rt_io_thread(enable);
}

int nc_platform_physical_cores() {
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu < 1) return 1;
    if (ncpu > 256) ncpu = 256;
    std::map<std::pair<int, int>, int> cores;
    for (int i = 0; i < (int)ncpu; ++i) {
        int pkg = 0, cid = i;
        std::ifstream f1("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/topology/physical_package_id");
        if (f1) f1 >> pkg;
        std::ifstream f2("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/topology/core_id");
        if (f2) f2 >> cid;
        cores[{pkg, cid}]++;
    }
    return cores.empty() ? 1 : (int)cores.size();
}

double nc_platform_mem_available_gib() {
    uint64_t avail_kb = 0;
    std::ifstream f("/proc/meminfo");
    std::string k, unit;
    uint64_t v = 0;
    while (f >> k >> v) {
        std::getline(f, unit);
        if (k == "MemAvailable:") {
            avail_kb = v;
            break;
        }
    }
    return (double)avail_kb / (1024.0 * 1024.0);
}

double nc_platform_loadavg_1m() {
    double l1 = 0.0;
    std::ifstream f("/proc/loadavg");
    if (f) f >> l1;
    return l1;
}
