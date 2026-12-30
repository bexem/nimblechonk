#pragma once
// sys/wait.h stand-in for MSVC: _pclose returns the exit code directly, unlike
// POSIX wait status, so WEXITSTATUS is the identity here (port spike).
#define WIFEXITED(st) ((st) != -1)
#define WEXITSTATUS(st) (st)
#define WIFSIGNALED(st) 0
#define WTERMSIG(st) 0
