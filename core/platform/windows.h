// Linux POSIX compatibility shim for ChonkStream's Win32 core engine APIs.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>

#ifndef WINAPI
#define WINAPI
#endif
#ifndef __stdcall
#define __stdcall
#endif
#ifndef CALLBACK
#define CALLBACK
#endif

using BOOL = int;
using BYTE = uint8_t;
using WORD = uint16_t;
using DWORD = uint32_t;
using QWORD = uint64_t;
using LONG = int32_t;
using ULONG = uint32_t;
using LONGLONG = int64_t;
using ULONGLONG = uint64_t;
using UINT = uint32_t;
using INT = int32_t;
using SHORT = int16_t;
using USHORT = uint16_t;
using WCHAR = wchar_t;
using LPCSTR = const char*;
using LPSTR = char*;
using LPCWSTR = const wchar_t*;
using LPWSTR = wchar_t*;
using LPVOID = void*;
using LPCVOID = const void*;
using PVOID = void*;
using PUCHAR = unsigned char*;
using FARPROC = void*;
using SIZE_T = size_t;
using ULONG_PTR = uintptr_t;
using DWORD_PTR = uintptr_t;
using INT_PTR = intptr_t;
using UINT_PTR = uintptr_t;
using HANDLE = void*;
using HMODULE = void*;
using HRESULT = int32_t;
using LPDWORD = DWORD*;
using PLONG = LONG*;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFFu)
#define MAX_PATH 4096
#define INFINITE 0xFFFFFFFFu

// Access / Share / Disposition / Flags
#define GENERIC_READ  0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ   0x00000001u
#define FILE_SHARE_WRITE  0x00000002u
#define FILE_SHARE_DELETE 0x00000004u

#define CREATE_NEW        1
#define CREATE_ALWAYS     2
#define OPEN_EXISTING     3
#define OPEN_ALWAYS       4
#define TRUNCATE_EXISTING 5

#define FILE_ATTRIBUTE_DIRECTORY  0x00000010u
#define FILE_ATTRIBUTE_NORMAL     0x00000080u
#define FILE_ATTRIBUTE_TEMPORARY  0x00000100u
#define FILE_ATTRIBUTE_REPARSE_POINT 0x00000400u

#define FILE_FLAG_WRITE_THROUGH   0x80000000u
#define FILE_FLAG_OVERLAPPED      0x40000000u
#define FILE_FLAG_NO_BUFFERING    0x20000000u
#define FILE_FLAG_RANDOM_ACCESS   0x10000000u
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000u
#define FILE_FLAG_DELETE_ON_CLOSE 0x04000000u
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000u

// Errors
#define ERROR_SUCCESS            0u
#define ERROR_FILE_NOT_FOUND     2u
#define ERROR_PATH_NOT_FOUND     3u
#define ERROR_ACCESS_DENIED      5u
#define ERROR_INVALID_HANDLE     6u
#define ERROR_NOT_ENOUGH_MEMORY  8u
#define ERROR_HANDLE_EOF         38u
#define ERROR_INVALID_PARAMETER  87u
#define ERROR_INSUFFICIENT_BUFFER 122u
#define ERROR_SHARING_VIOLATION   32u
#define ERROR_ALREADY_EXISTS     183u
#define ERROR_WAIT_TIMEOUT       258u
#define WAIT_TIMEOUT             258u
#define ERROR_IO_INCOMPLETE      996u
#define ERROR_IO_PENDING         997u
#define ERROR_WORKING_SET_QUOTA  1453u
#define ERROR_COMMITMENT_LIMIT   1455u
#define ERROR_ABANDONED_WAIT_0   735u

#define S_OK ((HRESULT)0)
#define E_FAIL ((HRESULT)0x80004005u)
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr)    (((HRESULT)(hr)) < 0)
#define HRESULT_CODE(hr) ((DWORD)((hr) & 0xFFFFu))

#define FILE_BEGIN   0u
#define FILE_CURRENT 1u
#define FILE_END     2u

#define FORMAT_MESSAGE_FROM_SYSTEM    0x00001000u
#define FORMAT_MESSAGE_IGNORE_INSERTS 0x00000200u

#define MEM_PRIVATE 0x00020000u
#define STARTF_USESTDHANDLES 0x00000100u

// Wait results
#define WAIT_OBJECT_0  0x00000000u
#define WAIT_FAILED    0xFFFFFFFFu

// Memory
#define MEM_COMMIT   0x00001000u
#define MEM_RESERVE  0x00002000u
#define MEM_RELEASE  0x00008000u
#define MEM_DECOMMIT 0x00004000u
#define PAGE_READWRITE 0x04u
#define PAGE_READONLY  0x02u

// MoveFileEx
#define MOVEFILE_REPLACE_EXISTING 0x00000001u
#define MOVEFILE_WRITE_THROUGH    0x00000008u

// Codepages
#define CP_UTF8 65001u
#define MB_ERR_INVALID_CHARS 0x00000008u

// LoadLibrary
#define LOAD_WITH_ALTERED_SEARCH_PATH 0x00000008u
#define LOAD_LIBRARY_SEARCH_SYSTEM32  0x00000800u

// Thread priorities
#define THREAD_PRIORITY_IDLE          -15
#define THREAD_PRIORITY_LOWEST        -2
#define THREAD_PRIORITY_BELOW_NORMAL  -1
#define THREAD_PRIORITY_NORMAL        0
#define THREAD_PRIORITY_ABOVE_NORMAL  1
#define THREAD_PRIORITY_HIGHEST       2
#define THREAD_PRIORITY_TIME_CRITICAL 15

// Waitable timer flags
#define CREATE_WAITABLE_TIMER_MANUAL_RESET     0x00000001u
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION  0x00000002u
#define TIMER_ALL_ACCESS                       0x001F0003u

// Structs
typedef union _LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; };
    LONGLONG QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;

typedef union _ULARGE_INTEGER {
    struct { DWORD LowPart; DWORD HighPart; };
    ULONGLONG QuadPart;
} ULARGE_INTEGER, *PULARGE_INTEGER;

typedef struct _OVERLAPPED {
    ULONG_PTR Internal;
    ULONG_PTR InternalHigh;
    union {
        struct { DWORD Offset; DWORD OffsetHigh; };
        void* Pointer;
    };
    HANDLE hEvent;
} OVERLAPPED, *LPOVERLAPPED;

typedef struct _SECURITY_ATTRIBUTES {
    DWORD nLength;
    LPVOID lpSecurityDescriptor;
    BOOL bInheritHandle;
} SECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;

typedef struct _MEMORYSTATUSEX {
    DWORD dwLength;
    DWORD dwMemoryLoad;
    ULONGLONG ullTotalPhys;
    ULONGLONG ullAvailPhys;
    ULONGLONG ullTotalPageFile;
    ULONGLONG ullAvailPageFile;
    ULONGLONG ullTotalVirtual;
    ULONGLONG ullAvailVirtual;
    ULONGLONG ullAvailExtendedVirtual;
} MEMORYSTATUSEX, *LPMEMORYSTATUSEX;

typedef struct _WIN32_FIND_DATAA {
    DWORD dwFileAttributes;
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
    char cFileName[MAX_PATH];
} WIN32_FIND_DATAA, *LPWIN32_FIND_DATAA;

typedef struct _WIN32_FIND_DATAW {
    DWORD dwFileAttributes;
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
    WCHAR cFileName[MAX_PATH];
} WIN32_FIND_DATAW, *LPWIN32_FIND_DATAW;

// FileStorageInfo / FileEndOfFileInfo / FileBasicInfo
enum FILE_INFO_BY_HANDLE_CLASS {
    FileBasicInfo = 0,
    FileStandardInfo = 1,
    FileEndOfFileInfo = 6,
    FileIoPriorityHintInfo = 12,
    FileStorageInfo = 16,
};

enum PRIORITY_HINT {
    IoPriorityHintVeryLow = 0,
    IoPriorityHintLow = 1,
    IoPriorityHintNormal = 2,
};

typedef struct _FILE_IO_PRIORITY_HINT_INFO {
    PRIORITY_HINT PriorityHint;
} FILE_IO_PRIORITY_HINT_INFO;

typedef struct _MEMORY_BASIC_INFORMATION {
    PVOID BaseAddress;
    PVOID AllocationBase;
    DWORD AllocationProtect;
    SIZE_T RegionSize;
    DWORD State;
    DWORD Protect;
    DWORD Type;
} MEMORY_BASIC_INFORMATION;

typedef struct _STARTUPINFOA {
    DWORD cb;
    LPSTR lpReserved;
    LPSTR lpDesktop;
    LPSTR lpTitle;
    DWORD dwX, dwY, dwXSize, dwYSize;
    DWORD dwXCountChars, dwYCountChars;
    DWORD dwFillAttribute;
    DWORD dwFlags;
    WORD wShowWindow;
    WORD cbReserved2;
    BYTE* lpReserved2;
    HANDLE hStdInput;
    HANDLE hStdOutput;
    HANDLE hStdError;
} STARTUPINFOA;

typedef struct _STARTUPINFOW {
    DWORD cb;
    LPWSTR lpReserved;
    LPWSTR lpDesktop;
    LPWSTR lpTitle;
    DWORD dwX, dwY, dwXSize, dwYSize;
    DWORD dwXCountChars, dwYCountChars;
    DWORD dwFillAttribute;
    DWORD dwFlags;
    WORD wShowWindow;
    WORD cbReserved2;
    BYTE* lpReserved2;
    HANDLE hStdInput;
    HANDLE hStdOutput;
    HANDLE hStdError;
} STARTUPINFOW;

typedef struct _PROCESS_INFORMATION {
    HANDLE hProcess;
    HANDLE hThread;
    DWORD dwProcessId;
    DWORD dwThreadId;
} PROCESS_INFORMATION;

typedef struct _FILE_STORAGE_INFO {
    ULONG LogicalBytesPerSector;
    ULONG PhysicalBytesPerSectorForAtomicity;
    ULONG PhysicalBytesPerSectorForPerformance;
    ULONG FileSystemEffectivePhysicalBytesPerSectorForAtomicity;
    ULONG Flags;
    ULONG ByteOffsetForSectorAlignment;
    ULONG ByteOffsetForPartitionAlignment;
} FILE_STORAGE_INFO;

typedef struct _FILE_END_OF_FILE_INFO {
    LARGE_INTEGER EndOfFile;
} FILE_END_OF_FILE_INFO;

// Processor topology
enum LOGICAL_PROCESSOR_RELATIONSHIP {
    RelationProcessorCore = 0,
    RelationNumaNode = 1,
    RelationCache = 2,
    RelationProcessorPackage = 3,
    RelationGroup = 4,
    RelationAll = 0xffff
};

typedef struct _GROUP_AFFINITY {
    DWORD_PTR Mask;
    WORD Group;
    WORD Reserved[3];
} GROUP_AFFINITY;

typedef struct _PROCESSOR_RELATIONSHIP {
    BYTE Flags;
    BYTE EfficiencyClass;
    BYTE Reserved[20];
    WORD GroupCount;
    GROUP_AFFINITY GroupMask[1];
} PROCESSOR_RELATIONSHIP;

typedef struct _SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX {
    LOGICAL_PROCESSOR_RELATIONSHIP Relationship;
    DWORD Size;
    union {
        PROCESSOR_RELATIONSHIP Processor;
    };
} SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, *PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX;

// Aligned malloc compatibility
inline void* _aligned_malloc(size_t size, size_t alignment) {
    if (alignment < sizeof(void*)) alignment = sizeof(void*);
    void* p = nullptr;
    if (posix_memalign(&p, alignment, size ? size : alignment) != 0) return nullptr;
    return p;
}
inline void _aligned_free(void* p) { free(p); }

// Atomic interlocked ops
inline LONG InterlockedIncrement(volatile LONG* p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
inline LONG InterlockedDecrement(volatile LONG* p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
inline LONG InterlockedExchangeAdd(volatile LONG* p, LONG v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
inline LONG InterlockedCompareExchange(volatile LONG* p, LONG exch, LONG comp) {
    LONG expected = comp;
    __atomic_compare_exchange_n(p, &expected, exch, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}
inline void MemoryBarrier() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

// Functions implemented in win_compat.cpp
DWORD GetLastError();
void SetLastError(DWORD err);

// Timing
BOOL QueryPerformanceCounter(LARGE_INTEGER* out);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* out);
void Sleep(DWORD ms);
BOOL SwitchToThread();

// Dynamic loading (maps nvcuda.dll, nvml.dll, nvrtc*.dll to Linux .so)
HMODULE LoadLibraryA(LPCSTR name);
HMODULE LoadLibraryW(LPCWSTR name);
HMODULE LoadLibraryExA(LPCSTR name, HANDLE reserved, DWORD flags);
HMODULE LoadLibraryExW(LPCWSTR name, HANDLE reserved, DWORD flags);
HMODULE GetModuleHandleA(LPCSTR name);
HMODULE GetModuleHandleW(LPCWSTR name);
void* GetProcAddress(HMODULE mod, LPCSTR sym);
BOOL FreeLibrary(HMODULE mod);
BOOL SetDllDirectoryA(LPCSTR path);

// Module / process / thread / memory
DWORD GetCurrentProcessId();
DWORD GetCurrentThreadId();
HANDLE GetCurrentProcess();
HANDLE GetCurrentThread();
BOOL GetProcessHandleCount(HANDLE proc, DWORD* count);
BOOL GetProcessWorkingSetSize(HANDLE proc, SIZE_T* min_ws, SIZE_T* max_ws);
BOOL SetProcessWorkingSetSize(HANDLE proc, SIZE_T min_ws, SIZE_T max_ws);
BOOL GetProcessAffinityMask(HANDLE proc, DWORD_PTR* proc_mask, DWORD_PTR* sys_mask);
DWORD_PTR SetThreadAffinityMask(HANDLE thr, DWORD_PTR mask);
void nc_platform_unpin_thread();
bool nc_platform_replace_file(const std::string& from, const std::string& to);
BOOL SetThreadPriority(HANDLE thr, int prio);
BOOL GetLogicalProcessorInformationEx(LOGICAL_PROCESSOR_RELATIONSHIP rel, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX buf, DWORD* len);
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX* st);

LPVOID VirtualAlloc(LPVOID addr, SIZE_T size, DWORD alloc_type, DWORD protect);
BOOL VirtualFree(LPVOID addr, SIZE_T size, DWORD free_type);
BOOL VirtualLock(LPVOID addr, SIZE_T size);
BOOL VirtualUnlock(LPVOID addr, SIZE_T size);

// Strings & env
int MultiByteToWideChar(UINT cp, DWORD flags, LPCSTR src, int src_len, LPWSTR dst, int dst_len);
int WideCharToMultiByte(UINT cp, DWORD flags, LPCWSTR src, int src_len, LPSTR dst, int dst_len, LPCSTR def, BOOL* used_def);
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD len);
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR val);
int _wputenv_s(LPCWSTR name, LPCWSTR val);
DWORD GetCurrentDirectoryW(DWORD len, LPWSTR buf);
BOOL SetCurrentDirectoryW(LPCWSTR path);
DWORD GetFullPathNameW(LPCWSTR path, DWORD len, LPWSTR buf, LPWSTR* file_part);
DWORD GetModuleFileNameA(HMODULE mod, LPSTR buf, DWORD len);
DWORD GetModuleFileNameW(HMODULE mod, LPWSTR buf, DWORD len);
LPWSTR GetCommandLineW();
void LocalFree(void* p);

// CRT / POSIX helpers (see crt_compat.h for _wfopen/_fseeki64/_ftelli64/_wcsicmp/_putenv_s)
inline BOOL SetConsoleOutputCP(UINT) { return TRUE; }
DWORD FormatMessageA(DWORD flags, LPCVOID src, DWORD msg_id, DWORD lang_id, LPSTR buf, DWORD size, void* args);
DWORD ExpandEnvironmentStringsW(LPCWSTR src, LPWSTR dst, DWORD size);
BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR val);
BOOL TerminateProcess(HANDLE proc, UINT code);
BOOL CreateProcessA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags, LPVOID env, LPCSTR cwd, STARTUPINFOA* si, PROCESS_INFORMATION* pi);
BOOL CreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags, LPVOID env, LPCWSTR cwd, STARTUPINFOW* si, PROCESS_INFORMATION* pi);
BOOL GetExitCodeProcess(HANDLE proc, LPDWORD code);
SIZE_T VirtualQuery(LPCVOID addr, MEMORY_BASIC_INFORMATION* buf, SIZE_T len);

// Filesystem
DWORD GetFileAttributesW(LPCWSTR path);
BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sa);
BOOL RemoveDirectoryW(LPCWSTR path);
BOOL DeleteFileA(LPCSTR path);
BOOL DeleteFileW(LPCWSTR path);
BOOL CopyFileW(LPCWSTR src, LPCWSTR dst, BOOL fail_if_exists);
BOOL MoveFileW(LPCWSTR src, LPCWSTR dst);
BOOL MoveFileExW(LPCWSTR src, LPCWSTR dst, DWORD flags);
HANDLE ReOpenFile(HANDLE orig, DWORD access, DWORD share, DWORD flags);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, LARGE_INTEGER* new_pos, DWORD method);
BOOL SetEndOfFile(HANDLE h);
BOOL GetDiskFreeSpaceExW(LPCWSTR dir, ULARGE_INTEGER* free_avail, ULARGE_INTEGER* total, ULARGE_INTEGER* total_free);
HANDLE FindFirstFileA(LPCSTR pat, WIN32_FIND_DATAA* fd);
BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA* fd);
HANDLE FindFirstFileW(LPCWSTR pat, WIN32_FIND_DATAW* fd);
BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW* fd);
BOOL FindClose(HANDLE h);

// Files, Events, Semaphores, Timers, IOCP
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl);
BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER* sz);
BOOL GetFileInformationByHandleEx(HANDLE h, FILE_INFO_BY_HANDLE_CLASS cls, LPVOID info, DWORD len);
BOOL SetFileInformationByHandle(HANDLE h, FILE_INFO_BY_HANDLE_CLASS cls, LPVOID info, DWORD len);
BOOL FlushFileBuffers(HANDLE h);
BOOL ReadFile(HANDLE h, LPVOID buf, DWORD len, LPDWORD got, LPOVERLAPPED ov);
BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD len, LPDWORD written, LPOVERLAPPED ov);
BOOL GetOverlappedResult(HANDLE h, LPOVERLAPPED ov, LPDWORD got, BOOL wait);
BOOL CancelIoEx(HANDLE h, LPOVERLAPPED ov);
BOOL CloseHandle(HANDLE h);

HANDLE CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL manual_reset, BOOL init_state, LPCWSTR name);
inline HANDLE CreateEvent(LPSECURITY_ATTRIBUTES sa, BOOL manual_reset, BOOL init_state, LPCWSTR name) {
    return CreateEventW(sa, manual_reset, init_state, name);
}
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);

HANDLE CreateSemaphoreW(LPSECURITY_ATTRIBUTES sa, LONG init_cnt, LONG max_cnt, LPCWSTR name);
BOOL ReleaseSemaphore(HANDLE h, LONG rel_cnt, PLONG prev_cnt);

HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES sa, LPCWSTR name, DWORD flags, DWORD access);
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, void* comp, void* arg, BOOL resume);

DWORD WaitForSingleObject(HANDLE h, DWORD ms);
DWORD WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL wait_all, DWORD ms);

HANDLE CreateIoCompletionPort(HANDLE file, HANDLE existing_port, ULONG_PTR key, DWORD concurrency);
BOOL PostQueuedCompletionStatus(HANDLE port, DWORD bytes, ULONG_PTR key, LPOVERLAPPED ov);
BOOL GetQueuedCompletionStatus(HANDLE port, LPDWORD bytes, ULONG_PTR* key, LPOVERLAPPED* ov, DWORD ms);

// Linux platform guardrail & io_uring helpers
void nc_platform_set_rt_io_thread(bool enable);
int nc_platform_physical_cores();
double nc_platform_mem_available_gib();
double nc_platform_loadavg_1m();
