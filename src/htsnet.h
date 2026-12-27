/* ------------------------------------------------------------ */
/*
HTTrack Website Copier, Offline Browser for Windows and Unix
Copyright (C) 1998 Xavier Roche and other contributors

SPDX-License-Identifier: GPL-3.0-or-later

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program. If not, see <http://www.gnu.org/licenses/>.

Ethical use: we kindly ask that you NOT use this software to harvest email
addresses or to collect any other private information about people. Doing so
would dishonor our work and waste the many hours we have spent on it.

Please visit our Website: http://www.httrack.com
*/

/* ------------------------------------------------------------ */
/* File: Net definitions                                        */
/*       Used in .c files that needs connect() functions and so */
/* Note: includes htsbasenet.h                                  */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/** @file htsnet.h
    Socket address layer: SOCaddr wraps one IPv4 or IPv6 endpoint. The
    engine's SOCaddr_* accessors live in htsinternal.h. */

#ifndef HTS_DEFNETH
#define HTS_DEFNETH

/* htsglobal.h comes first, because it fixes HTS_INET6, which the SOCaddr
   layout below reads. */
#include "htsglobal.h"
#include "htsbasenet.h"

#include <string.h>
#include <ctype.h>
#if defined(HTS_INTERNAL_BYTECODE) && !defined(_WIN32)
#include <errno.h>
#endif
/* We supply in_port_t, sa_family_t and in_addr_t where the platform declares
   none: the Winsock types below, or a uint16_t macro out of the generated
   htsfeatures.h. A consumer sees our spelling, so it must not add its own. */
#ifdef _WIN32
// for read
#include <io.h>
// for FindFirstFile
#include <winbase.h>
/** Port number type, unsigned 16-bit. */
typedef USHORT in_port_t;

/** Socket address family, as in AF_INET. */
typedef ADDRESS_FAMILY sa_family_t;
#else
#include <netdb.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/time.h>
/* Sun declares FIONBIO only under BSD_COMP, which is not left defined. */
#ifndef BSD_COMP
#define BSD_COMP
#define HTS_UNDEF_BSD_COMP
#endif
#include <sys/ioctl.h>
#ifdef HTS_UNDEF_BSD_COMP
#undef BSD_COMP
#undef HTS_UNDEF_BSD_COMP
#endif
/* gethostname & co */
#ifndef _WIN32
#include <unistd.h>
#endif
/* inet_addr */
#include <arpa/inet.h>
#ifndef HTS_DO_NOT_REDEFINE_in_addr_t
/** IPv4 address for a platform that declares no in_addr_t. It may be wider
    than the 32 bits POSIX asks for, so do not assume a width. */
typedef unsigned long in_addr_t;
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Can this socket go into an fd_set? A POSIX fd_set is a fixed bit array,
    so a descriptor >= FD_SETSIZE would write past it. A Winsock fd_set is a
    list, and FD_SET silently drops a socket past FD_SETSIZE. */
static HTS_INLINE HTS_UNUSED hts_boolean hts_soc_selectable(T_SOC soc) {
#ifdef _WIN32
  (void) soc;
  return HTS_TRUE;
#else
  return soc >= 0 && soc < FD_SETSIZE ? HTS_TRUE : HTS_FALSE;
#endif
}

/* Engine-only: not exported, so the installed header must not offer them. */
#ifdef HTS_INTERNAL_BYTECODE
/** Close soc. Did it succeed? On failure hts_socket_errno() says why. */
static HTS_INLINE HTS_UNUSED hts_boolean hts_closesocket(T_SOC soc) {
#ifdef _WIN32
  return closesocket(soc) == 0 ? HTS_TRUE : HTS_FALSE;
#else
  /* close(-1) fails with EBADF, as any other negative descriptor should */
  return close(soc < 0 ? -1 : soc) == 0 ? HTS_TRUE : HTS_FALSE;
#endif
}

/** Last socket error: WSAGetLastError() on Windows, which leaves errno
    alone, and errno elsewhere. */
static HTS_INLINE HTS_UNUSED int hts_socket_errno(void) {
#ifdef _WIN32
  return WSAGetLastError();
#else
  return errno;
#endif
}

/** Did the last send or recv fail only because it would block, so a retry
    after select() may succeed? */
static HTS_INLINE HTS_UNUSED hts_boolean hts_socket_would_block(void) {
#ifdef _WIN32
  return WSAGetLastError() == WSAEWOULDBLOCK;
#else
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

/** Set the SO_RCVTIMEO or SO_SNDTIMEO option of soc. Did it take? */
static HTS_INLINE HTS_UNUSED hts_boolean hts_socket_set_timeo(T_SOC soc,
                                                              int option,
                                                              int seconds) {
#ifdef _WIN32
  const DWORD tv = (DWORD) seconds * 1000;
#else
  struct timeval tv;

  tv.tv_sec = seconds;
  tv.tv_usec = 0;
#endif
  const int rc =
      setsockopt(soc, SOL_SOCKET, option, (const char *) &tv, sizeof(tv));

  return rc == 0 ? HTS_TRUE : HTS_FALSE;
}

/** Make each recv() on soc fail after seconds of silence rather than wait
    forever. Did the option take? */
static HTS_INLINE HTS_UNUSED hts_boolean hts_socket_set_rcvtimeo(T_SOC soc,
                                                                 int seconds) {
  return hts_socket_set_timeo(soc, SO_RCVTIMEO, seconds);
}

/** Make each send() on soc fail after seconds without progress rather than
    wait forever on a peer that stopped reading. Did the option take? */
static HTS_INLINE HTS_UNUSED hts_boolean hts_socket_set_sndtimeo(T_SOC soc,
                                                                 int seconds) {
  return hts_socket_set_timeo(soc, SO_SNDTIMEO, seconds);
}

/** Did accept() fail with err for one connection only, so the next may work?
    Linux reports a pending network error of the new connection this way. */
static HTS_INLINE HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_accept_error_is_transient(int err) {
#ifdef _WIN32
  return err == WSAECONNRESET ? HTS_TRUE : HTS_FALSE;
#else
  switch (err) {
  case ECONNABORTED:
  case EPROTO:
#ifdef __linux__
  case ENETDOWN:
  case ENOPROTOOPT:
  case EHOSTDOWN:
  case ENONET:
  case EHOSTUNREACH:
  case EOPNOTSUPP:
  case ENETUNREACH:
#endif
    return HTS_TRUE;
  default:
    return HTS_FALSE;
  }
#endif
}

/** Accept one client on soc. EINTR is retried, and so are up to 16 errors
    that hit one connection only. HTS_INVALID_SOCKET means the listener
    failed. */
static HTS_INLINE HTS_UNUSED T_SOC hts_accept_retrying(T_SOC soc) {
  int tries = 0;

  for (;;) {
    const T_SOC client = (T_SOC) accept(soc, NULL, NULL);
    int err;

    if (client != HTS_INVALID_SOCKET)
      return client;
    err = hts_socket_errno();
#ifdef _WIN32
    if (err == WSAEINTR)
      continue;
#else
    if (err == EINTR)
      continue;
#endif
    if (!hts_accept_error_is_transient(err) || ++tries >= 16)
      return HTS_INVALID_SOCKET;
  }
}

/** Did a connect fail with err before the peer accepted? Any non-zero error
    counts but a reset or abort, which only an accepted connection gets. */
static HTS_INLINE HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_connect_error_is_unanswered(int err) {
  switch (err) {
  case 0:
#ifdef _WIN32
  case WSAECONNRESET:
  case WSAECONNABORTED:
  case WSAESHUTDOWN:
#else
  case ECONNRESET:
  case ECONNABORTED:
  case EPIPE:
#endif
    return HTS_FALSE;
  default:
    return HTS_TRUE;
  }
}

/** Did the last connect on a non-blocking socket fail only because it is
    still in progress? POSIX says EINPROGRESS there, never EAGAIN. */
static HTS_INLINE HTS_UNUSED hts_boolean hts_socket_connect_pending(void) {
#ifdef _WIN32
  return WSAGetLastError() == WSAEWOULDBLOCK;
#else
  return errno == EINPROGRESS || errno == EINTR;
#endif
}
#endif

/** Raw IP address type: in6_addr when IPv6 is enabled, else in_addr. */
#if HTS_INET6 != 0
typedef struct in6_addr INaddr;
#else
typedef struct in_addr INaddr;
#endif

/** One IPv4 or IPv6 endpoint, tagged by m_addr.sa.sa_family. HTS_INET6
    changes its size, so build consumers with the htsfeatures.h value. */
#ifndef HTS_DEF_FWSTRUCT_SOCaddr
#define HTS_DEF_FWSTRUCT_SOCaddr
typedef struct SOCaddr SOCaddr;
#endif
struct SOCaddr {
  union {
    struct sockaddr sa;    /**< generic view, for bind() and getnameinfo() */
    struct sockaddr_in in; /**< active when sa.sa_family is AF_INET */
#if HTS_INET6 != 0
    struct sockaddr_in6 in6; /**< active when sa.sa_family is AF_INET6 */
#endif
  } m_addr; /**< the endpoint, tagged by sa.sa_family */
};

/* Export marker for the helpers below. proxytrack compiles htsnet.c in and sets
   HTS_NO_LIBHTTRACK, because MSVC rejects a dllimport definition. */
#ifdef HTS_NO_LIBHTTRACK
#define HTSNET_API
#else
#define HTSNET_API HTSEXT_API
#endif

/* Out of line because getnameinfo() is not declared to a strict-ISO
   translation unit (#1001). */

/** Write the numeric host of @p ss, dotted for IPv4 and colon-separated for
    IPv6, into @p namebuf of @p namebuflen bytes, with any scope id stripped.
    @p namebuf becomes "" on failure. HTS_MAXADDRLEN bytes always fit. */
HTSNET_API void SOCaddr_inetntoa_(char *namebuf, size_t namebuflen,
                                  SOCaddr *const ss, const char *file,
                                  const int line);

#ifdef _WIN32
/** Start WinSock 1.1, or print why not on stderr and return HTS_FALSE. */
HTS_CHECK_RESULT HTSNET_API hts_boolean hts_winsock_start(void);
#endif

/** Length type for socket APIs (getsockname, accept, ...). */
typedef socklen_t SOClen;

#if HTS_INET6 != 0
/* Engine-only: not exported, and the type is useless without the setter. */
#ifdef HTS_INTERNAL_BYTECODE
/** Calling convention of the resolver entry points. Winsock's resolver is
    __stdcall, and a plain pointer only compiles on x64, where there is one
    convention. A backend implementation must carry it too. */
#ifdef _WIN32
#define HTS_RESOLVER_CALL WSAAPI
#else
#define HTS_RESOLVER_CALL
#endif

/* File scope, or the tag below is a fresh type scoped to its own prototype
   wherever <netdb.h> has not already declared it. */
struct addrinfo;

/** getaddrinfo and freeaddrinfo as a swappable pair, so a self-test can
    script DNS answers in-process: families, multiplicity and errors. */
typedef struct hts_resolver_backend {
  /** Resolves a name, with getaddrinfo()'s arguments and return codes. */
  int(HTS_RESOLVER_CALL *getaddrinfo)(const char *node, const char *service,
                                      const struct addrinfo *hints,
                                      struct addrinfo **res);
  /** Frees a chain this same backend's getaddrinfo returned, which is why the
      two travel as a pair. */
  void(HTS_RESOLVER_CALL *freeaddrinfo)(struct addrinfo *res);
} hts_resolver_backend;

/** Install a resolver backend for the whole process, or pass NULL to restore
    the libc pair. Only the pointer is stored, so @p backend must outlive the
    setting. Test-only seam, and not thread-safe, so serialize it against
    resolves. */
void hts_dns_set_resolver_backend(const hts_resolver_backend *backend);
#endif
#endif

#ifdef __cplusplus
}
#endif

#endif
