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
/* File: Engine-only macros, never installed                    */
/* ------------------------------------------------------------ */

/** @file htsinternal.h
    Engine-only macros without an hts prefix. WinHTTrack includes this file too.
    Engine helpers go in htsbase.h, and anything a consumer may see goes in
    htsglobal.h. */

#ifndef HTS_INTERNAL_DEFH
#define HTS_INTERNAL_DEFH

#include "htsglobal.h"
#include "htssafe.h"
#include "htsnet.h"
#include "httrack-library.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Windows can always load a shared library at run time. */
#ifdef _WIN32
#ifndef DLLIB
#define DLLIB 1
#endif
#else
/* Defined when the platform has no setuid(), and the engine then skips its
   "do not run as root" check. */
#ifndef SETUID
#define HTS_DO_NOT_USE_UID
#endif

/* 1 when the platform can load a shared library at run time. It does not gate
   the module hooks, which compile either way (htsmodules.c). */
#ifdef DLLIB
#define HTS_DLOPEN 1
#else
#define HTS_DLOPEN 0
#endif
#endif
#ifndef HTS_DLOPEN
#define HTS_DLOPEN 1
#endif

/* Marks a local array big enough to matter for stack use. It expands to
   nothing. */
#ifndef BIGSTK
#define BIGSTK
#endif

/* CR LF. H_CRLF ends an HTTP header line, and CRLF the lines of the HTML pages
   the engine writes itself. */
#define H_CRLF "\x0d\x0a"
#define CRLF "\x0d\x0a"
/* The local text-file and console line terminator, despite the name: CR LF on
   Windows and LF elsewhere. */
#ifdef _WIN32
#define LF "\x0d\x0a"
#else
#define LF "\x0a"
#endif

/* Larger and smaller of two values. One argument is evaluated twice, so pass
   no side effect. */
/* api-lint: macro maximum ok(A, B): legacy, new code uses hts_max_* */
#define maximum(A, B) ((A) > (B) ? (A) : (B))

/* api-lint: macro minimum ok(A, B): legacy, new code uses hts_min_* */
#define minimum(A, B) ((A) < (B) ? (A) : (B))

/* Flushes stdout and stdin. It expands to a brace block, so an `if` around it
   needs braces. */
#define io_flush                                                               \
  {                                                                            \
    fflush(stdout);                                                            \
    fflush(stdin);                                                             \
  }

// Pseudo-socket id standing in for a local file:// transfer
#define LOCAL_SOCKET_ID -2

// Per-connection transfer buffer size, in bytes
#define TAILLE_BUFFER 65536

#define USE_BEGINTHREAD 1

/** Name given to a URL that ends with a slash. */
#define DEFAULT_HTML "index.html"

/** Name given to an FTP URL that ends with a slash. */
#define DEFAULT_FTP "index.txt"

/** Extension the -N name template gives a URL that carries none. */
#define DEFAULT_EXT ".html"
/** Its 8.3 form, used when the mirror saves short names. */
#define DEFAULT_EXT_SHORT ".htm"

/* Stand-ins for the POSIX macros MSVC does not declare. Each answers non-zero
   for a match, not 1, so test them for truth and never against 1. */
#if defined(_WIN32) && !defined(S_ISREG)
#define S_ISREG(m) ((m) & _S_IFREG)
#define S_ISDIR(m) ((m) & _S_IFDIR)
#endif

/** A jar record holds this many bytes of name plus value. */
#define COOKIE_MAX_PAIR 4096
/** A cookie domain buffer holds this many bytes, the NUL included. */
#define COOKIE_MAX_DOMAIN 256
/** A cookie path buffer holds this many bytes, the NUL included. */
#define COOKIE_MAX_PATH 256
/** A cookies.txt line must be shorter than this many bytes. */
#define COOKIE_MAX_LINE 8000
/** The max_len httpmirror gives the jar, below sizeof(t_cookie.data). */
#define COOKIE_MAX_JAR 30000
/** cookie_set keeps this many bytes of the jar free beyond a record's parts.
    The load of a jar file does not, so that a saved jar comes back whole. */
#define COOKIE_HEADROOM 256
/** cookie_load_from() returns this when a save would replace the file. */
#define COOKIE_LOAD_KEEP (-2)

/** Should a bare ">" end an HTML comment when no "-->" follows anywhere, the
    way browsers accept <!-- foo >? */
#define GT_ENDS_COMMENT 1

/** The installed buffer sizes of htsopt.h, under their engine names. */
#define STRING_SIZE HTS_STRING_SIZE
#define CATBUFF_SIZE HTS_CATBUFF_SIZE

#ifndef _WIN32
#define INVALID_SOCKET HTS_INVALID_SOCKET
#endif

/** Pointer to the port field of the active family, network byte order.
    Asserts on NULL or an unknown family, citing @p file and @p line. */
static HTS_INLINE HTS_UNUSED in_port_t *
SOCaddr_sinport_(SOCaddr *const addr, const char *file, const int line) {
  in_port_t *port = NULL;

  assertf_(addr != NULL, file, line);
  switch (addr->m_addr.sa.sa_family) {
  case AF_INET:
    port = &addr->m_addr.in.sin_port;
    break;
#if HTS_INET6 != 0
  case AF_INET6:
    port = &addr->m_addr.in6.sin6_port;
    break;
#endif
  default:
    break;
  }
  assertf__(port != NULL, "invalid structure", file, line);
  return port;
}

/** Returns the active sockaddr's length, 0 for any other family. That 0
    doubles as the not-valid test. */
static HTS_INLINE HTS_UNUSED socklen_t SOCaddr_size_(const SOCaddr *const addr,
                                                     const char *file,
                                                     const int line) {
  assertf_(addr != NULL, file, line);
  switch (addr->m_addr.sa.sa_family) {
  case AF_INET:
    return sizeof(addr->m_addr.in);
    break;
#if HTS_INET6 != 0
  case AF_INET6:
    return sizeof(addr->m_addr.in6);
    break;
#endif
  default:
    return 0;
    break;
  }
}

static HTS_INLINE HTS_UNUSED void
SOCaddr_clear_(SOCaddr *const addr, const char *file, const int line) {
  assertf_(addr != NULL, file, line);
  addr->m_addr.sa.sa_family = AF_UNSPEC;
}

/* server must be an lvalue SOCaddr. Each macro evaluates its arguments once
   unless its comment says otherwise. */

/** Address family of an endpoint: AF_INET, AF_INET6, or AF_UNSPEC when
    unset. An lvalue. */
#define SOCaddr_sinfamily(server) ((server).m_addr.sa.sa_family)

/** Port of the active family, network byte order. An lvalue. Asserts on a
    family SOCaddr_sinport_() does not handle. */
#define SOCaddr_sinport(server)                                                \
  (*SOCaddr_sinport_(&(server), __FILE__, __LINE__))

/** Length of the active sockaddr, to hand to bind() or connect(). 0 when no
    family is set. */
#define SOCaddr_size(server) (SOCaddr_size_(&(server), __FILE__, __LINE__))

/** Does server hold an endpoint? False after SOCaddr_clear(). */
#define SOCaddr_is_valid(server)                                               \
  (SOCaddr_size_(&(server), __FILE__, __LINE__) != 0)

/** Reset server to the unset state, which makes it invalid. */
#define SOCaddr_clear(server) SOCaddr_clear_(&(server), __FILE__, __LINE__)

/** Generic struct sockaddr view of server, an lvalue, so a caller hands
    &SOCaddr_sockaddr(x) to the socket API. */
#define SOCaddr_sockaddr(server) ((server).m_addr.sa)

/** Size of the whole union, which is the room a recvfrom() or getsockname() may
    fill. A compile-time constant, and server is never evaluated. */
#define SOCaddr_capacity(server) sizeof((server).m_addr)

/** Address family to open a socket with: AF_INET6 when the build has IPv6,
    else AF_INET. No engine code uses it. */
#if HTS_INET6 != 0
#define AFinet AF_INET6
#else
#define AFinet AF_INET
#endif

/** Set the port of the active family from a host-order @p port. Asserts when
    the family is unset, so give server an address first. */
#define SOCaddr_initport(server, port)                                         \
  do {                                                                         \
    SOCaddr_sinport(server) = htons((in_port_t) (port));                       \
  } while (0)

/** Set @p addr to the IPv4 wildcard address (INADDR_ANY) with port 0, and
    return its sockaddr length. */
static HTS_INLINE HTS_UNUSED socklen_t SOCaddr_initany_(SOCaddr *const addr,
                                                        const char *file,
                                                        const int line) {
  assertf_(addr != NULL, file, line);
  memset(&addr->m_addr.in, 0, sizeof(addr->m_addr.in));
  addr->m_addr.in.sin_family = AF_INET;
  return SOCaddr_size_(addr, file, line);
}

#define SOCaddr_initany(server)                                                \
  do {                                                                         \
    SOCaddr_initany_(&(server), __FILE__, __LINE__);                           \
  } while (0)

/** Set @p addr to the IPv4 loopback address (127.0.0.1) with port 0, and
    return its sockaddr length. IPv4, so it binds whether or not the host has
    IPv6. */
static HTS_INLINE HTS_UNUSED socklen_t
SOCaddr_initloopback_(SOCaddr *const addr, const char *file, const int line) {
  assertf_(addr != NULL, file, line);
  memset(&addr->m_addr.in, 0, sizeof(addr->m_addr.in));
  addr->m_addr.in.sin_family = AF_INET;
  addr->m_addr.in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return SOCaddr_size_(addr, file, line);
}

#define SOCaddr_initloopback(server)                                           \
  do {                                                                         \
    SOCaddr_initloopback_(&(server), __FILE__, __LINE__);                      \
  } while (0)

/** Fill @p server from @p data, whose @p data_size picks the source form: a
    full sockaddr_in, a full sockaddr_in6, or a bare 4-byte IPv4 address with
    the port zeroed. A full sockaddr must carry the matching family, or the copy
    asserts. Any other size clears @p server and returns 0. Returns the
    sockaddr length. No bare IPv6 form exists, because 16 bytes is
    sizeof(sockaddr_in), so pass a sockaddr_in6. */
static HTS_UNUSED socklen_t SOCaddr_copyaddr_(SOCaddr *const server,
                                              const void *data,
                                              const size_t data_size,
                                              const char *file,
                                              const int line) {
  assertf_(server != NULL, file, line);
  assertf_(data != NULL, file, line);

  if (data_size == sizeof(struct sockaddr_in)) {
    memcpy(&server->m_addr.in, data, sizeof(struct sockaddr_in));
    assertf_(server->m_addr.in.sin_family == AF_INET, file, line);
#if HTS_INET6 != 0
  } else if (data_size == sizeof(struct sockaddr_in6)) {
    memcpy(&server->m_addr.in6, data, sizeof(struct sockaddr_in6));
    assertf_(server->m_addr.in6.sin6_family == AF_INET6, file, line);
#endif
  } else if (data_size == 4) {
    memset(&server->m_addr.in, 0, sizeof(server->m_addr.in));
    server->m_addr.in.sin_family = AF_INET;
    server->m_addr.in.sin_port = 0;
    memcpy(&server->m_addr.in.sin_addr, data, 4);
  } else {
    SOCaddr_clear_(server, file, line);
  }
  return SOCaddr_size_(server, file, line);
}

/** Copy hpaddr of hpsize bytes into server, and store the result length in
    the int lvalue server_len. SOCaddr_copyaddr_() lists the accepted forms. */
#define SOCaddr_copyaddr(server, server_len, hpaddr, hpsize)                   \
  do {                                                                         \
    server_len = (int) SOCaddr_copyaddr_(&(server), hpaddr, hpsize, __FILE__,  \
                                         __LINE__);                            \
  } while (0)

/** SOCaddr_copyaddr() without the length output. */
#define SOCaddr_copyaddr2(server, hpaddr, hpsize)                              \
  do {                                                                         \
    (void) SOCaddr_copyaddr_(&(server), hpaddr, hpsize, __FILE__, __LINE__);   \
  } while (0)

/** Copy the endpoint src into dest, family and port included. */
#define SOCaddr_copy_SOCaddr(dest, src)                                        \
  SOCaddr_copy_SOCaddr_(&(dest), &(src), __FILE__, __LINE__)

static HTS_UNUSED void SOCaddr_copy_SOCaddr_(SOCaddr *const dest,
                                             const SOCaddr *const src,
                                             const char *file, const int line) {
  SOCaddr_copyaddr_(dest, &src->m_addr.sa, SOCaddr_size_(src, file, line), file,
                    line);
}

#define SOCaddr_inetntoa(namebuf, namebuflen, ss)                              \
  SOCaddr_inetntoa_(namebuf, namebuflen, &(ss), __FILE__, __LINE__)

/** Capacity that always holds the numeric host of a SOCaddr: the longest IPv6
    text, plus the scope id getnameinfo() needs room for even though
    SOCaddr_inetntoa() strips it. */
#define SOCADDR_INETNTOA_SIZE                                                  \
  sizeof("ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255%4294967295")

/** Capacity that always holds "host:port". The host alone can fill whatever
    it is given, so the port needs room of its own on top. */
#define SOCADDR_INETNTOA_PORT_SIZE                                             \
  (SOCADDR_INETNTOA_SIZE + sizeof(":65535") - 1)

/** FTP address-family number of ss, the one EPRT carries: '1' for IPv4, '2'
    otherwise. */
#define SOCaddr_getproto(ss)                                                   \
  (SOCaddr_size(ss) == sizeof(struct sockaddr_in) ? '1' : '2')

/** Write "host:port" for @p ss into @p namebuf of @p namebuflen bytes,
    capping the host so the port always fits. Clips rather than aborting,
    because the address comes from a peer. Returns HTS_FALSE when @p namebuflen
    left no room for the port, which a caller sizing on
    SOCADDR_INETNTOA_PORT_SIZE never sees. Asserts when @p namebuflen is 0, or
    when @p ss carries no family. Not exported: only the engine and proxytrack,
    which compiles htsnet.c in, call it. */
#if defined(HTS_INTERNAL_BYTECODE) || defined(HTS_NO_LIBHTTRACK)
HTS_CHECK_RESULT hts_boolean SOCaddr_inetntoa_port_(char *namebuf,
                                                    size_t namebuflen,
                                                    SOCaddr *const ss,
                                                    const char *file,
                                                    const int line);

#define SOCaddr_inetntoa_port(namebuf, namebuflen, ss)                         \
  SOCaddr_inetntoa_port_(namebuf, namebuflen, &(ss), __FILE__, __LINE__)
#endif

/* UTF-8 aware FILE API */
/* On non-Windows these macros resolve directly to the POSIX calls. On Windows
   they map to the hts_*_utf8 wrappers of httrack-library.h, which convert the
   UTF-8 path to UTF-16 and call the wide CRT, falling back to the narrow CRT if
   conversion fails. Always pass UTF-8 paths through these. */
#ifndef HTS_DEF_FILEAPI
#ifdef _WIN32
#define FOPEN hts_fopen_utf8
#define STAT hts_stat_utf8
/** STAT() fills this. _stat's st_size is a 32-bit long even in an x64 build. */
typedef struct _stat64 STRUCT_STAT;

#define UNLINK hts_unlink_utf8
#define RENAME hts_rename_utf8
#define MKDIR(F) hts_mkdir_utf8(F)
#define RMDIR hts_rmdir_utf8
#define UTIME(A, B) hts_utime_utf8(A, B)

typedef struct _utimbuf STRUCT_UTIMBUF;
#else
#define FOPEN fopen
#define STAT stat
typedef struct stat STRUCT_STAT;

#define UNLINK unlink
#define RENAME rename
#define MKDIR(F) mkdir(F, HTS_ACCESS_FOLDER)
#define RMDIR rmdir

typedef struct utimbuf STRUCT_UTIMBUF;

#define UTIME(A, B) utime(A, B)
#endif
#define HTS_DEF_FILEAPI
#endif

/** Fails to compile unless A is greater than sizeof(char*), which catches a
    pointer passed where an array capacity was meant. **/
#undef COMPILE_TIME_CHECK_SIZE
#define COMPILE_TIME_CHECK_SIZE(A)                                             \
  (void) ((void (*)(char[A - sizeof(char *) - 1])) NULL)

/** Aborts at run time if A is exactly sizeof(void*), for a capacity that is not
    a constant the compiler can check. **/
#undef RUNTIME_TIME_CHECK_SIZE
#define RUNTIME_TIME_CHECK_SIZE(A) assertf((A) != sizeof(void *))

/* The four wrappers below check their capacity at compile time. */
#define fconv(A, B, C) (COMPILE_TIME_CHECK_SIZE(B), fconv(A, B, C))

#define concat(A, B, C, D) (COMPILE_TIME_CHECK_SIZE(B), concat(A, B, C, D))

#define fconcat(A, B, C, D) (COMPILE_TIME_CHECK_SIZE(B), fconcat(A, B, C, D))

#ifdef __cplusplus
}
#endif

#endif
