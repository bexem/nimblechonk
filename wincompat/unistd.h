#pragma once
// Minimal unistd.h stand-in for the MSVC build (port spike). Only the symbols
// the tree actually uses from unistd.h.
#include <windows.h>

#include <fcntl.h>
#include <io.h>
#include <process.h>

#ifndef access
#define access _access
#endif
#ifndef isatty
#define isatty _isatty
#endif
#ifndef getpid
#define getpid _getpid
#endif
#ifndef unlink
#define unlink _unlink
#endif
// The only bare close() calls in files including this header are on sockets
// (handling/api/http_server.cpp); file closes elsewhere already use _close/CloseHandle.
#ifndef close
#define close closesocket
#endif
#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#endif
#ifndef STDOUT_FILENO
#define STDOUT_FILENO 1
#endif
#ifndef STDERR_FILENO
#define STDERR_FILENO 2
#endif
static inline int usleep(unsigned int usec) {
    Sleep(usec >= 1000 ? usec / 1000 : 1);
    return 0;
}
