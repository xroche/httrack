/* ------------------------------------------------------------ */
/*
HTTrack Website Copier, Offline Browser for Windows and Unix
Copyright (C) 2026 Xavier Roche and other contributors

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
/* File: htsnet_selftest.c subroutines:                         */
/*       self-tests for sockets, transport and URL capture      */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"
#include "htsshared.h"

#include <limits.h>

#ifndef _WIN32
#include <fcntl.h>
#endif

static int st_ipfamily(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  char line[64];
  int err = 0;

  (void) opt;
  if (argc != 3) {
    fprintf(stderr, "usage: -#test=ipfamily V4 V6 V4ONLY\n");
    err = 1;
  } else {
    memset(line, 'X', sizeof(line));
    hts_ipfamily_summary(HTS_BUF(line), atoi(argv[0]), atoi(argv[1]),
                         atoi(argv[2]) != 0);
    printf("[%s]\n", line);
  }
  /* copy_htsopt must not copy the counts. */
  from->conn_ipv4 = from->conn_ipv6 = 5;
  copy_htsopt(from, to);
  if (to->conn_ipv4 != 0 || to->conn_ipv6 != 0) {
    fprintf(stderr, "ipfamily: a count travelled onto another opt\n");
    err = 1;
  }
  hts_free_opt(from);
  hts_free_opt(to);
  return err;
}

/* The MPTCP counters and option reach the stats but not another opt. */
static int st_mptcpstats(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  const hts_stat_struct *stats;
  int err = 0;

  if (from->mptcp != HTS_DEFAULT || from->mptcp_connections != 0 ||
      from->mptcp_fallbacks != 0) {
    fprintf(stderr, "mptcp-stats: a fresh opt is not unset and at zero\n");
    err = 1;
  }

  /* Published beside stat_transport_failures, which is where a front end
     reads it. */
  to->mptcp_connections = 7;
  to->mptcp_fallbacks = 3;
  stats = hts_get_stats(to);
  if (stats == NULL || stats->stat_mptcp_connections != 7 ||
      stats->stat_mptcp_fallbacks != 3) {
    fprintf(stderr, "mptcp-stats: the counters did not reach the stats\n");
    err = 1;
  }

  /* The option travels between opts. The counts are one mirror's own. */
  from->mptcp = HTS_TRUE;
  from->mptcp_connections = 5;
  from->mptcp_fallbacks = 5;
  to->mptcp = HTS_DEFAULT;
  to->mptcp_connections = 0;
  to->mptcp_fallbacks = 0;
  copy_htsopt(from, to);
  if (to->mptcp != HTS_TRUE) {
    fprintf(stderr, "mptcp-stats: the option did not travel\n");
    err = 1;
  }
  if (to->mptcp_connections != 0 || to->mptcp_fallbacks != 0) {
    fprintf(stderr, "mptcp-stats: a count travelled onto another opt\n");
    err = 1;
  }

  /* Off travels too, because the user chose it. */
  from->mptcp = HTS_FALSE;
  to->mptcp = HTS_TRUE;
  copy_htsopt(from, to);
  if (to->mptcp != HTS_FALSE) {
    fprintf(stderr, "mptcp-stats: the option off did not travel\n");
    err = 1;
  }

  /* HTS_DEFAULT is "unspecified", so it must leave a set target alone. */
  from->mptcp = HTS_DEFAULT;
  to->mptcp = HTS_FALSE;
  copy_htsopt(from, to);
  if (to->mptcp != HTS_FALSE) {
    fprintf(stderr, "mptcp-stats: an unset option overwrote a set one\n");
    err = 1;
  }

  hts_free_opt(from);
  hts_free_opt(to);
  return st_verdict("mptcp-stats", err);
}

/* Print the host/port the FTP path splits out of a URL address. */
static int st_ftpaddr(httrackp *opt, int argc, char **argv) {
  int i;

  for (i = 0; i < argc; i++) {
    char BIGSTK url[HTS_URLMAXSIZE * 2];
    char host[256];
    char err[128];
    int port = 21;

    strcpybuff(url, argv[i]);
    if (ftp_split_hostport(jump_identification(ftp_jump_authority(url)),
                           HTS_BUF(host), &port, HTS_BUF(err)))
      printf("host=%s port=%d\n", host, port);
    else
      printf("error=%s\n", err);
  }
  return 0;
}

/* -#test=tlslib: the TLS library version linked at run time, or "none". */
static int st_tlslib(httrackp *opt, int argc, char **argv) {
#if !HTS_USEOPENSSL
  printf("none\n");
#elif OPENSSL_VERSION_NUMBER < 0x10100000L ||                                  \
    (defined(LIBRESSL_VERSION_NUMBER) &&                                       \
     LIBRESSL_VERSION_NUMBER < 0x2070000fL)
  printf("%s\n", SSLeay_version(SSLEAY_VERSION));
#else
  printf("%s\n", OpenSSL_version(OPENSSL_VERSION));
#endif
  return 0;
}

/* Print the SNI host name a URL address yields. */
static int st_sniname(httrackp *opt, int argc, char **argv) {
  int i;

  for (i = 0; i < argc; i++) {
    char host[256];

    if (hts_sni_hostname(argv[i], HTS_BUF(host)))
      printf("sni=%s\n", host);
    else
      printf("sni=none\n");
  }
  return 0;
}

/* Print the Basic value AUTH reads from each argument. */
static int print_basic_auth(httrackp *opt, int argc, char **argv,
                            const char *hook,
                            int (*auth)(httrackp *, const char *, hts_buf)) {
  char autorisation[1100];
  int i;

  if (argc < 1) {
    fprintf(stderr, "%s: needs an address argument\n", hook);
    return 1;
  }
  for (i = 0; i < argc; i++) {
    const int got = auth(opt, argv[i], HTS_BUF(autorisation));

    if (got > 0 && strlen(autorisation) > 64) /* long: print the length only */
      printf("auth=len%d\n", (int) strlen(autorisation));
    else if (got > 0)
      printf("auth=%s\n", autorisation);
    else
      printf("auth=%s\n", got < 0 ? "toolong" : "none");
  }
  return 0;
}

/* Print the Proxy-Authorization value a proxy name yields. */
static int st_proxyauth(httrackp *opt, int argc, char **argv) {
  return print_basic_auth(opt, argc, argv, "proxyauth", hts_basic_auth_value);
}

/* Print the Authorization value a stored address yields. */
static int st_adrauth(httrackp *opt, int argc, char **argv) {
  return print_basic_auth(opt, argc, argv, "adrauth", hts_adr_basic_auth_value);
}

/* Print what a PASV or EPSV reply parses into, or "refused". */
static int st_ftppasv(httrackp *opt, int argc, char **argv) {
  char ip[64];
  int port = -1;

  if (argc != 2 ||
      (strcmp(argv[0], "pasv") != 0 && strcmp(argv[0], "epsv") != 0)) {
    fprintf(stderr, "ftp-pasv: needs pasv|epsv and a reply line\n");
    return 1;
  }
  strcpybuff(ip, "-");
  if (strcmp(argv[0], "pasv") == 0 ? ftp_parse_pasv(argv[1], HTS_BUF(ip), &port)
                                   : ftp_parse_epsv(argv[1], &port))
    printf("ip=%s port=%d\n", ip, port);
  else
    printf("refused port=%d\n", port);
  return 0;
}

static int st_proxyurl(httrackp *opt, int argc, char **argv) {
  char BIGSTK name[HTS_URLMAXSIZE * 2];
  size_t size = sizeof(name);
  int port = -1;

  // a smaller size shows where a long name is cut
  if (argc > 1) {
    char *end;
    const unsigned long n = strtoul(argv[1], &end, 10);

    if (*end != '\0' || n == 0 || n >= size) {
      fprintf(stderr, "proxyurl: size must be 1 to %u\n", (unsigned) size - 1);
      return 1;
    }
    size = (size_t) n;
  }
  hts_parse_proxy(argv[0], hts_buf_at(name, size), &port);
  // host= is the resolved host (scheme/userinfo stripped); kind= the transport
  printf("name=%s port=%d host=%s kind=%s\n", name, port,
         jump_identification_const(name),
         hts_proxy_is_socks(name)     ? "socks"
         : hts_proxy_is_connect(name) ? "connect"
                                      : "http");
  return 0;
}

/* Scripted SOCKS5 server: no-auth method reply, then a success CONNECT reply
   carrying the given ATYP address, then a sentinel origin byte the handshake
   must leave unread (an off-by-one in the reply framing eats it). */
static size_t socks5_reply(unsigned char *buf, unsigned char atyp,
                           const unsigned char *addr, size_t addrlen) {
  size_t n = 0;

  buf[n++] = 0x05;
  buf[n++] = 0x00; /* method: no authentication */
  buf[n++] = 0x05;
  buf[n++] = 0x00; /* REP: succeeded */
  buf[n++] = 0x00;
  buf[n++] = atyp;
  memcpy(buf + n, addr, addrlen);
  n += addrlen;
  buf[n++] = 0x1f;
  buf[n++] = 0x90; /* BND.PORT */
  buf[n++] = 0xAA; /* sentinel */
  return n;
}

#define SOCKS5_SENTINEL_LEFT(io, len) ((io).consumed == (len) - 1)

static int st_socks5(httrackp *opt, int argc, char **argv) {
  static const unsigned char v4[4] = {127, 0, 0, 1};
  static const unsigned char v6[16] = {0};
  static const unsigned char domain[6] = {5, 'p', 'r', 'o', 'x', 'y'};
  const char *const proxy = "socks5://127.0.0.1";
  unsigned char script[64];
  socks5_test_io io;
  size_t len;

  /* each reply address type is drained exactly, sentinel untouched */
  len = socks5_reply(script, 0x01, v4, sizeof(v4));
  io.reply = script;
  io.reply_len = len;
  assertf(socks5_handshake_scripted(opt, "origin.test", proxy, &io));
  assertf(SOCKS5_SENTINEL_LEFT(io, len));
  /* the greeting offers no-auth only, and the origin goes out by name, port 80
   */
  assertf(io.sent_len == 3 + 7 + 11);
  assertf(memcmp(io.sent, "\x05\x01\x00", 3) == 0);
  assertf(memcmp(io.sent + 3, "\x05\x01\x00\x03\x0borigin.test\x00\x50", 18) ==
          0);

  len = socks5_reply(script, 0x04, v6, sizeof(v6));
  io.reply = script;
  io.reply_len = len;
  assertf(socks5_handshake_scripted(opt, "origin.test", proxy, &io));
  assertf(SOCKS5_SENTINEL_LEFT(io, len));

  len = socks5_reply(script, 0x03, domain, sizeof(domain));
  io.reply = script;
  io.reply_len = len;
  assertf(socks5_handshake_scripted(opt, "origin.test", proxy, &io));
  assertf(SOCKS5_SENTINEL_LEFT(io, len));

  /* an unknown address type has no known length: fail, never guess */
  len = socks5_reply(script, 0x02, v4, sizeof(v4));
  io.reply = script;
  io.reply_len = len;
  assertf(!socks5_handshake_scripted(opt, "origin.test", proxy, &io));

  /* truncated frames (here: no BND.PORT) fail instead of over-reading */
  len = socks5_reply(script, 0x01, v4, sizeof(v4)) - 3;
  io.reply = script;
  io.reply_len = len;
  assertf(!socks5_handshake_scripted(opt, "origin.test", proxy, &io));

  /* explicit origin port is encoded big-endian (8443 = 0x20fb) */
  len = socks5_reply(script, 0x01, v4, sizeof(v4));
  io.reply = script;
  io.reply_len = len;
  assertf(socks5_handshake_scripted(opt, "origin.test:8443", proxy, &io));
  assertf(memcmp(io.sent + io.sent_len - 2, "\x20\xfb", 2) == 0);

  /* 4294967376 overflows sscanf("%d") into 80, and must be refused (#614). */
  {
    static const char *const bad[] = {"origin.test:4294967376",
                                      "origin.test:80x", "origin.test:+80",
                                      "origin.test: 80", "origin.test:8.0"};
    size_t k;

    for (k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
      len = socks5_reply(script, 0x01, v4, sizeof(v4));
      io.reply = script;
      io.reply_len = len;
      assertf(!socks5_handshake_scripted(opt, bad[k], proxy, &io));
      assertf(io.sent_len == 0);
    }
  }

  /* a control byte in the host would be a field of its own in the ATYP=domain
     request; the port that follows it must not hide it (#1010) */
  {
    static const char *const hostile[] = {"ori\rgin.test", "ori\rgin.test:80"};
    size_t k;

    for (k = 0; k < sizeof(hostile) / sizeof(hostile[0]); k++) {
      len = socks5_reply(script, 0x01, v4, sizeof(v4));
      io.reply = script;
      io.reply_len = len;
      assertf(!socks5_handshake_scripted(opt, hostile[k], proxy, &io));
      assertf(io.sent_len == 0);
    }
  }

  /* credentials: split on the first colon of the escaped userinfo, so %3a stays
     inside the username and a colon in the password is not a delimiter */
  {
    static const unsigned char auth_script[] = {
        0x05, 0x02,             /* method: user/pass */
        0x01, 0x00,             /* auth: success */
        0x05, 0x00, 0x00, 0x01, /* REP: succeeded, ATYP ipv4 */
        127,  0,    0,    1,    0x1f, 0x90, 0xAA};

    io.reply = auth_script;
    io.reply_len = sizeof(auth_script);
    assertf(socks5_handshake_scripted(opt, "origin.test",
                                      "socks5://us%3aer:p:ass@127.0.0.1", &io));
    assertf(SOCKS5_SENTINEL_LEFT(io, sizeof(auth_script)));
    assertf(memcmp(io.sent, "\x05\x02\x00\x02", 4) == 0);
    assertf(memcmp(io.sent + 4, "\x01\x05us:er\x05p:ass", 13) == 0);
  }

  /* a proxy demanding auth we cannot provide, and one refusing every method */
  io.reply = (const unsigned char *) "\x05\x02";
  io.reply_len = 2;
  assertf(!socks5_handshake_scripted(opt, "origin.test", proxy, &io));
  io.reply = (const unsigned char *) "\x05\xff";
  io.reply_len = 2;
  assertf(!socks5_handshake_scripted(opt, "origin.test", proxy, &io));

  /* a refused CONNECT is an error, not a tunnel */
  io.reply = (const unsigned char
                  *) "\x05\x00\x05\x05\x00\x01\x7f\x00\x00\x01\x1f\x90";
  io.reply_len = 12;
  assertf(!socks5_handshake_scripted(opt, "origin.test", proxy, &io));

  /* over-long host or credentials are rejected before anything is sent */
  {
    char host[512];
    char name[1024];
    size_t i;

    host[0] = '\0';
    for (i = 0; i < 256; i++)
      strcatbuff(host, "a");
    io.reply = script;
    io.reply_len = len;
    assertf(!socks5_handshake_scripted(opt, host, proxy, &io));
    assertf(io.sent_len == 0);

    strcpybuff(name, "socks5://user:");
    for (i = 0; i < 256; i++)
      strcatbuff(name, "p");
    strcatbuff(name, "@127.0.0.1");
    io.reply = script;
    io.reply_len = len;
    assertf(!socks5_handshake_scripted(opt, "origin.test", name, &io));
    assertf(io.sent_len == 0);
  }

  /* every field at its 255-byte limit fits the frames exactly (ASan) */
  {
    unsigned char big[300];
    unsigned char maxdomain[1 + 255];
    unsigned char auth[2 + 2 + 10];
    char host[256];
    char name[600];

    memset(maxdomain, 'd', sizeof(maxdomain));
    maxdomain[0] = 0xFF;
    len = socks5_reply(big, 0x03, maxdomain, sizeof(maxdomain));
    io.reply = big;
    io.reply_len = len;
    assertf(socks5_handshake_scripted(opt, "origin.test", proxy, &io));
    assertf(SOCKS5_SENTINEL_LEFT(io, len));

    memset(host, 'h', 255);
    host[255] = '\0';
    len = socks5_reply(script, 0x01, v4, sizeof(v4));
    io.reply = script;
    io.reply_len = len;
    assertf(socks5_handshake_scripted(opt, host, proxy, &io));
    assertf(io.sent_len == 3 + 7 + 255);

    strcpybuff(name, "socks5://");
    memset(name + 9, 'u', 255);
    name[9 + 255] = ':';
    memset(name + 9 + 256, 'p', 255);
    name[9 + 511] = '\0';
    strcatbuff(name, "@127.0.0.1");
    memcpy(auth, "\x05\x02\x01\x00\x05\x00\x00\x01\x7f\x00\x00\x01\x1f\x90",
           sizeof(auth));
    io.reply = auth;
    io.reply_len = sizeof(auth);
    assertf(socks5_handshake_scripted(opt, "origin.test", name, &io));
    assertf(io.consumed == sizeof(auth));
    assertf(io.sent_len == 4 + 3 + 255 + 255 + 7 + 11);
  }

  /* ATYP=domain cannot carry an IPv6 literal, so a bracketed origin fails. */
  io.reply = script;
  io.reply_len = len;
  assertf(!socks5_handshake_scripted(opt, "[::1]", proxy, &io));
  assertf(io.sent_len == 0);
  assertf(strstr(io.msg, "IPv6") != NULL);
  io.reply = script;
  io.reply_len = len;
  assertf(!socks5_handshake_scripted(opt, "[2001:db8::1]:8443", proxy, &io));
  assertf(io.sent_len == 0);
  assertf(strstr(io.msg, "IPv6") != NULL);

  printf("socks5 self-test OK\n");
  return 0;
}

/* Is the poison guard (non-zero, so a stray NUL shows) intact? */
static hts_boolean st_addrport_intact(hts_span guard) {
  size_t i;

  for (i = 0; i < guard.len; i++) {
    if (guard.p[i] != 'Z')
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* The longest text its family has: 255.255.255.255, or the IPv6 address
   inet_ntop cannot compress. */
static void st_addrport_longest(SOCaddr *addr, int family, unsigned int port) {
  (void) family;
  memset(addr, 0, sizeof(*addr));
#if HTS_INET6 != 0
  if (family == AF_INET6) {
    addr->m_addr.in6.sin6_family = AF_INET6;
    memset(&addr->m_addr.in6.sin6_addr, 0xff,
           sizeof(addr->m_addr.in6.sin6_addr));
  } else
#endif
  {
    addr->m_addr.in.sin_family = AF_INET;
    memset(&addr->m_addr.in.sin_addr, 0xff, sizeof(addr->m_addr.in.sin_addr));
  }
  SOCaddr_initport(*addr, port);
}

/* The formatter proxytrack's getip() relies on (#1493). */
static void st_addrport_case(int family, unsigned int port,
                             const char *expected) {
  const size_t guard = 16;
  const size_t reserved = sizeof(":65535") - 1;
  const size_t full = SOCADDR_INETNTOA_PORT_SIZE;
  char *arena = malloct(full + guard);
  char wantport[8];
  SOCaddr addr;
  size_t size;

  assertf(arena != NULL);
  st_addrport_longest(&addr, family, port);
  snprintf(wantport, sizeof(wantport), ":%u", port);

  /* the declared capacity holds the longest host AND the longest port */
  memset(arena, 'Z', full + guard);
  assertf(SOCaddr_inetntoa_port(arena, full, addr));
  assertf(strcmp(arena, expected) == 0);
  assertf(st_addrport_intact(hts_span_at(arena + full, guard)));

  /* no capacity is overrun or loses the port to a long host */
  for (size = 1; size <= full; size++) {
    const hts_boolean ok = SOCaddr_inetntoa_port(arena, size, addr);

    memset(arena, 'Z', full + guard);
    assertf(SOCaddr_inetntoa_port(arena, size, addr) == ok);
    /* before strlen, or a run with no terminator reads off the allocation */
    assertf(memchr(arena, '\0', size) != NULL);
    assertf(strlen(arena) < size);
    assertf(st_addrport_intact(hts_span_at(arena + size, full + guard - size)));
    if (size <= reserved) {
      /* too small for the port at all: refuse, rather than clip it to "6553" */
      assertf(!ok);
      assertf(arena[0] == '\0');
    } else {
      assertf(strstr(arena, wantport) != NULL);
    }
  }
  freet(arena);
}

static int st_addrport(httrackp *opt, int argc, char **argv) {
  st_addrport_case(AF_INET, 65535, "255.255.255.255:65535");
  /* 65535 is byte-swap invariant, so a dropped ntohs() needs this one */
  st_addrport_case(AF_INET, 8080, "255.255.255.255:8080");
#if HTS_INET6 != 0
  st_addrport_case(AF_INET6, 65535,
                   "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff:65535");
  st_addrport_case(AF_INET6, 8080,
                   "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff:8080");
#endif
  printf("addrport self-test OK\n");
  return 0;
}

/* Connected stream pair over loopback; Windows has no socketpair(). A
   non-zero bufsize pins both buffers, the receive one before connect() so the
   window starts small. */
static int st_socketpair_sized(T_SOC sv[2], int bufsize) {
  struct sockaddr_in sa;
  socklen_t len = sizeof(sa);
  T_SOC srv, cli, acc;

  memset(&sa, 0, sizeof(sa));
  sa.sin_family = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if ((srv = (T_SOC) socket(AF_INET, SOCK_STREAM, 0)) == INVALID_SOCKET)
    return -1;
  if (bind(srv, (struct sockaddr *) &sa, sizeof(sa)) != 0 ||
      listen(srv, 1) != 0 ||
      getsockname(srv, (struct sockaddr *) &sa, &len) != 0) {
    deletesoc(srv);
    return -1;
  }
  if ((cli = (T_SOC) socket(AF_INET, SOCK_STREAM, 0)) == INVALID_SOCKET) {
    deletesoc(srv);
    return -1;
  }
  if ((bufsize != 0 &&
       setsockopt(cli, SOL_SOCKET, SO_RCVBUF, (const void *) &bufsize,
                  sizeof(bufsize)) != 0) ||
      connect(cli, (struct sockaddr *) &sa, sizeof(sa)) != 0 ||
      (acc = (T_SOC) accept(srv, NULL, NULL)) == INVALID_SOCKET) {
    deletesoc(cli);
    deletesoc(srv);
    return -1;
  }
  deletesoc(srv);
  if (bufsize != 0 &&
      setsockopt(acc, SOL_SOCKET, SO_SNDBUF, (const void *) &bufsize,
                 sizeof(bufsize)) != 0) {
    deletesoc(acc);
    deletesoc(cli);
    return -1;
  }
  sv[0] = acc;
  sv[1] = cli;
  return 0;
}

static int st_socketpair(T_SOC sv[2]) { return st_socketpair_sized(sv, 0); }

static uint64_t st_fnv(uint64_t h, const void *p, size_t n) {
  size_t i;

  for (i = 0; i < n; i++)
    h = (h ^ ((const unsigned char *) p)[i]) * 1099511628211ULL;
  return h;
}

/* Reads stream from s as back_wait() does, calling http_xfread1() only while s
   is readable. Returns a hash of the final call's result, the stored line
   buffer and the bytes left on s. */
static uint64_t st_xfread_digest(T_SOC sv[2], hts_span stream, int bufl) {
  const int len = (int) stream.len;
  uint64_t h = 1469598103934665603ULL;
  htsblk r;
  LLint ret = 0;
  char rest[64];
  int n;

  assertf(send(sv[0], stream.p, len, 0) == len);
  /* macOS loopback delivers asynchronously, and the reads below never wait */
  if (len > 0) {
    char *seen = malloct((size_t) len);
    const time_t deadline = time(NULL) + 10;

    assertf(seen != NULL);
    while ((n = (int) recv(sv[1], seen, len, MSG_PEEK)) < len)
      assertf(n > 0 && time(NULL) < deadline);
    freet(seen);
  }
  hts_init_htsblk(&r);
  r.soc = sv[1];
  while (check_readinput(&r)) {
    ret = http_xfread1(&r, bufl);
    h = st_fnv(h, &ret, sizeof(ret));
    if (ret < 0 || (r.size >= 1 && r.adr[r.size - 1] == '\n' &&
                    (bufl < 0 || (r.size >= 2 && r.adr[r.size - 2] == '\n'))))
      break;
  }
  if (r.adr != NULL) {
    h = st_fnv(h, &r.size, sizeof(r.size));
    h = st_fnv(h, r.adr, (size_t) r.size + 1);
  }
  while (check_readinput(&r) &&
         (n = (int) recv(sv[1], rest, sizeof(rest), 0)) > 0)
    h = st_fnv(h, rest, (size_t) n);
  r.soc = INVALID_SOCKET;
  freet(r.adr);
  return h;
}

/* The line modes read a peeked block in one go, and must leave the same lines
   and the same unread bytes as the bytewise fallback, over random streams. */
static int st_xfread_lines(httrackp *opt, int argc, char **argv) {
  static const char alphabet[] = "abc: \r\n\n\r\n";
  T_SOC peek[2], bytewise[2];
  char *stream = malloct(8600);
  uint32_t seed = 2241;
  int c, i;

  (void) opt;
  (void) argc;
  (void) argv;
  assertf(stream != NULL);
  assertf(st_socketpair(peek) == 0 && st_socketpair(bytewise) == 0);
  for (c = 0; c <= 2000; c++) {
    /* one stream in eight runs past the 8 KB line buffer */
    int len = c % 8 == 7 ? 8100 + c % 300 : c % 500;
    int bufl = c % 3 == 0 ? HTS_XFREAD_LINE : HTS_XFREAD_LINE_BLOCK;
    uint64_t a, b;

    /* The last case stops a call with the buffer one byte short of full, so
       the next call starts at the limit: 3 CRs and 8189 bytes fill 32 calls,
       then an LF opens the 33rd. */
    if (c == 2000) {
      len = 8195;
      bufl = HTS_XFREAD_LINE_BLOCK;
      memset(stream, 'x', (size_t) len);
      memset(stream, '\r', 3);
      stream[8192] = '\n';
      seed = 0;
    }
    for (i = 0; c < 2000 && i < len; i++) {
      seed = seed * 1103515245 + 12345;
      stream[i] = len > 8000 && (seed >> 16) % 64 != 0
                      ? 'x'
                      : alphabet[(seed >> 16) % (sizeof(alphabet) - 1)];
      /* a line-mode stream must hold no LF to reach the limit */
      if (len > 8000 && bufl == HTS_XFREAD_LINE && stream[i] == '\n')
        stream[i] = 'x';
    }
    a = st_xfread_digest(peek, hts_span_at(stream, (size_t) len), bufl);
    hts_peek_force_off(HTS_TRUE);
    b = st_xfread_digest(bytewise, hts_span_at(stream, (size_t) len), bufl);
    hts_peek_force_off(HTS_FALSE);
    if (a != b) {
      printf("xfread-lines: case %d (len %d, bufl %d) differs\n", c, len, bufl);
      freet(stream);
      return 1;
    }
  }
  /* each case reads at least once through the forced fallback */
  assertf(hts_xfread_bytewise_count() >= 2001);
  deletesoc(peek[0]);
  deletesoc(peek[1]);
  deletesoc(bytewise[0]);
  deletesoc(bytewise[1]);
  freet(stream);
  printf("xfread-lines self-test OK\n");
  return 0;
}

/* xfread-budget: one in-memory read of a body larger than bufl, with and
   without a Content-Length, prints the most bytes any single call took. */
static int st_xfread_budget(httrackp *opt, int argc, char **argv) {
  /* TAIL follows a known-length body and must stay unread. */
  enum { BODY = 20500, BUDGET = 1000, TAIL = 600 };

  char *body = malloct(BODY + TAIL);
  int known;

  (void) opt;
  (void) argc;
  (void) argv;
  assertf(body != NULL);
  memset(body, 'x', BODY + TAIL);
  for (known = 1; known >= 0; known--) {
    T_SOC sv[2];
    htsblk r;
    LLint most = 0;
    int calls = 0;
    int n;
    const time_t deadline = time(NULL) + 10;
    const int sent = known ? BODY + TAIL : BODY;

    assertf(st_socketpair(sv) == 0);
    assertf(send(sv[0], body, sent, 0) == sent);
    /* macOS loopback delivers asynchronously */
    while ((n = (int) recv(sv[1], body, sent, MSG_PEEK)) < sent)
      assertf(n > 0 && time(NULL) < deadline);
    hts_init_htsblk(&r);
    r.soc = sv[1];
    r.totalsize = known ? BODY : -1;
    while (r.size < BODY && calls < BODY) {
      const LLint before = r.size;

      assertf(http_xfread1(&r, BUDGET) != READ_ERROR);
      most = hts_max_i64(most, r.size - before);
      calls++;
    }
    printf("%s: size=%d calls=%d most=%d\n", known ? "known" : "unknown",
           (int) r.size, calls, (int) most);
    r.soc = INVALID_SOCKET;
    freet(r.adr);
    deletesoc(sv[0]);
    deletesoc(sv[1]);
  }
  freet(body);
  return 0;
}

static void socwait_delayed_send(void *arg) {
  Sleep(300);
  (void) send(*(T_SOC *) arg, "x", 1, 0);
}

/* sharedline CAP TEXT [open]: each line hts_shared_linputsoc() gives into an
   exact CAP-byte heap buffer, "!" before a cut one, then the last return.
   "open" keeps the writer open, so only a 1 s deadline ends the read. */
static int st_sharedline(httrackp *opt, int argc, char **argv) {
  char data[4096];
  const int cap = argc >= 2 ? atoi(argv[0]) : 0;
  const size_t len = argc >= 2 ? st_decode_body(argv[1], HTS_BUF(data)) : 0;
  const hts_boolean keep_open = argc >= 3 && strcmp(argv[2], "open") == 0;
  char *line;
  T_SOC sv[2];
  hts_boolean cut;
  int n;

  if (cap < 1 || cap > 1024) {
    fprintf(stderr, "sharedline: needs CAP (1..1024) TEXT\n");
    return 1;
  }
  line = malloct((size_t) cap);
  assertf(line != NULL && st_socketpair(sv) == 0);
  assertf(send(sv[0], data, (int) len, 0) == (int) len);
  if (!keep_open)
    deletesoc(sv[0]);
  while ((n = hts_shared_linputsoc(sv[1], hts_buf_at(line, (size_t) cap),
                                   time(NULL) + (keep_open ? 1 : 10), &cut)) >
         0) {
    assertf(line[n] == '\0');
    printf("%s[%s]", cut ? "!" : "", line);
  }
  printf("(%d)\n", n);
  if (keep_open)
    deletesoc(sv[0]);
  deletesoc(sv[1]);
  freet(line);
  return 0;
}

/* hts_url_absolute(): "http://" only before an authority-less adr, "/" only
   before a non-empty fil without one, and FALSE once clipped. */
static int st_urlabsolute(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *adr, *fil, *want;
    size_t cap;
    hts_boolean fit;
  } cases[] = {
      {"example.com", "/a.html", "http://example.com/a.html", 64, HTS_TRUE},
      {"h/a//b", "", "http://h/a//b", 64, HTS_TRUE},
      {"FTP://h", "a", "FTP://h/a", 64, HTS_TRUE},
      {"file://", "C:/dir/x.html", "file:///C:/dir/x.html", 64, HTS_TRUE},
      {"//example.com", "/x", "//example.com/x", 64, HTS_TRUE},
      {"example.com:8080/p", "", "http://example.com:8080/p", 64, HTS_TRUE},
      {"ftp://h", "a", "ftp://h/a", 64, HTS_TRUE},
      {"h", "/a", "http://h/a", 11, HTS_TRUE},
      {"h", "/ab", "http://h/a", 11, HTS_FALSE},
  };

  size_t i;
  int err = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char out[64];

    ST_CHECK(err, hts_url_absolute(hts_buf_at(out, cases[i].cap), cases[i].adr,
                                   cases[i].fil) == cases[i].fit &&
                      strcmp(out, cases[i].want) == 0);
  }
  {
    char out[64];

    hts_link_url_nologin("file://", "C:/dir/x.html", HTS_BUF(out));
    ST_CHECK(err, strcmp(out, "file:///C:/dir/x.html") == 0);
    hts_link_url_bare("file://", "C:/dir/x.html", HTS_BUF(out));
    ST_CHECK(err, strcmp(out, "file:///C:/dir/x.html") == 0);
  }
  printf("%s\n", err == 0 ? "ok" : "failed");
  return err;
}

/* Each wait watches its own direction: a fresh, empty socket is writable and
   not readable. check_readinput polls, and the _t forms wait up to timeout. */
static int st_socwait(httrackp *opt, int argc, char **argv) {
  T_SOC sv[2];
  htsblk r;
  TStamp t0, dt;

  assertf(st_socketpair(sv) == 0);
  memset(&r, 0, sizeof(r));
  r.soc = sv[1];
  assertf(check_readinput_t(sv[1], 0) == 0);
  t0 = mtime_local();
  assertf(check_readinput(&r) == 0);
  assertf(mtime_local() - t0 < 500);
  assertf(check_writeinput_t(sv[1], 0) == 1);
  t0 = mtime_local();
  assertf(check_readinput_t(sv[1], 1) == 0);
  dt = mtime_local() - t0;
  assertf(dt >= 900 && dt < 5000);
  assertf(hts_newthread_checked(socwait_delayed_send, &sv[0]) == 0);
  t0 = mtime_local();
  assertf(check_readinput_t(sv[1], 10) == 1);
  dt = mtime_local() - t0;
  assertf(dt >= 200 && dt < 5000);
  htsthread_wait();
  assertf(check_readinput(&r) == 1);
  r.soc = INVALID_SOCKET;
  assertf(check_readinput(&r) == 0);
  assertf(check_readinput_t(INVALID_SOCKET, 0) == 0);
  assertf(check_writeinput_t(INVALID_SOCKET, 0) == 0);
  deletesoc(sv[0]);
  deletesoc(sv[1]);
  printf("socwait self-test OK\n");
  return 0;
}

#ifndef _WIN32
/* Drop the peer so a write gets EPIPE, because SO_LINGER with a zero timeout
   asks for a RST rather than a FIN. GNU/Hurd's pfinet sends a FIN anyway. */
static void st_kill_peer(T_SOC soc) {
  struct linger lg;

  lg.l_onoff = 1;
  lg.l_linger = 0;
  /* Checked, so a host that refuses the option says so here rather than
     through the writes further down. */
  assertf(setsockopt(soc, SOL_SOCKET, SO_LINGER, (const char *) &lg,
                     sizeof(lg)) == 0);
  deletesoc(soc);
}

/* The test restores SIGPIPE's default, which httrack ignores (#1689). */
static int st_sigpipe(httrackp *opt, int argc, char **argv) {
  void (*inherited)(int);
  T_SOC sv[2];
  htsblk r;
  char discard[1];
  hts_boolean fin_only;
  int i, n;

  inherited = signal(SIGPIPE, SIG_DFL);
  assertf(inherited != SIG_ERR);

  /* The write path: sendc() to a peer that is gone must report the failure
     rather than end the process. */
  assertf(st_socketpair(sv) == 0);
  st_kill_peer(sv[0]);
  memset(&r, 0, sizeof(r));
  r.soc = sv[1];
  /* This is the only cover on macOS, where HTS_MSG_NOSIGNAL is 0. */
  socket_set_nosigpipe(sv[1]);
  /* Wait for the peer to go, because Darwin hands loopback input to another
     thread. */
  assertf(check_readinput_t(sv[1], 10) == 1);
  n = (int) recv(sv[1], discard, sizeof(discard), 0);
  assertf(n <= 0);
  fin_only = n == 0 ? HTS_TRUE : HTS_FALSE;
  /* GNU/Hurd's pfinet never answers a FIN, so shut this half here (#1717). */
  if (fin_only)
    assertf(shutdown(sv[1], SHUT_WR) == 0);
  /* Twice, because a platform that re-reports ECONNRESET on the first still
     owes EPIPE on the second. */
  for (i = 0; i < 2; i++) {
    errno = 0;
    assertf(sendc(&r, "GET / HTTP/1.0\r\n\r\n") < 0);
#ifndef _WIN32
    /* htsproxy.c reads this errno, so code after the send must keep it. */
    assertf(errno == EPIPE || errno == ECONNRESET || errno == ENOTCONN);
#endif
  }
  deletesoc(sv[1]);

#ifdef HAVE_SIGTIMEDWAIT
  /* Darwin has no sigtimedwait, so the mask is a no-op there and the socket
     option is what covers the writes. */
  {
    sigset_t pipeset, pending, saved, now;
    sigpipe_mask m;
    int caught;

    assertf(sigemptyset(&pipeset) == 0 && sigaddset(&pipeset, SIGPIPE) == 0);
    /* Block a second signal to check the restore puts the whole mask back. */
    assertf(sigemptyset(&now) == 0 && sigaddset(&now, SIGUSR2) == 0);
    assertf(HTS_SIGMASK(SIG_BLOCK, &now, &saved) == 0);

    /* It holds SIGPIPE off this thread and puts the mask back. */
    sigpipe_hold(&m);
    assertf(m.held == 1 && m.was_pending == 0);
    assertf(raise(SIGPIPE) == 0);
    assertf(sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) == 1);
    sigpipe_release(&m);
    assertf(sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) == 0);
    assertf(HTS_SIGMASK(SIG_SETMASK, NULL, &now) == 0);
    assertf(sigismember(&now, SIGPIPE) == 0 && sigismember(&now, SIGUSR2) == 1);

    /* One the host queued is the host's, so the mask leaves it alone. */
    assertf(HTS_SIGMASK(SIG_BLOCK, &pipeset, NULL) == 0);
    assertf(raise(SIGPIPE) == 0);
    sigpipe_hold(&m);
    assertf(m.was_pending == 1);
    sigpipe_release(&m);
    assertf(sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) == 1);
    assertf(sigwait(&pipeset, &caught) == 0 && caught == SIGPIPE);
    assertf(HTS_SIGMASK(SIG_SETMASK, &saved, NULL) == 0);
  }
#endif

  /* Read it back, or a sibling self-test inherits whatever we left. */
  assertf(signal(SIGPIPE, inherited) != SIG_ERR);
  assertf(signal(SIGPIPE, SIG_DFL) == inherited);
  assertf(signal(SIGPIPE, inherited) == SIG_DFL);
  printf("sigpipe self-test OK\n");
  return 0;
}
#endif

/* get_ftp_line must bound a hostile reply into its 1024-byte buffer, clip it
   into the caller's, and report each failure as a status, never as a reply. */
static int st_ftpline(httrackp *opt, int argc, char **argv) {
  T_SOC sv[2];
  char line[2048];
  char flood[4096];

  memset(flood, 'x', sizeof(flood));
  assertf(st_socketpair(sv) == 0);
  // the 4136-byte replies fit the loopback send buffer, so no reader is needed
  assertf(send(sv[1], "220-", 4, 0) == 4); // a continuation line is discarded
  assertf(send(sv[1], flood, (int) sizeof(flood), 0) == (int) sizeof(flood));
  assertf(send(sv[1], "\r\n220 short reply\r\n221 goodbye\r\n", 32, 0) == 32);
  assertf(send(sv[1], "250 cut", 7, 0) == 7);
  deletesoc(sv[1]);
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) == HTS_FTP_LINE_OK);
  assertf(strcmp(line, "220 short reply") == 0);
  memset(line, '#', sizeof(line)); // a zero canary would hide a stray NUL
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF_N(line, 8), 5, NULL) ==
          HTS_FTP_LINE_OK);
  assertf(strcmp(line, "221 goo") == 0 && line[8] == '#' && line[63] == '#');
  // the peer closed mid-reply: an error, and no text a parser could read
  memset(line, '#', sizeof(line));
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) ==
          HTS_FTP_LINE_ERROR);
  assertf(line[0] == '\0' && line[1] == '#');
  assertf(get_ftp_line(NULL, sv[0], hts_buf_none(), 5, NULL) ==
          HTS_FTP_LINE_ERROR);
  deletesoc(sv[0]);

  // an over-long final line, a long path echoed in a 150, is clipped and read
  assertf(st_socketpair(sv) == 0);
  assertf(send(sv[1], "150 ", 4, 0) == 4);
  assertf(send(sv[1], flood, (int) sizeof(flood), 0) == (int) sizeof(flood));
  assertf(send(sv[1], "\r\n\0\0\0\r\n", 7, 0) == 7);
  memset(line, '#', sizeof(line));
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) == HTS_FTP_LINE_OK);
  assertf(strlen(line) == 1023 && line[1022] == 'x' && line[1024] == '#');
  // a line of NUL bytes holds no reply code
  memset(line, '#', sizeof(line));
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) ==
          HTS_FTP_LINE_ERROR);
  assertf(line[0] == '\0' && line[1] == '#');
  deletesoc(sv[1]);
  deletesoc(sv[0]);

  // RFC 959 framing: a multiline reply ends on its opener's code
  assertf(st_socketpair(sv) == 0);
  {
    static const char replies[] = "123-x\r\n456 not the end\r\n123-more\r\n"
                                  "123done\r\n1234\r\n123 done\r\n"
                                  "124-x\r\n124\r\n200\r\n22\r\n";
    assertf(send(sv[1], replies, (int) sizeof(replies) - 1, 0) ==
            (int) sizeof(replies) - 1);
  }
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) == HTS_FTP_LINE_OK);
  assertf(strcmp(line, "123 done") == 0);
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) == HTS_FTP_LINE_OK);
  assertf(strcmp(line, "124") == 0); // a bare code closes a multiline reply
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) == HTS_FTP_LINE_OK);
  assertf(strcmp(line, "200") == 0); // a bare code is still a code
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) ==
          HTS_FTP_LINE_ERROR);
  deletesoc(sv[1]);
  deletesoc(sv[0]);
  {
    static const char *const bad[] = {"1\r\n", "abc text\r\n", "2200 x\r\n",
                                      "22a ok\r\n", "220_ok\r\n"};
    size_t k;

    for (k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
      assertf(st_socketpair(sv) == 0);
      assertf(send(sv[1], bad[k], (int) strlen(bad[k]), 0) ==
              (int) strlen(bad[k]));
      assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) ==
              HTS_FTP_LINE_ERROR);
      deletesoc(sv[1]);
      deletesoc(sv[0]);
    }
  }

  // control bytes past the code never reach the log the reply text goes to
  assertf(st_socketpair(sv) == 0);
  assertf(send(sv[1],
               "530 a\x1b[2Kb\tc\x07"
               "d\r\n",
               16, 0) == 16);
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 5, NULL) == HTS_FTP_LINE_OK);
  assertf(strcmp(line, "530 a[2Kbcd") == 0);
  deletesoc(sv[1]);
  deletesoc(sv[0]);

  // a silent peer times out; sv[1] stays open, so this is not a close
  assertf(st_socketpair(sv) == 0);
  assertf(send(sv[1], "220 par", 7, 0) == 7);
  memset(line, '#', sizeof(line));
  assertf(get_ftp_line(NULL, sv[0], HTS_BUF(line), 1, NULL) ==
          HTS_FTP_LINE_TIMEOUT);
  assertf(line[0] == '\0' && line[1] == '#');
  deletesoc(sv[1]);
  deletesoc(sv[0]);
  printf("ftp-line self-test OK (bounded %d-byte reply)\n",
         (int) sizeof(flood));
  return 0;
}

/* get_datasocket() listens on the address the host name resolves to, and its
   PORT or EPRT command names that address and the port in host order. */
static int st_ftp_datasocket(httrackp *opt, int argc, char **argv) {
  char host[256 + 2];
  char line[1024];
  char want[1024];
  char dot[256 + 2];
  SOCaddr addr, bound;
  SOClen len = SOCaddr_capacity(bound);
  T_SOC srv, cli, acc;
  int port;

  /* a host whose own name gives no bindable address has no active mode */
  memset(&addr, 0, sizeof(addr));
  if (gethostname(host, 256) != 0 ||
      hts_dns_resolve_nocache(host, &addr) == NULL ||
      (cli = (T_SOC) socket(SOCaddr_sinfamily(addr), SOCK_STREAM, 0)) ==
          INVALID_SOCKET) {
    printf("ftp-datasocket self-test SKIP (no address for the host name)\n");
    return 0;
  }
  if (bind(cli, &SOCaddr_sockaddr(addr), SOCaddr_size(addr)) != 0) {
    deletesoc(cli);
    printf("ftp-datasocket self-test SKIP (no address for the host name)\n");
    return 0;
  }
  deletesoc(cli);

  memset(line, 'x', sizeof(line) - 1);
  line[sizeof(line) - 1] = '\0';
  srv = get_datasocket(HTS_BUF(line));
  assertf(srv != INVALID_SOCKET);
  assertf(getsockname(srv, &SOCaddr_sockaddr(bound), &len) == 0);
  port = ntohs(SOCaddr_sinport(bound));
  assertf(port != 0);
  /* the listener sits on the resolved address, which PORT/EPRT then names */
  SOCaddr_inetntoa(dot, sizeof(dot), addr);
  SOCaddr_inetntoa(want, sizeof(want), bound);
  assertf(strcmp(dot, want) == 0);
#if HTS_INET6 == 0
  {
    char *p;

    for (p = dot; *p != '\0'; p++) {
      if (*p == '.')
        *p = ',';
    }
  }
  snprintf(want, sizeof(want), "PORT %s,%d,%d", dot, port >> 8, port & 0xff);
#else
  snprintf(want, sizeof(want), "EPRT |%c|%s|%d|", SOCaddr_getproto(bound), dot,
           port);
#endif
  if (strcmp(line, want) != 0) {
    printf("ftp-datasocket: sent \"%s\", expected \"%s\"\n", line, want);
    fflush(stdout);
  }
  assertf(strcmp(line, want) == 0);

  /* the socket listens, so the server's data connection gets through */
  cli = (T_SOC) socket(SOCaddr_sinfamily(bound), SOCK_STREAM, 0);
  assertf(cli != INVALID_SOCKET);
  assertf(connect(cli, &SOCaddr_sockaddr(bound), SOCaddr_size(bound)) == 0);
  acc = (T_SOC) accept(srv, NULL, NULL);
  assertf(acc != INVALID_SOCKET);
  deletesoc(acc);
  deletesoc(cli);
  deletesoc(srv);
  printf("ftp-datasocket self-test OK (%.4s names the listening port)\n", want);
  return 0;
}

/* ftp_decode_path: the path sent is the one the saved name was built from. */
static int st_ftppath(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *in, *out; /* out NULL: refused */
  } rows[] = {
      {"/pub/a.txt", "/pub/a.txt"},
      {"/pub/report.html?.txt", "/pub/report.html"}, /* no query in FTP */
      {"/pub/page.html?/../note.txt", "/pub/page.html"},
      {"/pub/?x/", "/pub/"},
      {"/pub/what%3F.txt", "/pub/what?.txt"}, /* a '?' of the name */
      {"/pub/x?%00", "/pub/x"},               /* the query is never sent */
      {"/pub/a%4?b", "/pub/a%4"},             /* an escape cut by the '?' */
      {"/pub/u%25%34%31", "/pub/u%41"},       /* decoded once */
      {"/pub/h%E9", "/pub/h\xE9"},
      {"/pub/comments.txt%00.html", NULL}, /* would fetch comments.txt */
      {"/pub/dir/%00z.html", NULL},
      {"/f%0d%0aDELE%20x", NULL},
  };

  char path[32], poison[sizeof(path)];
  size_t r;

  memset(poison, '#', sizeof(poison));
  for (r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
    const hts_boolean ok = ftp_decode_path(rows[r].in, HTS_BUF(path));

    assertf(ok == (rows[r].out != NULL ? HTS_TRUE : HTS_FALSE));
    assertf(ok ? strcmp(path, rows[r].out) == 0 : path[0] == '\0');
  }
  /* 15 bytes fit 16, 16 do not, and nothing is written past the 16 */
  for (r = 15; r <= 16; r++) {
    char in[3 * 16 + 1];
    size_t i;

    for (i = 0; i < r; i++)
      memcpy(in + 3 * i, "%61", 4);
    memcpy(path, poison, sizeof(path));
    assertf(ftp_decode_path(in, HTS_BUF_N(path, 16)) ==
            (r < 16 ? HTS_TRUE : HTS_FALSE));
    assertf(r == 16 ? path[0] == '\0' : strlen(path) == r);
    assertf(memcmp(path + 16, poison, sizeof(path) - 16) == 0);
  }
  printf("ftp-path self-test OK\n");
  return 0;
}

/* ftp_split_userpass: the split, the decode, and userinfo refused rather than
   clipped into another account's name (#1032). */
static int st_ftpuser(httrackp *opt, int argc, char **argv) {
  static const size_t caps[] = {16, 256}; /* asymmetric: a shared bound shows */
  char ubuf[256 + 32], pbuf[sizeof(ubuf)], poison[sizeof(ubuf)];
  char in[2 * 256 + 8];
  size_t c, over;

  memset(poison, '#', sizeof(poison));
  {
    const char ok[] = "bob:secret@host/f"; // '@' at index 10

    assertf(ftp_split_userpass(hts_span_at(ok, 10), HTS_BUF(ubuf),
                               HTS_BUF(pbuf)) == HTS_TRUE);
    assertf(strcmp(ubuf, "bob") == 0);
    assertf(strcmp(pbuf, "secret") == 0);
  }
  {
    const char ok[] = "bob@host/f"; // no password: the '@' still ends the user

    assertf(ftp_split_userpass(hts_span_at(ok, 3), HTS_BUF(ubuf),
                               HTS_BUF(pbuf)) == HTS_TRUE);
    assertf(strcmp(ubuf, "bob") == 0);
    assertf(pbuf[0] == '\0');
  }
  {
    const char ok[] = "u@relay:pw@gw/f"; // only the last '@' ends the userinfo

    assertf(ftp_split_userpass(hts_span_at(ok, 10), HTS_BUF(ubuf),
                               HTS_BUF(pbuf)) == HTS_TRUE);
    assertf(strcmp(ubuf, "u@relay") == 0);
    assertf(strcmp(pbuf, "pw") == 0);
  }
  {
    /* decoded like HTTP Basic; split on the raw colon, as SOCKS5 does */
    static const struct {
      const char *in, *user, *pass; /* user NULL: refused */
    } rows[] = {
        {"us%40er:p%3Ass@", "us@er", "p:ss"},
        {"a%3Ab:c@", "a:b", "c"},
        {"@", "", ""},              /* "ftp://@host": empty userinfo */
        {"%41%4:%4@", "A%4", "%4"}, /* an escape cut by its field stays */
        {"%zz%2:x%7@", "%zz%2", "x%7"},
        {"u%25%34%31@", "u%41", ""}, /* decoded once, not twice */
        {"u%0D%0AQUIT:p@", NULL, NULL},
        {"u:p%0AQUIT@", NULL, NULL},
        {"u%00x:p@", NULL, NULL}, /* would cut the name at the NUL */
        {"u:p%00x@", NULL, NULL},
        {"u:p%09@", NULL, NULL},
    };

    size_t r;

    for (r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
      const char *const in = rows[r].in;
      const hts_boolean ok = ftp_split_userpass(hts_span_at(in, strlen(in) - 1),
                                                HTS_BUF(ubuf), HTS_BUF(pbuf));

      assertf(ok == (rows[r].user != NULL ? HTS_TRUE : HTS_FALSE));
      if (ok) {
        assertf(strcmp(ubuf, rows[r].user) == 0);
        assertf(strcmp(pbuf, rows[r].pass) == 0);
      } else {
        assertf(ubuf[0] == '\0' && pbuf[0] == '\0');
      }
    }
  }
  {
    /* the bound is on the decoded name: 15 escaped bytes fit 16, 16 do not */
    size_t n;

    for (n = 15; n <= 16; n++) {
      size_t i;

      for (i = 0; i < n; i++)
        memcpy(in + 3 * i, "%75", 3);
      memcpy(in + 3 * n, ":p@", 4);
      memcpy(ubuf, poison, sizeof(ubuf));
      assertf(ftp_split_userpass(hts_span_at(in, 3 * n + 2),
                                 HTS_BUF_N(ubuf, 16), HTS_BUF(pbuf)) ==
              (n < 16 ? HTS_TRUE : HTS_FALSE));
      assertf(n == 16 || (strlen(ubuf) == n && ubuf[n - 1] == 'u'));
      assertf(memcmp(ubuf + 16, poison, sizeof(ubuf) - 16) == 0);
    }
  }
  for (c = 0; c < sizeof(caps) / sizeof(caps[0]); c++) {
    const size_t ucap = caps[c], pcap = caps[1 - c];

    /* overshoot the user, the pass, then a bare name bounded only by '@' */
    for (over = 0; over <= 2; over++) {
      const size_t cap = over == 1 ? pcap : ucap;
      size_t len;

      for (len = cap - 2; len <= cap + 1; len++) {
        const size_t user_len = over == 1 ? 1 : len;
        const size_t pass_len = over == 0 ? 1 : (over == 1 ? len : 0);
        const size_t total = user_len + pass_len + (over == 2 ? 1 : 2);
        const hts_boolean fits = len < cap ? HTS_TRUE : HTS_FALSE;

        memset(in, 'u', user_len);
        if (over != 2) {
          in[user_len] = ':';
          memset(in + user_len + 1, 'p', pass_len);
        }
        in[total - 1] = '@';
        in[total] = '\0';
        memcpy(ubuf, poison, sizeof(ubuf)); /* a zero canary would hide a NUL */
        memcpy(pbuf, poison, sizeof(pbuf));
        assertf(ftp_split_userpass(hts_span_at(in, total - 1),
                                   hts_buf_at(ubuf, ucap),
                                   hts_buf_at(pbuf, pcap)) == fits);
        if (fits) {
          assertf(strlen(ubuf) == user_len && strlen(pbuf) == pass_len);
          assertf(ubuf[user_len - 1] == 'u');
          assertf(pass_len == 0 || pbuf[pass_len - 1] == 'p');
        } else {
          assertf(ubuf[0] == '\0' && pbuf[0] == '\0'); /* fail safe */
        }
        /* the whole tail: one canary byte misses a write just past it */
        assertf(memcmp(ubuf + ucap, poison, sizeof(ubuf) - ucap) == 0);
        assertf(memcmp(pbuf + pcap, poison, sizeof(pbuf) - pcap) == 0);
      }
    }
  }
  printf("ftp-userpass self-test OK\n");
  return 0;
}

/* Both quoting forms at two capacities: the quoted form is two bytes wider
   (#1019). */
static int st_ftpcmdlen(httrackp *opt, int argc, char **argv) {
  static const size_t caps[] = {32, FTP_LINE_SIZE};
  char BIGSTK buf[FTP_LINE_SIZE + 32];
  char BIGSTK poison[FTP_LINE_SIZE + 32];
  char BIGSTK path[FTP_LINE_SIZE + 2];
  char BIGSTK wire[FTP_LINE_SIZE * 2];
  size_t c, got = 0;
  T_SOC sv[2];

  memset(poison, '#', sizeof(poison));
  for (c = 0; c < sizeof(caps) / sizeof(caps[0]); c++) {
    const size_t cap = caps[c];
    int quoted;

    for (quoted = 0; quoted <= 1; quoted++) {
      const size_t verb = 5 + 2 * (size_t) quoted; /* "RETR " plus quotes */
      const size_t fit = cap - 1 - verb; /* longest path still fitting */
      size_t len;

      for (len = fit - 1; len <= fit + 1; len++) {
        memset(path, 'p', len);
        path[len] = '\0';
        if (quoted)
          path[0] = ' '; /* any of these forces the quoted form */
        memcpy(buf, poison, sizeof(buf)); /* a zero canary would hide a NUL */
        if (len > fit) {
          assertf(ftp_command(hts_buf_at(buf, cap), "RETR", path) == HTS_FALSE);
          assertf(buf[0] == '\0'); /* fail-safe for an ignored result */
        } else {
          assertf(ftp_command(hts_buf_at(buf, cap), "RETR", path) == HTS_TRUE);
          assertf(strlen(buf) == verb + len);
          assertf(strncmp(buf, "RETR ", 5) == 0);
          assertf(buf[verb + len - 1] == (quoted ? '\"' : 'p'));
        }
        /* the whole tail: one canary byte misses a write just past it */
        assertf(memcmp(buf + cap, poison, sizeof(buf) - cap) == 0);
      }
    }
  }

  /* send_line() adds the CRLF and drops, rather than truncates, an over-length
     line. */
  memset(path, 'q', FTP_LINE_SIZE);
  path[FTP_LINE_SIZE] = '\0';
  assertf(st_socketpair(sv) == 0);
  /* one byte too long, so never sent */
  assertf(!send_line(NULL, sv[0], path, 5, NULL));
  path[FTP_LINE_SIZE - 1] = '\0';
  assertf(send_line(NULL, sv[0], path, 5, NULL));
  deletesoc(sv[0]);
  for (;;) {
    const int n = (int) recv(sv[1], wire + got, (int) (sizeof(wire) - got), 0);

    if (n <= 0)
      break;
    got += (size_t) n;
  }
  deletesoc(sv[1]);
  assertf(got == FTP_LINE_SIZE + 1); /* the maximal command alone */
  assertf(memcmp(wire, path, FTP_LINE_SIZE - 1) == 0);
  assertf(memcmp(wire + FTP_LINE_SIZE - 1, "\r\n", 2) == 0);
  printf("ftp-cmdlen self-test OK (%d bytes sent)\n", (int) got);
  return 0;
}

/* The peer of a stalled FTP control connection, reading nothing until it
   wakes, then everything. */
typedef struct st_drain {
  T_SOC soc;
  size_t got;
  volatile int eof_sent;
  char tail[6]; /* "NOOP\r\n" */
} st_drain;

static void st_drain_peer(void *arg) {
  st_drain *const d = arg;
  char buf[4096];
  int n;

  Sleep(500); /* well past send_line()'s first would-block */
  while ((n = (int) recv(d->soc, buf, sizeof(buf), 0)) > 0) {
    const size_t keep = sizeof(d->tail);

    if ((size_t) n >= keep) {
      memcpy(d->tail, buf + n - keep, keep);
    } else {
      memmove(d->tail, d->tail + n, keep - (size_t) n);
      memcpy(d->tail + keep - (size_t) n, buf, (size_t) n);
    }
    d->got += (size_t) n;
    if (!hts_load_acquire_int(&d->eof_sent))
      Sleep(20); /* so bytes are still queued at the EOF */
  }
}

/* Fill soc's send path until even a 1-byte write would block and stays
   blocked. A refused 4 KB write is not enough: BSD still takes a write smaller
   than the free space, and Windows grows the buffers on its own. */
static size_t st_fill_socket(T_SOC soc) {
  char buf[4096];
  size_t total = 0, before;

  memset(buf, 'f', sizeof(buf));
  assertf(socket_set_nonblocking(soc, HTS_TRUE));
  do { /* loopback may still move bytes to the peer after a would-block */
    size_t chunk;

    before = total;
    for (chunk = sizeof(buf); chunk > 0; chunk /= 2) {
      int n;

      while ((n = hts_send_nosignal(soc, buf, chunk)) > 0)
        total += (size_t) n;
      assertf(n < 0 && hts_socket_would_block());
    }
    Sleep(200);
  } while (total != before);
  assertf(socket_set_nonblocking(soc, HTS_FALSE));
  return total;
}

/* Fill soc, then send_line() must fail. Windows still trickles bytes to a
   peer that reads nothing, so a command that got through is counted and the
   stall retried. */
static hts_boolean st_send_stalls(T_SOC soc, lien_back *back, int timeout,
                                  httrackp *opt, size_t *filled) {
  int tries;

  for (tries = 0; tries < 5; tries++) {
    *filled += st_fill_socket(soc);
    if (opt != NULL)
      hts_mirror_clock_start();
    if (!send_line(back, soc, "NOOP", timeout, opt))
      return HTS_TRUE;
    *filled += 6; /* "NOOP\r\n" */
  }
  return HTS_FALSE;
}

/* send_line() to a peer that reads nothing must end on a stop or the timeout,
   and must finish the line once the peer reads again (ANT-2026-SKSRWN0H). */
static int st_ftpsendstall(httrackp *opt, int argc, char **argv) {
  lien_back *back = calloct(1, sizeof(lien_back));
  st_drain drain;
  T_SOC sv[2];
  size_t filled;

  assertf(back != NULL);
  assertf(st_socketpair_sized(sv, 8192) == 0);
  filled = 0;

  /* a blocking send() would sleep here for as long as the peer wants */
  hts_store_release_int(&back->stop_ftp, FTP_STOP_USER);
  assertf(ftp_exchange_selftests(back, sv[0], sv[1]) == 0);
  assertf(st_send_stalls(sv[0], back, INT_MAX, NULL, &filled));
  assertf(st_send_stalls(sv[0], NULL, 1, NULL, &filled));
  /* --max-time cuts a write the server never reads, whatever --timeout is */
  opt->maxtime = 1;
  assertf(st_send_stalls(sv[0], NULL, INT_MAX, opt, &filled));
  opt->maxtime = 0;
#ifndef _WIN32
  /* replies are read blocking */
  assertf((fcntl(sv[0], F_GETFL) & O_NONBLOCK) == 0);
#endif

  memset(&drain, 0, sizeof(drain));
  drain.soc = sv[1];
  assertf(hts_newthread_checked(st_drain_peer, &drain) == 0);
  assertf(send_line(NULL, sv[0], "NOOP", 30, NULL));
  /* not a close: with a reply byte unread, it resets and drops queued bytes */
#ifdef _WIN32
  assertf(shutdown(sv[0], SD_SEND) == 0);
#else
  assertf(shutdown(sv[0], SHUT_WR) == 0);
#endif
  hts_store_release_int(&drain.eof_sent, 1);
  htsthread_wait();
  deletesoc(sv[0]);
  deletesoc(sv[1]);
  assertf(drain.got == filled + sizeof(drain.tail));
  assertf(memcmp(drain.tail, "NOOP\r\n", sizeof(drain.tail)) == 0);
  freet(back);
  printf("ftp-sendstall self-test OK (%d bytes queued)\n", (int) filled);
  return 0;
}

/* Drive ftp_split_hostport() and ftp_parse_pasv() at each buffer edge. A
   refusal must empty the buffer, and nothing may land past its size. */
static int st_ftpbufs(httrackp *opt, int argc, char **argv) {
  static const char badport[] = "Invalid port: 12x456789";
  char host[32], err[64], ip[32], poison[64];
  size_t cap;
  int port;

  memset(poison, '#', sizeof(poison)); /* a zero canary would hide a NUL */
  for (cap = 5; cap <= 7; cap++) {     /* "abcde" needs 6 bytes */
    memcpy(host, poison, sizeof(host));
    memcpy(err, poison, sizeof(err));
    if (ftp_split_hostport("abcde:99", hts_buf_at(host, cap), &port,
                           HTS_BUF(err))) {
      assertf(cap >= 6 && strcmp(host, "abcde") == 0);
      assertf(err[0] == '\0');
    } else {
      assertf(cap < 6 && host[0] == '\0');
      assertf(strcmp(err, "Host name too long") == 0);
    }
    assertf(memcmp(host + cap, poison, sizeof(host) - cap) == 0);
  }
  for (cap = 23; cap <= 25; cap++) { /* the message needs 24 bytes */
    const size_t want = cap - 1 < strlen(badport) ? cap - 1 : strlen(badport);

    memcpy(host, poison, sizeof(host));
    memcpy(err, poison, sizeof(err));
    assertf(!ftp_split_hostport("abcde:12x456789", HTS_BUF(host), &port,
                                hts_buf_at(err, cap)));
    assertf(host[0] == '\0'); /* a host that fitted is undone */
    assertf(strlen(err) == want && strncmp(err, badport, want) == 0);
    assertf(memcmp(err + cap, poison, sizeof(err) - cap) == 0);
  }
  for (cap = 15; cap <= 17; cap++) { /* "255.255.255.255" needs 16 bytes */
    memcpy(ip, poison, sizeof(ip));
    port = -1;
    if (ftp_parse_pasv("227 (255,255,255,255,1,2)", hts_buf_at(ip, cap),
                       &port)) {
      assertf(cap >= 16 && strcmp(ip, "255.255.255.255") == 0 && port == 258);
    } else {
      assertf(cap < 16 && ip[0] == '\0' && port == -1);
    }
    assertf(memcmp(ip + cap, poison, sizeof(ip) - cap) == 0);
  }
  printf("ftp-bufs self-test OK\n");
  return 0;
}

/* send_line() must drop a command line carrying a control byte (#1010). */
static int st_ftpctrl(httrackp *opt, int argc, char **argv) {
  /* Verb and URL path as run_launch_ftp() hands them over, then the line the
     wire must carry; NULL for a command that must never leave. */
  static const struct {
    const char *verb;
    const char *path;
    const char *sent;
  } cases[] = {
      {"RETR", "/f.txt%0d%0aDELE%20secret.txt", NULL},
      {"RETR", "/f.txt%0dDELE%20secret.txt", NULL},
      {"RETR", "/f.txt%0aDELE%20secret.txt", NULL},
      {"LIST -A", "/d%0d%0aDELE%20secret.txt/", NULL},
      {"RETR", "/plain.txt", "RETR /plain.txt"},
      {"RETR", "/a%20b.txt", "RETR \"/a b.txt\""},
      {"RETR", "%2Fa%25b.txt", "RETR /a%b.txt"},
      /* High bytes must still go out: a plain-char check reads them negative
         and rejects them. */
      {"RETR", "/caf%e9.txt", "RETR /caf\xe9.txt"},
      /* Bare, these two would hand a server that shells out to ls a flag. */
      {"LIST -A", "/x%20-la/", "LIST -A \"/x -la/\""},
      {"LIST -A", "-la", "LIST -A \"-la\""},
  };

  char BIGSTK catbuff[CATBUFF_SIZE];
  char cmd[512];
  char expect[512];
  char wire[512];
  T_SOC sv[2];
  size_t got = 0, dropped = 1, i;

  expect[0] = '\0';
  assertf(st_socketpair(sv) == 0);
  assertf(!send_line(NULL, sv[0], "USER bob\001", 5,
                     NULL)); // any field, not just a path
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    assertf(
        ftp_command(HTS_BUF(cmd), cases[i].verb,
                    unescape_http(catbuff, sizeof(catbuff), cases[i].path)));
    if (cases[i].sent == NULL) {
      assertf(strstr(cmd, "DELE") != NULL); // the payload did reach the builder
      assertf(!send_line(NULL, sv[0], cmd, 5, NULL));
      dropped++;
    } else {
      assertf(send_line(NULL, sv[0], cmd, 5, NULL));
      strcatbuff(expect, cases[i].sent);
      strcatbuff(expect, "\r\n");
    }
  }
  deletesoc(sv[0]); // EOF, so the read below sees the whole wire
  for (;;) {
    const int n = (int) recv(sv[1], wire + got, (int) (sizeof(wire) - got), 0);

    if (n <= 0)
      break;
    got += (size_t) n;
  }
  deletesoc(sv[1]);
  assertf(got == strlen(expect));
  assertf(memcmp(wire, expect, got) == 0);
  printf("ftp-ctrlchars self-test OK (%d bytes sent, %d rejected)\n", (int) got,
         (int) dropped);
  return 0;
}

/* One header line socinput() keeps whole. */
#define ST_CATCHURL_PAD 990
/* One it cannot, which refuses the capture on its own. */
#define ST_CATCHURL_LONG (CATCH_URL_LINE_SIZE + 808)
/* More such lines than any budget the request block could hold. */
#define ST_CATCHURL_FLOOD 4000
#define ST_CATCHURL_REQ "GET http://example.com/ HTTP/1.0\r\n"
/* what data[] receives for that request, before any header */
#define ST_CATCHURL_LINE "GET / HTTP/1.0\r\n"

typedef struct st_catchurl_arg {
  int port;
  int pads; /* ST_CATCHURL_PAD-byte header lines */
  int tail; /* length of one last header line */
} st_catchurl_arg;

/* Loopback client connected to what st_catchurl_listen() made. */
static T_SOC st_catchurl_connect(int port) {
  struct sockaddr_in sa;
  T_SOC cli;

  memset(&sa, 0, sizeof(sa));
  sa.sin_family = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  sa.sin_port = htons((unsigned short) port);
  cli = (T_SOC) socket(AF_INET, SOCK_STREAM, 0);
  assertf(cli != INVALID_SOCKET);
  assertf(connect(cli, (struct sockaddr *) &sa, sizeof(sa)) == 0);
  return cli;
}

/* Listener on an ephemeral loopback port, reported in "port". */
static T_SOC st_catchurl_listen(int *port) {
  struct sockaddr_in sa;
  SOClen len = sizeof(sa);
  T_SOC srv;

  memset(&sa, 0, sizeof(sa));
  sa.sin_family = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  srv = (T_SOC) socket(AF_INET, SOCK_STREAM, 0);
  assertf(srv != INVALID_SOCKET);
  assertf(bind(srv, (struct sockaddr *) &sa, sizeof(sa)) == 0);
  assertf(listen(srv, 4) == 0);
  assertf(getsockname(srv, (struct sockaddr *) &sa, &len) == 0);
  *port = ntohs(sa.sin_port);
  return srv;
}

/* The browser side of catch_url(): "pads" padding lines, then one of "tail". */
static void st_catchurl_client(void *varg) {
  const st_catchurl_arg *const arg = (const st_catchurl_arg *) varg;
  char hdr[ST_CATCHURL_PAD + 2];
  T_SOC cli = st_catchurl_connect(arg->port);
  int i;

  memset(hdr, 'a', sizeof(hdr));
  memcpy(hdr, "X-Pad: ", 7);
  hdr[ST_CATCHURL_PAD] = '\r';
  hdr[ST_CATCHURL_PAD + 1] = '\n';
  assertf(send(cli, ST_CATCHURL_REQ, (int) strlen(ST_CATCHURL_REQ), 0) > 0);
  for (i = 0; i < arg->pads; i++)
    assertf(send(cli, hdr, (int) sizeof(hdr), 0) == (int) sizeof(hdr));
  assertf(arg->tail >= 7 && arg->tail <= ST_CATCHURL_PAD);
  hdr[arg->tail] = '\r';
  hdr[arg->tail + 1] = '\n';
  assertf(send(cli, hdr, arg->tail + 2, 0) == arg->tail + 2);
  assertf(send(cli, "\r\n", 2, 0) == 2);
  (void) recv(cli, hdr, (int) sizeof(hdr), 0);
  deletesoc(cli);
}

/* The cases sit on the last block data[] holds and the first it does not. */
static int st_catchurl(httrackp *opt, int argc, char **argv) {
  /* the request line, then each header with its CRLF, then the empty line */
  const size_t line = strlen(ST_CATCHURL_LINE);
  const int pads = (int) ((CATCH_URL_DATA_SIZE - line) / (ST_CATCHURL_PAD + 2));
  const size_t used = line + (size_t) pads * (ST_CATCHURL_PAD + 2);
  /* what is left for a last header, its CRLF, and the empty line's CRLF */
  const int fits = (int) (CATCH_URL_DATA_SIZE - 1 - used) - 4;
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  char method[32];
  char *data = malloct(CATCH_URL_DATA_SIZE);
  st_catchurl_arg arg;
  T_SOC srv;

  assertf(data != NULL);
  srv = st_catchurl_listen(&arg.port);
  arg.pads = pads;

  /* the largest block data[] holds: it comes back filled to the last byte */
  arg.tail = fits;
  url[0] = method[0] = data[0] = '\0';
  assertf(hts_newthread_checked(st_catchurl_client, &arg) == 0);
  assertf(catch_url_capture(srv, HTS_BUF(url), HTS_BUF(method),
                            hts_buf_at(data, CATCH_URL_DATA_SIZE)) ==
          CATCH_URL_OK);
  htsthread_wait();
  assertf(strcmp(method, "GET") == 0);
  assertf(strcmp(url, "http://example.com/") == 0);
  assertf(strncmp(data, ST_CATCHURL_LINE "X-Pad: aaa", line + 10) == 0);
  assertf(strlen(data) == CATCH_URL_DATA_SIZE - 1);

  /* one byte more: refused on the block, and no prefix handed back */
  arg.tail = fits + 1;
  url[0] = method[0] = data[0] = '\0';
  assertf(hts_newthread_checked(st_catchurl_client, &arg) == 0);
  assertf(catch_url_capture(srv, HTS_BUF(url), HTS_BUF(method),
                            hts_buf_at(data, CATCH_URL_DATA_SIZE)) ==
          CATCH_URL_ERR_BLOCK);
  htsthread_wait();
  deletesoc(srv);
  assertf(data[0] == '\0');
  printf("catchurl self-test OK (%d headers plus %d bytes kept, %d refused)\n",
         pads, fits, fits + 1);
  freet(data);
  return 0;
}

/* This browser sends "req" (NULL: nothing), then half-closes or stalls. */
typedef struct st_catchurl_stall_arg {
  T_SOC cli; /* already connected; the browser closes it */
  const char *req;
  hts_boolean half_close;
} st_catchurl_stall_arg;

/* A send or shutdown fails only once the run dropped a connection the capture
   never took. */
static void st_catchurl_stall_client(void *varg) {
  const st_catchurl_stall_arg *const arg = (const st_catchurl_stall_arg *) varg;
  char buf[256];

  if ((arg->req == NULL ||
       hts_send_nosignal(arg->cli, arg->req, strlen(arg->req)) ==
           (int) strlen(arg->req)) &&
#ifdef _WIN32
      (!arg->half_close || shutdown(arg->cli, SD_SEND) == 0)) {
#else
      (!arg->half_close || shutdown(arg->cli, SHUT_WR) == 0)) {
#endif
    /* hold the connection until the capture drops it */
    while (recv(arg->cli, buf, (int) sizeof(buf), 0) > 0) {
    }
  }

  deletesoc(arg->cli);
}

/* Accept and close what srv still queues. Was a connection from port among
   them? */
static hts_boolean st_catchurl_drain(T_SOC srv, int port) {
  hts_boolean found = HTS_FALSE;

  for (;;) {
    struct timeval tv = {0, 0};
    struct sockaddr_in sa;
    SOClen len = sizeof(sa);
    fd_set fds;
    T_SOC soc;

    FD_ZERO(&fds);
    FD_SET(srv, &fds);
    if (select((int) srv + 1, &fds, NULL, NULL, &tv) <= 0)
      return found;
    soc = (T_SOC) accept(srv, (struct sockaddr *) &sa, &len);
    assertf(soc != INVALID_SOCKET);
    if (ntohs(sa.sin_port) == port)
      found = HTS_TRUE;
    deletesoc(soc);
  }
}

/* Tries before a run gives up on strangers dialling its listener. */
#define ST_CATCHURL_STALL_TRIES 3

/* Run one capture against a stalling or half-closing browser. Any local
   process can dial the listener, and the capture serves whoever came first,
   so a run whose browser is still queued afterwards is run again. */
static catch_url_status
st_catchurl_stall_run(const char *req, hts_boolean half_close, int timeout,
                      TStamp *ms, hts_buf url, hts_buf method, char *data) {
  st_catchurl_stall_arg arg;
  catch_url_status status;
  hts_boolean stranger;
  int tries = 0;

  arg.req = req;
  arg.half_close = half_close;
  do {
    struct sockaddr_in mine, own;
    SOClen minelen = sizeof(mine), ownlen = sizeof(own);
    hts_mono start;
    int port;
    const T_SOC srv = st_catchurl_listen(&port);

    /* connected before the capture accepts, so the queue holds it */
    arg.cli = st_catchurl_connect(port);
    assertf(getsockname(arg.cli, (struct sockaddr *) &mine, &minelen) == 0);
    memset(url.p, 'X', url.size);
    memset(data, 'X', CATCH_URL_DATA_SIZE);
    method.p[0] = data[0] = '\0';
    assertf(hts_newthread_checked(st_catchurl_stall_client, &arg) == 0);
    start = hts_mono_now();
    status = catch_url_capture_timeout(
        srv, url, method, hts_buf_at(data, CATCH_URL_DATA_SIZE), timeout);
    *ms = hts_mono_diff_ms(hts_mono_now(), start);
    /* the capture must leave the listener open */
    assertf(getsockname(srv, (struct sockaddr *) &own, &ownlen) == 0);
    stranger = st_catchurl_drain(srv, ntohs(mine.sin_port));
    deletesoc(srv);
    htsthread_wait();
    assertf(memchr(url.p, '\0', url.size) != NULL);
    if (stranger)
      fprintf(stderr, "catchurl: another process dialled the listener\n");
  } while (stranger && ++tries < ST_CATCHURL_STALL_TRIES);
  assertf(!stranger);
  return status;
}

/* A silent or stalled browser times out, a half-closed one returns at once,
   and a listener that cannot accept fails rather than spins. */
static int st_catchurl_stall(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *name;
    const char *req;
    hts_boolean half_close;
    int timeout;
    catch_url_status want;
    const char *want_method; /* NULL: not checked */
    const char *want_tail;   /* how data ends */
  } cases[] = {
      {"silent", NULL, HTS_FALSE, 1, CATCH_URL_ERR_RECV},
      {"partial request line", "GET http://example.com/ HTTP/1.0", HTS_FALSE, 1,
       CATCH_URL_ERR_RECV},
      {"partial headers", ST_CATCHURL_REQ "Host: example.com\r\n", HTS_FALSE, 1,
       CATCH_URL_ERR_RECV},
      {"partial body",
       "POST http://example.com/ HTTP/1.0\r\nContent-Length: 100\r\n\r\nabc",
       HTS_FALSE, 1, CATCH_URL_ERR_RECV},
      {"empty half-closed", NULL, HTS_TRUE, CATCH_URL_TIMEOUT,
       CATCH_URL_ERR_REQUEST},
      {"complete", ST_CATCHURL_REQ "\r\n", HTS_TRUE, CATCH_URL_TIMEOUT,
       CATCH_URL_OK, "GET", ST_CATCHURL_LINE "\r\n"},
      /* the browser closing early keeps the body it sent */
      {"half-closed body",
       "POST http://example.com/ HTTP/1.0\r\nContent-Length: 100\r\n\r\nabc",
       HTS_TRUE, CATCH_URL_TIMEOUT, CATCH_URL_OK, "POST", "\r\n\r\nabc"},
  };

  char *data = malloct(CATCH_URL_DATA_SIZE);
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  char method[CATCH_URL_METHOD_SIZE];
  size_t i;
  T_SOC srv;

  assertf(data != NULL);
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    TStamp ms;
    const catch_url_status got = st_catchurl_stall_run(
        cases[i].req, cases[i].half_close, cases[i].timeout, &ms, HTS_BUF(url),
        HTS_BUF(method), data);

    if (got != cases[i].want) {
      printf("catchurl-stall: %s: status %d, want %d\n", cases[i].name,
             (int) got, (int) cases[i].want);
      return 1;
    }
    /* a timed-out case waits its timeout, an ended one returns at once */
    if (cases[i].timeout == 1 ? ms < 500 || ms > 10000 : ms > 10000) {
      printf("catchurl-stall: %s: took %d ms\n", cases[i].name, (int) ms);
      return 1;
    }
    if (got != CATCH_URL_OK && got != CATCH_URL_ERR_REQUEST &&
        data[0] != '\0') {
      printf("catchurl-stall: %s: partial request kept\n", cases[i].name);
      return 1;
    }
    if (cases[i].want_method != NULL) {
      const size_t dlen = strlen(data), tlen = strlen(cases[i].want_tail);

      if (strcmp(url, "http://example.com/") != 0 ||
          strcmp(method, cases[i].want_method) != 0 ||
          strncmp(data, method, strlen(method)) != 0 ||
          strncmp(data + strlen(method), " / HTTP/1.0\r\n", 13) != 0 ||
          dlen < tlen || strcmp(data + dlen - tlen, cases[i].want_tail) != 0) {
        printf("catchurl-stall: %s: captured \"%s\" \"%s\" \"%s\"\n",
               cases[i].name, method, url, data);
        return 1;
      }
    }
  }

  /* a socket that never listened fails accept() for good */
  srv = (T_SOC) socket(AF_INET, SOCK_STREAM, 0);
  assertf(srv != INVALID_SOCKET);
  memset(url, 'X', sizeof(url));
  if (catch_url_capture(srv, HTS_BUF(url), HTS_BUF(method),
                        hts_buf_at(data, CATCH_URL_DATA_SIZE)) !=
          CATCH_URL_ERR_ACCEPT ||
      url[0] != '\0') {
    printf("catchurl-stall: accept error not reported\n");
    return 1;
  }
  memset(url, 'X', sizeof(url));
  if (catch_url_sized(srv, HTS_SIZED(url), HTS_SIZED(method), data,
                      CATCH_URL_DATA_SIZE) ||
      url[0] != '\0') {
    printf("catchurl-stall: catch_url_sized did not fail cleanly\n");
    return 1;
  }
  deletesoc(srv);
  freet(data);
  printf("catchurl stall self-test OK (%u cases, accept error reported)\n",
         (unsigned) (sizeof(cases) / sizeof(cases[0])));
  return 0;
}

/* One send() carries the over-long line, so no write follows the hang-up. */
static void st_catchurl_over_client(void *varg) {
  const st_catchurl_arg *const arg = (const st_catchurl_arg *) varg;
  char *blk = malloct(ST_CATCHURL_LONG + 128);
  const size_t req = strlen(ST_CATCHURL_REQ);
  T_SOC cli = st_catchurl_connect(arg->port);
  size_t n = req + ST_CATCHURL_LONG;

  assertf(blk != NULL);
  memcpy(blk, ST_CATCHURL_REQ, req);
  memcpy(blk + req, "X-Pad: ", 7);
  memset(blk + req + 7, 'a', ST_CATCHURL_LONG - 7);
  /* the CRLF the long line ends on, then a header that does fit, then the
     empty line: what a line-count or byte-count bound would still accept */
  memcpy(blk + n, "\r\nX-Ok: 1\r\n\r\n", 13);
  n += 13;
  assertf(send(cli, blk, (int) n, 0) == (int) n);
  (void) recv(cli, blk, ST_CATCHURL_LONG, 0);
  deletesoc(cli);
  freet(blk);
}

/* Sends only over-long header lines until the capture hangs up. */
static void st_catchurl_flood_client(void *varg) {
  const st_catchurl_arg *const arg = (const st_catchurl_arg *) varg;
  const int len = ST_CATCHURL_LONG + 2;
  char *hdr = malloct((size_t) len);
  T_SOC cli = st_catchurl_connect(arg->port);
  int i;

  assertf(hdr != NULL);
  memset(hdr, 'a', (size_t) len);
  memcpy(hdr, "X-Pad: ", 7);
  hdr[ST_CATCHURL_LONG] = '\r';
  hdr[ST_CATCHURL_LONG + 1] = '\n';
  assertf(send(cli, ST_CATCHURL_REQ, (int) strlen(ST_CATCHURL_REQ), 0) > 0);
  for (i = 0; i < ST_CATCHURL_FLOOD; i++) {
    if (send(cli, hdr, len, 0) != len)
      break;
  }
  assertf(i < ST_CATCHURL_FLOOD);
  deletesoc(cli);
  freet(hdr);
}

/* An over-long header line fails the capture, or a peer could hold it open. */
static int st_catchurl_overlong(httrackp *opt, int argc, char **argv) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  char method[32];
  char *data = malloct(CATCH_URL_DATA_SIZE);
  st_catchurl_arg arg;
  T_SOC srv;

  assertf(data != NULL);
  srv = st_catchurl_listen(&arg.port);
  arg.pads = arg.tail = 0;

  /* one over-long line, far under any block bound: refused, nothing kept */
  url[0] = method[0] = data[0] = '\0';
  assertf(hts_newthread_checked(st_catchurl_over_client, &arg) == 0);
  assertf(catch_url_capture(srv, HTS_BUF(url), HTS_BUF(method),
                            hts_buf_at(data, CATCH_URL_DATA_SIZE)) ==
          CATCH_URL_ERR_HEADER);
  htsthread_wait();
  assertf(data[0] == '\0');

  /* nothing but over-long lines: the capture ends on the first one */
  url[0] = method[0] = data[0] = '\0';
  assertf(hts_newthread_checked(st_catchurl_flood_client, &arg) == 0);
  assertf(catch_url_capture(srv, HTS_BUF(url), HTS_BUF(method),
                            hts_buf_at(data, CATCH_URL_DATA_SIZE)) ==
          CATCH_URL_ERR_HEADER);
  htsthread_wait();
  deletesoc(srv);
  assertf(data[0] == '\0');
  printf("catchurl over-long header self-test OK (%d bytes refused: %s)\n",
         ST_CATCHURL_LONG, catch_url_strerror(CATCH_URL_ERR_HEADER));
  freet(data);
  return 0;
}

/* The deprecated entry points are what these measure, so silence them here. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
static T_SOC st_catchurl_init_legacy(int *port, char *adr) {
  return catch_url_init_std(port, adr);
}

static hts_boolean st_catchurl_legacy(T_SOC soc, char *url, char *method,
                                      char *data) {
  return catch_url(soc, url, method, data);
}
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

/* What one catch_url_init* listener must hold, captured through the legacy or
   the sized catch_url. Consumes srv. */
static void st_catchurl_check_bind(T_SOC srv, int port, const char *adr,
                                   hts_boolean legacy) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  char method[32];
  char *data = malloct(CATCH_URL_DATA_SIZE);
  struct sockaddr_in sa;
  SOClen len = sizeof(sa);
  st_catchurl_arg arg;

  assertf(data != NULL);
  assertf(srv != INVALID_SOCKET);

  /* what a peer on the network could reach */
  memset(&sa, 0, sizeof(sa));
  assertf(getsockname(srv, (struct sockaddr *) &sa, &len) == 0);
  assertf(sa.sin_family == AF_INET);
  assertf(ntohl(sa.sin_addr.s_addr) == INADDR_LOOPBACK);

  /* what the user is told to enter in the browser */
  assertf(strcmp(adr, "127.0.0.1") == 0);
  assertf(port != 0 && port == ntohs(sa.sin_port));

  /* and a capture over that very socket still succeeds */
  arg.port = port;
  arg.pads = 0;
  arg.tail = 7;
  url[0] = method[0] = data[0] = '\0';
  assertf(hts_newthread_checked(st_catchurl_client, &arg) == 0);
  if (legacy)
    assertf(st_catchurl_legacy(srv, url, method, data));
  else
    assertf(catch_url_sized(srv, HTS_SIZED(url), HTS_SIZED(method), data,
                            CATCH_URL_DATA_SIZE));
  htsthread_wait();
  deletesoc(srv);
  assertf(strcmp(method, "GET") == 0);
  assertf(strcmp(url, "http://example.com/") == 0);
  freet(data);
}

/* Every entry point, and the CLI's 8080 and ephemeral binds, use loopback. */
/* Only a request naming an absolute http or https URL is captured, and a
   CONNECT is reported as a tunnel. */
static int st_catchurl_target(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *line;
    catch_url_status want;
  } cases[] = {
      {"GET http://example.com/ HTTP/1.0", CATCH_URL_OK},
      {"POST HTTP://example.com/a?b=c HTTP/1.1", CATCH_URL_OK},
      {"GET https://example.com/ HTTP/1.1",
       HTS_USEOPENSSL ? CATCH_URL_OK : CATCH_URL_ERR_URL},
      {"CONNECT example.com:443 HTTP/1.1", CATCH_URL_ERR_TUNNEL},
      {"CONNECT --userdef-cmd=id;:443 HTTP/1.1", CATCH_URL_ERR_TUNNEL},
      {"connect http://example.com/ HTTP/1.1", CATCH_URL_ERR_TUNNEL},
      {"GET --userdef-cmd=id;:443 HTTP/1.1", CATCH_URL_ERR_URL},
      {"GET http:443 HTTP/1.1", CATCH_URL_ERR_URL},
      {"GET example.com/ HTTP/1.1", CATCH_URL_ERR_URL},
      {"GET //example.com/ HTTP/1.1", CATCH_URL_ERR_URL},
      {"GET / HTTP/1.1", CATCH_URL_ERR_URL},
      {"GET * HTTP/1.1", CATCH_URL_ERR_URL},
      {"GET ftp://example.com/ HTTP/1.1", CATCH_URL_ERR_URL},
      {"GET -http://example.com/ HTTP/1.1", CATCH_URL_ERR_URL},
  };

  char *data = malloct(CATCH_URL_DATA_SIZE);
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  char method[CATCH_URL_METHOD_SIZE];
  char req[256];
  size_t i;

  assertf(data != NULL);
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    TStamp ms;
    catch_url_status got;

    snprintf(req, sizeof(req), "%s\r\n\r\n", cases[i].line);
    got = st_catchurl_stall_run(req, HTS_FALSE, CATCH_URL_TIMEOUT, &ms,
                                HTS_BUF(url), HTS_BUF(method), data);
    if (got != cases[i].want) {
      printf("catchurl-target: \"%s\": status %d, want %d\n", cases[i].line,
             (int) got, (int) cases[i].want);
      return 1;
    }
  }
  freet(data);
  printf("catchurl-target self-test OK (%d cases)\n",
         (int) (sizeof(cases) / sizeof(cases[0])));
  return 0;
}

/* Print "hex<TAB>arg": what a POSIX shell must make of arg, as hex. */
static void st_catchurl_quote_print(const char *want, const char *arg) {
  for (; *want != '\0'; want++)
    printf("%02x", (unsigned char) *want);
  printf("\t%s\n", arg);
}

/* Does f(out of cap bytes) fit want exactly, and fail empty one byte short? */
static hts_boolean st_catchurl_fits(char *out, size_t cap, const char *url,
                                    catch_url_shell shell, hts_boolean command,
                                    const char *want) {
  const size_t need = strlen(want) + 1;
  hts_boolean ok;

  assertf(need <= cap);
  ok =
      command
          ? catch_url_command(hts_buf_at(out, need), url, "hts-post0", shell)
          : catch_url_shell_arg(hts_buf_at(out, need), url, "hts-post0", shell);
  if (!ok || strcmp(out, want) != 0)
    return HTS_FALSE;
  memset(out, 'X', need);
  ok = command ? catch_url_command(hts_buf_at(out, need - 1), url, "hts-post0",
                                   shell)
               : catch_url_shell_arg(hts_buf_at(out, need - 1), url,
                                     "hts-post0", shell);
  return !ok && out[0] == '\0';
}

/* The lines --catchurl prints, at their exact size and one byte short. */
static int st_catchurl_command(char *out, size_t cap) {
  static const char url[] = "http://ex.com/it's";
  static const char pct[] = "http://ex.com/%PATH%";

  if (!st_catchurl_fits(out, cap, url, CATCH_URL_SHELL_POSIX, HTS_FALSE,
                        "'http://ex.com/it'\\''s?>postfile:hts-post0'") ||
      !st_catchurl_fits(out, cap, url, CATCH_URL_SHELL_WINDOWS, HTS_FALSE,
                        "\"http://ex.com/it's?>postfile:hts-post0\"") ||
      !st_catchurl_fits(
          out, cap, url, CATCH_URL_SHELL_POSIX, HTS_TRUE,
          "\nThe URL is: 'http://ex.com/it'\\''s?>postfile:hts-post0'\n"
          "You can capture it through: httrack "
          "'http://ex.com/it'\\''s?>postfile:hts-post0'\n") ||
      !st_catchurl_fits(out, cap, url, CATCH_URL_SHELL_WINDOWS, HTS_TRUE,
                        "\nThe URL is: \"http://ex.com/it's?>postfile:hts-"
                        "post0\"\nYou can capture it through: httrack "
                        "\"http://ex.com/it's?>postfile:hts-post0\"\n") ||
      !st_catchurl_fits(out, cap, pct, CATCH_URL_SHELL_POSIX, HTS_TRUE,
                        "\nThe URL is: 'http://ex.com/%PATH%?>postfile:hts-"
                        "post0'\nYou can capture it through: httrack "
                        "'http://ex.com/%PATH%?>postfile:hts-post0'\n") ||
      !st_catchurl_fits(out, cap, pct, CATCH_URL_SHELL_WINDOWS, HTS_TRUE,
                        "\nThe URL is: http://ex.com/%PATH%?>postfile:hts-"
                        "post0\nIt holds a %, which cmd.exe would expand, so "
                        "quote it by hand before passing it to httrack.\n")) {
    printf("catchurl-quote: printed lines wrong: %s\n", out);
    return 1;
  }
  return 0;
}

/* The printed command line quotes the captured URL. Each case's POSIX form
   goes to the calling test, which pastes it into every shell it has. */
static int st_catchurl_quote(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *url;
    const char *posix;   /* what the shell must pass to httrack */
    const char *windows; /* the printed argument, quotes included; NULL:
                            none, as cmd.exe expands a '%' inside quotes */
  } cases[] = {
      {"http://ex.com/a?b=$(echo$IFS$HOME)",
       "http://ex.com/a?b=$(echo$IFS$HOME)?>postfile:hts-post0",
       "\"http://ex.com/a?b=%24(echo%24IFS%24HOME)?>postfile:hts-post0\""},
      {"http://ex.com/`id`;${HOME}",
       "http://ex.com/`id`;${HOME}?>postfile:hts-post0",
       "\"http://ex.com/%60id%60;%24{HOME}?>postfile:hts-post0\""},
      {"http://ex.com/it's'$(id)'",
       "http://ex.com/it's'$(id)'?>postfile:hts-post0",
       "\"http://ex.com/it's'%24(id)'?>postfile:hts-post0\""},
      {"http://ex.com/a\"b\"&calc",
       "http://ex.com/a\"b\"&calc?>postfile:hts-post0",
       "\"http://ex.com/a%22b%22&calc?>postfile:hts-post0\""},
      {"http://ex.com/a\\'(id)'",
       "http://ex.com/a%5C'(id)'?>postfile:hts-post0",
       "\"http://ex.com/a%5C'(id)'?>postfile:hts-post0\""},
      {"http://ex.com/\x1b[2K\x7f\xc3\xa9!x",
       "http://ex.com/%1B[2K%7F%C3%A9!x?>postfile:hts-post0",
       "\"http://ex.com/%1B[2K%7F%C3%A9%21x?>postfile:hts-post0\""},
      {"http://ex.com/%41%PATH%", "http://ex.com/%41%PATH%?>postfile:hts-post0",
       NULL},
  };

  char BIGSTK out[HTS_URLMAXSIZE * 8];
  char sweep[256];
  char want[256 * 3 + 32];
  size_t i, n = 0;
  int c;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const hts_boolean win = catch_url_shell_arg(
        HTS_BUF(out), cases[i].url, "hts-post0", CATCH_URL_SHELL_WINDOWS);

    if (cases[i].windows == NULL ? win || out[0] != '\0'
                                 : !win || strcmp(out, cases[i].windows) != 0) {
      printf("catchurl-quote: windows form of \"%s\" is %s\n", cases[i].url,
             out);
      return 1;
    }
    if (!catch_url_shell_arg(HTS_BUF(out), cases[i].url, "hts-post0",
                             CATCH_URL_SHELL_POSIX))
      return 1;
    st_catchurl_quote_print(cases[i].posix, out);
  }
  /* every byte a request line can carry */
  for (c = 1; c < 256; c++) {
    if (c != ' ')
      sweep[n++] = (char) c;
  }
  sweep[n] = '\0';
  want[0] = '\0';
  for (i = 0; i < n; i++) {
    const unsigned char b = (unsigned char) sweep[i];

    if (b > 0x20 && b < 0x7f && b != '\\')
      snprintf(want + strlen(want), sizeof(want) - strlen(want), "%c", b);
    else
      snprintf(want + strlen(want), sizeof(want) - strlen(want), "%%%02X", b);
  }
  strcatbuff(want, "?>postfile:hts-post0");
  if (!catch_url_shell_arg(HTS_BUF(out), sweep, "hts-post0",
                           CATCH_URL_SHELL_POSIX))
    return 1;
  st_catchurl_quote_print(want, out);
  return st_catchurl_command(out, sizeof(out));
}

static int st_catchurl_bind(httrackp *opt, int argc, char **argv) {
  char adr[128];
  T_SOC srv;
  int port = 0;

  /* poisoned, so a listener that wrote nothing is not read as "127.0.0.1" */
  memset(adr, 'x', sizeof(adr) - 1);
  adr[sizeof(adr) - 1] = '\0';
  srv = catch_url_init(&port, HTS_SIZED(adr));
  st_catchurl_check_bind(srv, port, adr, HTS_FALSE);

  memset(adr, 'x', sizeof(adr) - 1);
  srv = catch_url_init_std_sized(&port, HTS_SIZED(adr));
  st_catchurl_check_bind(srv, port, adr, HTS_FALSE);

  memset(adr, 'x', sizeof(adr) - 1);
  srv = st_catchurl_init_legacy(&port, adr);
  st_catchurl_check_bind(srv, port, adr, HTS_TRUE);

  /* one byte short of "127.0.0.1": the listener stands, the address is empty */
  {
    char *small = st_sized_alloc(sizeof("127.0.0.1") - 1);

    small[0] = 'x';
    srv = catch_url_init_std_sized(&port, small, sizeof("127.0.0.1") - 1);
    assertf(srv != INVALID_SOCKET);
    assertf(small[0] == '\0' &&
            st_sized_guard_ok(small, sizeof("127.0.0.1") - 1));
    deletesoc(srv);
    freet(small);
  }

  printf("catchurl bind self-test OK (%s, every entry point)\n", adr);
  return 0;
}

// -#test=mptcp: the Multipath TCP switch - which protocol hts_socket_client()
// asks the kernel for, and whether a handshake that fell back to plain TCP is
// counted as a fallback rather than as a multipath connection.
#if HTS_INET_MPTCP
/* Open a loopback listener speaking `proto` and write its address back. */
static T_SOC st_mptcp_listen(int proto, struct sockaddr_in *addr) {
  const T_SOC srv = (T_SOC) socket(AF_INET, SOCK_STREAM, proto);
  socklen_t len = (socklen_t) sizeof(*addr);

  if (srv == INVALID_SOCKET)
    return INVALID_SOCKET;
  /* Bound the wait, or a lost connect wedges accept() until the watchdog. */
  {
    struct timeval tv;

    tv.tv_sec = 10;
    tv.tv_usec = 0;
    (void) setsockopt(srv, SOL_SOCKET, SO_RCVTIMEO, (const char *) &tv,
                      sizeof(tv));
  }
  memset(addr, 0, sizeof(*addr));
  addr->sin_family = AF_INET;
  addr->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(srv, (struct sockaddr *) addr, sizeof(*addr)) != 0 ||
      listen(srv, 4) != 0 ||
      getsockname(srv, (struct sockaddr *) addr, &len) != 0) {
    close(srv);
    return INVALID_SOCKET;
  }
  return srv;
}

#ifdef IPPROTO_MPTCP
/* Returns a socket's protocol through the Linux-only SO_PROTOCOL. */
static int st_mptcp_protocol(T_SOC soc) {
  int proto = -1;
  socklen_t len = (socklen_t) sizeof(proto);

  if (getsockopt(soc, SOL_SOCKET, SO_PROTOCOL, (char *) &proto, &len) != 0)
    return -1;
  return proto;
}
#endif

#ifdef IPPROTO_MPTCP
/* Connect a hand-made MPTCP socket to an MPTCP listener, bypassing the engine.
   Returns -1 on a setup failure, otherwise whether it negotiated. */
static int st_mptcp_reference(void) {
  struct sockaddr_in addr;
  const T_SOC srv = st_mptcp_listen(IPPROTO_MPTCP, &addr);
  T_SOC cli, acc;
  int verdict = -1;

  if (srv == INVALID_SOCKET)
    return -1;
  cli = (T_SOC) socket(AF_INET, SOCK_STREAM, IPPROTO_MPTCP);
  if (cli == INVALID_SOCKET ||
      connect(cli, (struct sockaddr *) &addr, sizeof(addr)) != 0) {
    if (cli != INVALID_SOCKET)
      close(cli);
    close(srv);
    return -1;
  }
  acc = accept(srv, NULL, NULL);
  if (acc != INVALID_SOCKET) {
    verdict = hts_socket_is_mptcp(cli) ? 1 : 0;
    close(acc);
  }
  close(cli);
  close(srv);
  return verdict;
}
#endif

/* Make one connection to a listener speaking `server_proto`, through the same
   factory and connect the crawler uses, and prove a byte crosses it. Returns
   -1 when the connection could not be set up, otherwise whether Multipath TCP
   survived the handshake (1) or not (0). */
static int st_mptcp_pair(httrackp *opt, const char *tag, int server_proto) {
  struct sockaddr_in addr;
  const T_SOC srv = st_mptcp_listen(server_proto, &addr);
  T_SOC cli, acc;
  int verdict = -1;
  char byte = 0;

  if (srv == INVALID_SOCKET) {
    fprintf(stderr, "mptcp: cannot listen for %s\n", tag);
    return -1;
  }
  cli = hts_socket_client(AF_INET, opt, HTS_FALSE);
  if (cli == INVALID_SOCKET ||
      hts_socket_connect(cli, (struct sockaddr *) &addr, sizeof(addr), opt) !=
          0) {
    fprintf(stderr, "mptcp: cannot connect for %s\n", tag);
    if (cli != INVALID_SOCKET)
      close(cli);
    close(srv);
    return -1;
  }
  acc = accept(srv, NULL, NULL);
  /* A socket that connects but carries nothing is the failure a connect-only
     check cannot see. */
  if (acc == INVALID_SOCKET || send(cli, "x", 1, 0) != 1 ||
      recv(acc, &byte, 1, 0) != 1 || byte != 'x') {
    fprintf(stderr, "mptcp: %s connected but carried no data\n", tag);
  } else {
    verdict = hts_socket_is_mptcp(cli) ? 1 : 0;
    /* Which counter the crawler would reach for. Swapping the two arms of
       hts_mptcp_account() is invisible without this. */
    opt->mptcp_connections = opt->mptcp_fallbacks = 0;
    hts_mptcp_account(opt, cli);
    if (hts_mptcp_reports() &&
        (opt->mptcp_connections != (verdict == 1 ? 1 : 0) ||
         opt->mptcp_fallbacks != (verdict == 1 ? 0 : 1))) {
      fprintf(stderr, "mptcp: %s is negotiated=%d but counted %d and %d\n", tag,
              verdict, opt->mptcp_connections, opt->mptcp_fallbacks);
      verdict = -1;
    }
  }
  if (acc != INVALID_SOCKET)
    close(acc);
  close(cli);
  close(srv);
  return verdict;
}
#endif

static int st_mptcp(httrackp *opt, int argc, char **argv) {
#if HTS_INET_MPTCP
  const hts_tristate saved = opt->mptcp;
  int err = 0;
  int verdict;
  T_SOC soc;

  if (!hts_mptcp_available()) {
    printf("mptcp: SKIP (no Multipath TCP on this system)\n");
    return 77;
  }

  /* Off means a plain socket, and a run that did not ask counts nothing. */
  opt->mptcp = HTS_FALSE;
  soc = hts_socket_client(AF_INET, opt, HTS_FALSE);
  if (soc == INVALID_SOCKET) {
    fprintf(stderr, "mptcp: no socket with the option off\n");
    err = 1;
  } else {
#ifdef IPPROTO_MPTCP
    if (st_mptcp_protocol(soc) == IPPROTO_MPTCP) {
      fprintf(stderr, "mptcp: the option was off and MPTCP was asked for\n");
      err = 1;
    }
#endif
    if (hts_socket_is_mptcp(soc)) {
      fprintf(stderr, "mptcp: a plain TCP socket reported multipath\n");
      err = 1;
    }
    opt->mptcp_connections = opt->mptcp_fallbacks = 0;
    hts_mptcp_account(opt, soc);
    if (opt->mptcp_connections != 0 || opt->mptcp_fallbacks != 0) {
      fprintf(stderr, "mptcp: a run that did not ask for MPTCP was counted\n");
      err = 1;
    }
    close(soc);
  }

  opt->mptcp = HTS_TRUE;
#ifdef IPPROTO_MPTCP
  /* Only Linux names a protocol, so only there can the request be read back. */
  soc = hts_socket_client(AF_INET, opt, HTS_FALSE);
  if (soc == INVALID_SOCKET) {
    fprintf(stderr, "mptcp: no socket with the option on\n");
    err = 1;
  } else {
    const int proto = st_mptcp_protocol(soc);

    if (proto != IPPROTO_MPTCP) {
      fprintf(stderr,
              "mptcp: the option was on and protocol %d was asked for\n",
              proto);
      err = 1;
    }
    close(soc);
  }
#endif

  /* A TCP peer here also covers the macOS connectx() path. */
  verdict = st_mptcp_pair(opt, "tcp peer", IPPROTO_TCP);
  if (verdict < 0) {
    err = 1;
  } else if (hts_mptcp_reports() && verdict != 0) {
    fprintf(stderr, "mptcp: a plain TCP peer was reported as multipath\n");
    err = 1;
  }

#ifdef IPPROTO_MPTCP
  /* Compare with a hand-made socket, because two MPTCP sockets may fall back
     to TCP on an emulated runner. */
  if (hts_mptcp_reports()) {
    const int reference = st_mptcp_reference();

    verdict = st_mptcp_pair(opt, "mptcp peer", IPPROTO_MPTCP);
    if (verdict < 0 || reference < 0) {
      err = 1;
    } else if (verdict != reference) {
      fprintf(stderr,
              "mptcp: the engine's socket negotiated %d where one made by hand "
              "negotiated %d\n",
              verdict, reference);
      err = 1;
    }
  }
#endif

  opt->mptcp = saved;
  opt->mptcp_connections = opt->mptcp_fallbacks = 0;
  return st_verdict("mptcp", err);
#else
  printf("mptcp: SKIP (not built with Multipath TCP)\n");
  return 77;
#endif
}

/* Which source form SOCaddr_copyaddr picks for each byte count. A branch
   claiming 16 for a raw IPv6 address either sits dead behind the sockaddr_in
   branch or breaks the first case below. */
static int st_socaddr(httrackp *opt, int argc, char **argv) {
  static const unsigned char raw4[4] = {198, 51, 100, 9};
  char host[SOCADDR_INETNTOA_SIZE];
  SOCaddr addr;
  int len = 0;

  {
    struct sockaddr_in sin;

    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(8080);
    sin.sin_addr.s_addr = htonl(0xCB007107); /* 203.0.113.7 */
    SOCaddr_clear(addr);
    SOCaddr_copyaddr(addr, len, &sin, sizeof(sin));
    assertf(SOCaddr_sinfamily(addr) == AF_INET);
    assertf((size_t) len == sizeof(struct sockaddr_in));
    assertf(ntohs(SOCaddr_sinport(addr)) == 8080);
    SOCaddr_inetntoa(host, sizeof(host), addr);
    assertf(strcmp(host, "203.0.113.7") == 0);
  }

  /* a raw IPv4 address, a different one, so a branch that copies nothing
     cannot pass on what the case above left behind */
  SOCaddr_clear(addr);
  SOCaddr_copyaddr(addr, len, raw4, sizeof(raw4));
  assertf(SOCaddr_sinfamily(addr) == AF_INET);
  assertf(SOCaddr_sinport(addr) == 0);
  SOCaddr_inetntoa(host, sizeof(host), addr);
  assertf(strcmp(host, "198.51.100.9") == 0);

  /* an unknown size leaves no endpoint, even over a valid one */
  SOCaddr_copyaddr(addr, len, raw4, 3);
  assertf(!SOCaddr_is_valid(addr));
  assertf(len == 0);
  SOCaddr_copyaddr(addr, len, raw4, sizeof(raw4));
  SOCaddr_copyaddr(addr, len, raw4, 0);
  assertf(!SOCaddr_is_valid(addr));

  /* SOCaddr_copy_SOCaddr evaluates each argument once */
  {
    SOCaddr pair[2];
    int d = 0, s = 0;

    SOCaddr_clear(pair[0]);
    SOCaddr_copyaddr2(pair[1], raw4, sizeof(raw4));
    SOCaddr_copy_SOCaddr(pair[(d++, 0)], pair[(s++, 1)]);
    assertf(d == 1 && s == 1);
    SOCaddr_inetntoa(host, sizeof(host), pair[0]);
    assertf(strcmp(host, "198.51.100.9") == 0);
  }

  printf("socaddr self-test OK\n");
  return 0;
}

#ifndef _WIN32
/* Only the sockets below FD_SETSIZE may go into an fd_set. */
static int st_selectable(httrackp *opt, int argc, char **argv) {
  assertf(hts_soc_selectable(0));
  assertf(hts_soc_selectable(FD_SETSIZE - 1));
  assertf(!hts_soc_selectable(FD_SETSIZE));
  assertf(!hts_soc_selectable(INVALID_SOCKET));
  printf("selectable OK\n");
  return 0;
}
#endif

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

#define ST_CATCHURL_GET_BLOCK ST_CATCHURL_LINE "X-Pad: \r\n\r\n"
#define ST_CATCHURL_POST_BLOCK "POST / HTTP/1.0\r\nContent-Length: 10\r\n\r\n"
#define ST_CATCHURL_POST_BODY "0123456789"

typedef struct st_catchurl_sized_arg {
  int port;
  const char *req;
} st_catchurl_sized_arg;

/* Sends the whole request at once, so an early refusal cannot fail a send. */
static void st_catchurl_sized_client(void *varg) {
  const st_catchurl_sized_arg *const arg = (const st_catchurl_sized_arg *) varg;
  T_SOC cli = st_catchurl_connect(arg->port);
  const int len = (int) strlen(arg->req);
  char buf[256];

  assertf(send(cli, arg->req, len, 0) == len);
  (void) recv(cli, buf, (int) sizeof(buf), 0);
  deletesoc(cli);
}

/* One capture of req into buffers of the given capacities. */
static catch_url_status st_catchurl_sized_run(const char *req, hts_buf url,
                                              hts_buf method, hts_buf data) {
  st_catchurl_sized_arg arg;
  T_SOC srv = st_catchurl_listen(&arg.port);
  catch_url_status status;

  arg.req = req;
  assertf(hts_newthread_checked(st_catchurl_sized_client, &arg) == 0);
  status = catch_url_capture(srv, url, method, data);
  htsthread_wait();
  deletesoc(srv);
  return status;
}

/* Did a method and URL of these lengths capture with the given status? */
static hts_boolean st_catchurl_width_ok(size_t method_len, size_t url_len,
                                        catch_url_status want) {
  static const char base[] = "http://example.com/";
  static const char tail[] = " HTTP/1.0\r\nX-Pad: \r\n\r\n";
  const size_t cap = 4096; /* above every width, so only the scan can refuse */
  char *req = malloct(method_len + 1 + url_len + sizeof(tail));
  char *const want_url = req + method_len + 1;
  char *url = st_sized_alloc(cap);
  char *method = st_sized_alloc(cap);
  char *data = st_sized_alloc(CATCH_URL_DATA_SIZE);
  catch_url_status got;
  hts_boolean ok;

  assertf(req != NULL && url_len >= sizeof(base) - 1);
  memset(req, 'A', method_len);
  req[method_len] = ' ';
  memcpy(want_url, base, sizeof(base) - 1);
  memset(want_url + sizeof(base) - 1, 'a', url_len - (sizeof(base) - 1));
  memcpy(want_url + url_len, tail, sizeof(tail));
  got =
      st_catchurl_sized_run(req, hts_buf_at(url, cap), hts_buf_at(method, cap),
                            hts_buf_at(data, CATCH_URL_DATA_SIZE));
  want_url[url_len] = '\0';
  ok = got == want && (got != CATCH_URL_OK || (strcmp(url, want_url) == 0 &&
                                               strlen(method) == method_len));
  if (!ok) {
    printf("catchurl-sized: method %u url %u: status %d, want %d\n",
           (unsigned) method_len, (unsigned) url_len, (int) got, (int) want);
  }
  freet(req);
  freet(url);
  freet(method);
  freet(data);
  return ok;
}

/* Did a request line, or else a header line, of LEN bytes capture as WANT? */
static hts_boolean st_catchurl_line_ok(hts_boolean header, size_t len,
                                       catch_url_status want) {
  static const char reqline[] = "GET http://example.com/ HTTP/1.0 ";
  const char *const start = header ? "X-L: " : reqline;
  const size_t head = header ? strlen(ST_CATCHURL_REQ) : 0;
  char *req = malloct(head + len + 5);
  char *url = st_sized_alloc(HTS_URLMAXSIZE * 2);
  char *method = st_sized_alloc(CATCH_URL_METHOD_SIZE);
  char *data = st_sized_alloc(CATCH_URL_DATA_SIZE);
  catch_url_status got;

  assertf(req != NULL && len >= strlen(start));
  memcpy(req, ST_CATCHURL_REQ, head);
  memset(req + head, 'h', len);
  memcpy(req + head, start, strlen(start));
  memcpy(req + head + len, "\r\n\r\n", 5);
  got = st_catchurl_sized_run(req, hts_buf_at(url, HTS_URLMAXSIZE * 2),
                              hts_buf_at(method, CATCH_URL_METHOD_SIZE),
                              hts_buf_at(data, CATCH_URL_DATA_SIZE));
  /* the request line, the header and its CRLF, then the empty line */
  if (got == CATCH_URL_OK && header &&
      strlen(data) != strlen(ST_CATCHURL_LINE) + len + 4) {
    printf("catchurl-sized: header line of %u bytes: kept %u bytes\n",
           (unsigned) len, (unsigned) strlen(data));
    got = CATCH_URL_ERR_BLOCK;
  }
  if (got != want) {
    printf("catchurl-sized: %s line of %u bytes: status %d, want %d\n",
           header ? "header" : "request", (unsigned) len, (int) got,
           (int) want);
  }
  freet(req);
  freet(url);
  freet(method);
  freet(data);
  return got == want;
}

/* Each catch_url_capture() output fits its capacity, or the capture fails. */
static int st_catchurl_sized(httrackp *opt, int argc, char **argv) {
  static const char get[] = ST_CATCHURL_REQ "X-Pad: \r\n\r\n";
  static const char post[] = "POST http://example.com/ HTTP/1.0\r\n"
                             "Content-Length: 10\r\n\r\n" ST_CATCHURL_POST_BODY;
  static const char url_want[] = "http://example.com/";
  static const char get_want[] = ST_CATCHURL_GET_BLOCK;
  static const char post_want[] = ST_CATCHURL_POST_BLOCK ST_CATCHURL_POST_BODY;

  static const struct {
    const char *req, *method_want, *data_want;
    size_t url, method, data;
    catch_url_status want;
  } cases[] = {
      {get, "GET", get_want, sizeof(url_want), 4, sizeof(get_want),
       CATCH_URL_OK},
      {get, "GET", get_want, sizeof(url_want) - 1, 4, sizeof(get_want),
       CATCH_URL_ERR_REQUEST},
      /* the only row that clips the peer address */
      {get, "GET", get_want, 8, 4, sizeof(get_want), CATCH_URL_ERR_REQUEST},
      {get, "GET", get_want, sizeof(url_want), 3, sizeof(get_want),
       CATCH_URL_ERR_REQUEST},
      {get, "GET", get_want, sizeof(url_want), 4, sizeof(get_want) - 1,
       CATCH_URL_ERR_BLOCK},
      {get, "GET", get_want, sizeof(url_want), 4, 8, CATCH_URL_ERR_BLOCK},
      {post, "POST", post_want, sizeof(url_want), 5, sizeof(post_want),
       CATCH_URL_OK},
      /* spare room past the body, so its NUL is checked */
      {post, "POST", post_want, sizeof(url_want), 5, sizeof(post_want) + 4,
       CATCH_URL_OK},
      /* the body is clipped to the room the headers left */
      {post, "POST", post_want, sizeof(url_want), 5,
       sizeof(ST_CATCHURL_POST_BLOCK) + 5, CATCH_URL_OK},
  };

  size_t i;
  int fail = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char *url = st_sized_alloc(cases[i].url);
    char *method = st_sized_alloc(cases[i].method);
    char *data = st_sized_alloc(cases[i].data);
    catch_url_status got;
    hts_boolean bad;

    data[0] = 'Q'; /* a refused request line must leave it alone */
    got = st_catchurl_sized_run(cases[i].req, hts_buf_at(url, cases[i].url),
                                hts_buf_at(method, cases[i].method),
                                hts_buf_at(data, cases[i].data));
    bad = got != cases[i].want || !st_sized_guard_ok(url, cases[i].url) ||
          !st_sized_guard_ok(method, cases[i].method) ||
          !st_sized_guard_ok(data, cases[i].data) ||
          memchr(url, '\0', cases[i].url) == NULL;
    if (got == CATCH_URL_OK) {
      bad = bad || strcmp(url, url_want) != 0 ||
            strcmp(method, cases[i].method_want) != 0 ||
            !st_sized_clip_ok(data, cases[i].data, cases[i].data_want);
    } else {
      bad = bad || data[0] != (got == CATCH_URL_ERR_REQUEST ? 'Q' : '\0');
    }
    if (bad) {
      printf("catchurl-sized: case %u: status %d, want %d\n", (unsigned) i,
             (int) got, (int) cases[i].want);
      fail = 1;
    }
    freet(url);
    freet(method);
    freet(data);
  }
  /* the exported form passes the URL size through: an exact fit, one short */
  for (i = 0; i < 2; i++) {
    char *url = st_sized_alloc(cases[i].url);
    char method[4], data[sizeof(get_want)];
    st_catchurl_sized_arg arg;
    const T_SOC srv = st_catchurl_listen(&arg.port);
    hts_boolean ok;

    arg.req = get;
    assertf(hts_newthread_checked(st_catchurl_sized_client, &arg) == 0);
    ok = catch_url_sized(srv, url, cases[i].url, HTS_SIZED(method),
                         HTS_SIZED(data));
    htsthread_wait();
    deletesoc(srv);
    if (ok != (cases[i].want == CATCH_URL_OK) ||
        !st_sized_guard_ok(url, cases[i].url)) {
      printf("catchurl-sized: catch_url_sized case %u\n", (unsigned) i);
      fail = 1;
    }
    freet(url);
  }
  /* a 0 size is refused before the capture writes anything */
  {
    char data[1] = {'Q'};
    char url[64], method[8];
    int port;
    const T_SOC srv = st_catchurl_listen(&port);
    /* queued before the call, so a capture that ignores the size reads it */
    const T_SOC cli = st_catchurl_connect(port);

    assertf(send(cli, get, (int) strlen(get), 0) == (int) strlen(get));
    if (catch_url_sized(srv, HTS_SIZED(url), HTS_SIZED(method), data, 0) ||
        data[0] != 'Q') {
      printf("catchurl-sized: catch_url_sized wrote a 0-size data\n");
      fail = 1;
    }
    deletesoc(cli);
    deletesoc(srv);
  }
  /* a token longer than the scan width is refused, not split */
  if (!st_catchurl_width_ok(CATCH_URL_METHOD_MAX, 19, CATCH_URL_OK) ||
      !st_catchurl_width_ok(CATCH_URL_METHOD_MAX + 1, 19,
                            CATCH_URL_ERR_REQUEST) ||
      !st_catchurl_width_ok(3, HTS_URLMAXSIZE * 2 - 1, CATCH_URL_OK) ||
      !st_catchurl_width_ok(3, HTS_URLMAXSIZE * 2, CATCH_URL_ERR_REQUEST))
    fail = 1;
  /* a line one byte over CATCH_URL_LINE_MAX is refused, not clipped */
  if (!st_catchurl_line_ok(HTS_FALSE, CATCH_URL_LINE_MAX, CATCH_URL_OK) ||
      !st_catchurl_line_ok(HTS_FALSE, CATCH_URL_LINE_MAX + 1,
                           CATCH_URL_ERR_REQUEST) ||
      !st_catchurl_line_ok(HTS_TRUE, CATCH_URL_LINE_MAX, CATCH_URL_OK) ||
      !st_catchurl_line_ok(HTS_TRUE, CATCH_URL_LINE_MAX + 1,
                           CATCH_URL_ERR_HEADER))
    fail = 1;
  return st_verdict("catchurl-sized", fail);
}

const struct selftest_entry selftests_net[] = {
    {"mptcp", "",
     "which protocol an outgoing socket asks for, and whether a "
     "fallback to plain TCP is seen as one",
     st_mptcp},
    {"mptcpstats", "",
     "the Multipath TCP counters reach the stats and stay off another opt",
     st_mptcpstats},
    {"ipfamily", "V4 V6 V4ONLY",
     "the final status line that says which IP family the crawl used",
     st_ipfamily},
    {"socaddr", "",
     "which source form SOCaddr_copyaddr picks for each byte count",
     st_socaddr},
    {"addrport", "",
     "\"host:port\" of a peer address is bounded and complete (#1493)",
     st_addrport},
    {"catchurl", "",
     "an over-long request header block fails the capture, not the process",
     st_catchurl},
    {"catchurl-sized", "",
     "catch_url_capture() keeps each output inside its own capacity",
     st_catchurl_sized},
    {"catchurl-overlong", "",
     "a request header line the line buffer cannot hold fails the capture",
     st_catchurl_overlong},
    {"catchurl-stall", "",
     "a silent browser times out, a half-closed one ends the capture at once",
     st_catchurl_stall},
    {"catchurl-target", "",
     "only an absolute http or https URL is captured, and a CONNECT is not",
     st_catchurl_target},
    {"catchurl-quote", "",
     "the printed command line quotes the captured URL for each shell",
     st_catchurl_quote},
    {"catchurl-bind", "",
     "the capture proxy binds loopback and advertises the address it bound",
     st_catchurl_bind},
    {"socwait", "", "the read and write waits each watch their own direction",
     st_socwait},
    {"urlabsolute", "", "an absolute URL gets its default scheme and slash",
     st_urlabsolute},
    {"sharedline", "<cap> <text|hex:..> [open]",
     "the htsserver and proxytrack socket line reader at its buffer's edge",
     st_sharedline},
    {"xfread-lines", "",
     "peeked line reads match the bytewise fallback on random streams",
     st_xfread_lines},
    {"xfread-budget", "",
     "an in-memory body read never takes more than the --max-rate budget",
     st_xfread_budget},
#ifndef _WIN32
    {"selectable", "", "which socket numbers may go into an fd_set",
     st_selectable},
    {"sigpipe", "", "a write to a vanished peer must not kill the process",
     st_sigpipe},
#endif
    {"ftpaddr", "<url-address>...", "host/port the FTP path splits out",
     st_ftpaddr},
    {"proxyauth", "<proxy>...", "Basic credentials a proxy name carries",
     st_proxyauth},
    {"adrauth", "<adr>...", "Basic credentials a stored address carries",
     st_adrauth},
    {"sniname", "[url-address]...", "TLS SNI name taken from a URL address",
     st_sniname},
    {"tlslib", "", "TLS library version linked at run time", st_tlslib},
    {"ftp-pasv", "pasv|epsv <reply>",
     "the address and port a PASV or EPSV reply parses into", st_ftppasv},
    {"proxyurl", "<proxy-arg> [size]", "parse a -P proxy URL into host/port",
     st_proxyurl},
    {"socks5", "", "SOCKS5 handshake framing and credential self-test",
     st_socks5},
    {"ftp-line", "", "get_ftp_line bounds a hostile FTP reply line",
     st_ftpline},
    {"ftp-datasocket", "",
     "the FTP active-mode listener and the PORT or EPRT command naming it",
     st_ftp_datasocket},
    {"ftp-userpass", "", "ftp_split_userpass decodes and bounds URL userinfo",
     st_ftpuser},
    {"ftp-path", "", "ftp_decode_path sends the path the saved name names",
     st_ftppath},
    {"ftp-ctrlchars", "", "send_line rejects a control byte in an FTP command",
     st_ftpctrl},
    {"ftp-cmdlen", "",
     "an FTP command too long for its control line is refused", st_ftpcmdlen},
    {"ftp-sendstall", "",
     "send_line ends on a stop or timeout when the peer stops reading",
     st_ftpsendstall},
    {"ftp-bufs", "",
     "FTP host, port error and PASV address stay inside their buffers",
     st_ftpbufs},
    {NULL, NULL, NULL, NULL},
};
