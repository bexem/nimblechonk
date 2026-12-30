#pragma once
// MSVC stand-in: WSAPoll is the Winsock poll (port spike).
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef poll
#define poll WSAPoll
#endif
#ifndef MSG_DONTWAIT
#define MSG_DONTWAIT 0
#endif
