/*
 * sys/socket.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * Sockets with POSIX names. Silkie's own sources see the declarations below,
 * which spell out the parts of the Winsock ABI that they use, so that
 * <windows.h> and its thousands of macros and type names (POINT, ERROR,
 * mouse_event, ...) stay out of them. The layer's implementation defines
 * KITTY_POSIX_REAL_WINSOCK and gets the real Winsock headers instead.
 *
 * Sockets are kept in ints (see _kitty_posix.h) and must be read, written and
 * closed with sock_read(), sock_write() and sock_close(), which are read(),
 * write() and close() on POSIX: Winsock handles are not CRT file descriptors.
 */

#pragma once
#include "../_kitty_posix.h"
#include "../poll.h"

#ifdef KITTY_POSIX_REAL_WINSOCK
// <winsock2.h> declares a struct pollfd with a SOCKET member; give it another
// name so the POSIX one in poll.h stays.
#define pollfd kitty_winsock_pollfd
// winuser.h declares mouse_event(), a name Silkie uses for its own
#define mouse_event kitty_win32_winuser_mouse_event
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#undef pollfd
#undef mouse_event
typedef int socklen_t;
#else
// The Winsock ABI {{{
// Sizes and values are Winsock's, from winsock2.h, ws2def.h and afunix.h.
typedef int socklen_t;
typedef unsigned short sa_family_t;
#define AF_UNSPEC 0
#define AF_UNIX 1
#define AF_INET 2
#define AF_INET6 23
#define PF_UNIX AF_UNIX
#define PF_INET AF_INET
#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOL_SOCKET 0xffff
#define SO_REUSEADDR 0x0004
#define SO_KEEPALIVE 0x0008
#define SO_SNDBUF 0x1001
#define SO_RCVBUF 0x1002
#define SO_SNDTIMEO 0x1005
#define SO_RCVTIMEO 0x1006
#define SO_ERROR 0x1007
#define SO_TYPE 0x1008
#define IPPROTO_TCP 6
#define TCP_NODELAY 0x0001
#define INADDR_ANY 0x00000000u
#define INADDR_LOOPBACK 0x7f000001u
#define SOMAXCONN 0x7fffffff
#define FIONREAD 0x4004667Fu
#define FIONBIO 0x8004667Eu

struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};
struct sockaddr_storage {
    sa_family_t ss_family;
    char ss_pad1_[6];
    int64_t ss_align_;
    char ss_pad2_[112];
};
struct in_addr {
    uint32_t s_addr;
};
struct sockaddr_in {
    sa_family_t sin_family;
    unsigned short sin_port;
    struct in_addr sin_addr;
    char sin_zero[8];
};
struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];
};
struct timeval {
    long tv_sec;
    long tv_usec;
};

static inline uint32_t
htonl(uint32_t x) {
    return __builtin_bswap32(x);
}
static inline uint32_t
ntohl(uint32_t x) {
    return __builtin_bswap32(x);
}
static inline uint16_t
htons(uint16_t x) {
    return __builtin_bswap16(x);
}
static inline uint16_t
ntohs(uint16_t x) {
    return __builtin_bswap16(x);
}
// }}}
#endif

#ifndef SHUT_RD
#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2
#endif
#define MSG_NOSIGNAL 0
#define MSG_DONTWAIT 0
#define SOCK_CLOEXEC 0
#define SOCK_NONBLOCK 0x40000000

// Wrappers with POSIX error reporting: they return -1 and set errno from the
// Winsock error.
KITTY_POSIX_API int kitty_socket(int domain, int type, int protocol);
KITTY_POSIX_API int kitty_socketpair(int domain, int type, int protocol, int fds[2]);
KITTY_POSIX_API int kitty_accept(int fd, struct sockaddr *addr, socklen_t *len);
KITTY_POSIX_API int kitty_bind(int fd, const struct sockaddr *addr, socklen_t len);
KITTY_POSIX_API int kitty_listen(int fd, int backlog);
KITTY_POSIX_API int kitty_connect(int fd, const struct sockaddr *addr, socklen_t len);
KITTY_POSIX_API int kitty_shutdown(int fd, int how);
KITTY_POSIX_API int kitty_getsockopt(int fd, int level, int name, void *val, socklen_t *len);
KITTY_POSIX_API int kitty_setsockopt(int fd, int level, int name, const void *val, socklen_t len);
KITTY_POSIX_API int kitty_getsockname(int fd, struct sockaddr *addr, socklen_t *len);
KITTY_POSIX_API ssize_t kitty_send(int fd, const void *buf, size_t n, int flags);
KITTY_POSIX_API ssize_t kitty_recv(int fd, void *buf, size_t n, int flags);
KITTY_POSIX_API ssize_t sock_read(int fd, void *buf, size_t n);
KITTY_POSIX_API ssize_t sock_write(int fd, const void *buf, size_t n);
KITTY_POSIX_API int sock_close(int fd);
KITTY_POSIX_API bool kitty_is_socket(int fd);
KITTY_POSIX_API bool kitty_socket_is_nonblocking(int fd);
KITTY_POSIX_API int kitty_socket_set_nonblocking(int fd, bool on);
// The peer of a connected AF_UNIX socket: a process of the same Windows user
// gets the ids geteuid() and getegid() return, any other user's process ids
// that differ from them.
KITTY_POSIX_API int getpeereid(int fd, uid_t *euid, gid_t *egid);
// Sets errno from WSAGetLastError()
KITTY_POSIX_API void kitty_set_errno_from_wsa(void);

#ifndef KITTY_POSIX_REAL_WINSOCK
#define socket kitty_socket
#define socketpair kitty_socketpair
#define accept kitty_accept
#define bind kitty_bind
#define listen kitty_listen
#define connect kitty_connect
#define shutdown kitty_shutdown
#define getsockopt kitty_getsockopt
#define setsockopt kitty_setsockopt
#define getsockname kitty_getsockname
#define send kitty_send
#define recv kitty_recv
#endif
