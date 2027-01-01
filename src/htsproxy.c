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
/* File: Proxy tunneling (HTTP CONNECT, SOCKS5)                 */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htscore.h"

#include "htslib.h"
#include "htsproxy.h"

#include <string.h>

// Read a CRLF line from a non-blocking socket (waits up to timeout per recv).
// Returns the line length (0 = empty), or -1 on timeout/EOF/error.
static int proxy_getline(T_SOC soc, hts_buf s, int timeout) {
  size_t j = 0;

  for (;;) {
    unsigned char ch;
    int n;

    if (!check_readinput_t(soc, timeout))
      return -1; // timed out waiting for data
    n = (int) recv(soc, &ch, 1, 0);
    if (n == 1) {
      if (ch == 13) // CR
        continue;
      if (ch == 10) // LF: end of line
        break;
      if (j >= s.size - 1)
        return -1; // line too long: bound the read against a hostile proxy
      s.p[j++] = (char) ch;
    } else if (n == 0) {
      return -1; // connection closed
    } else {
      if (hts_socket_would_block())
        continue;
      return -1;
    }
  }
  s.p[j] = '\0';
  return (int) j;
}

/* The ":port" of adr's authority, or NULL; never one before host. */
static const char *hts_host_port(const char *adr, const char *host) {
  const char *const port = jump_toport_const(adr);

  return port != NULL && port >= host ? port : NULL;
}

/* Is host[:port] one word of visible ASCII? A proxy that cuts at a space dials
   another host than the cookies were matched for; IDN hosts are punycode. */
static hts_boolean proxy_origin_is_visible(hts_span origin) {
  size_t i;

  for (i = 0; i < origin.len; i++) {
    const unsigned char c = (unsigned char) origin.p[i];

    if (c <= ' ' || c >= 127)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

hts_boolean http_proxy_tunnel(httrackp *opt, htsblk *retour, const char *adr,
                              int timeout) {
  const T_SOC soc = retour->soc;
  const char *const host = jump_identification_const(adr); // host[:port]
  const char *const portsep = hts_host_port(adr, host);    // ":port" or NULL
  char BIGSTK authority[HTS_URLMAXSIZE * 2];
  char BIGSTK req[HTS_URLMAXSIZE * 4 + 1100];
  char line[1024];
  int code;

  if (soc == INVALID_SOCKET)
    return HTS_FALSE;

  // CONNECT needs an explicit host:port; default :80 for http, :443 for https
  authority[0] = '\0';
  if (portsep != NULL)
    strlcatbuff(authority, host, sizeof(authority)); // already host:port
  else {
    const int defport = (strncmp(adr, "https://", 8) == 0) ? 443 : 80;

    snprintf(authority, sizeof(authority), "%s:%d", host, defport);
  }

  // a CR/LF would add a line to the CONNECT request, and a space a word
  if (!proxy_origin_is_visible(hts_span_of(authority))) {
    strcpybuff(retour->msg, "proxy CONNECT: invalid host");
    return HTS_FALSE;
  }

  snprintf(req, sizeof(req), "CONNECT %s HTTP/1.0" H_CRLF "Host: %s" H_CRLF,
           authority, authority);

  // creds go on the CONNECT, not the tunneled origin request
  if (link_has_authorization(retour->req.proxy.name)) {
    char autorisation[1100];

    const int got = hts_basic_auth_value(opt, retour->req.proxy.name,
                                         HTS_BUF(autorisation));

    if (got < 0) {
      strcpybuff(retour->msg, "proxy CONNECT: credentials too long");
      return HTS_FALSE;
    }
    if (got > 0) {
      strlcatbuff(req, "Proxy-Authorization: Basic ", sizeof(req));
      strlcatbuff(req, autorisation, sizeof(req));
      strlcatbuff(req, H_CRLF, sizeof(req));
    }
  }
  strlcatbuff(req, H_CRLF, sizeof(req)); // end of request headers

  // Not sendc(): it would route to TLS when ssl is set (https tunnel)
  {
    const char *p = req;
    size_t remain = strlen(req);
    int stalls = 0;

    while (remain > 0) {
      const int n = hts_send_nosignal(soc, p, remain);

      if (n > 0) {
        p += n;
        remain -= (size_t) n;
        stalls = 0;
      } else {
        const hts_boolean wouldblock = hts_socket_would_block();
        // don't spin forever on a fatal error or an unwritable socket
        if (!wouldblock || !check_writeinput_t(soc, timeout) ||
            ++stalls > 100) {
          strcpybuff(retour->msg, "proxy CONNECT: write error");
          return HTS_FALSE;
        }
      }
    }
  }

  // proxy status line: "HTTP/1.x <code> ..."
  if (proxy_getline(soc, HTS_BUF(line), timeout) < 0) {
    strcpybuff(retour->msg, "proxy CONNECT: no response");
    return HTS_FALSE;
  }
  code = hts_status_line_code(line);
  if (code < 200 || code >= 300) {
    escape_remove_control(line); // the proxy's text goes to the log
    htsblk_failf(retour, "proxy CONNECT refused: %s",
                 strnotempty(line) ? line : "(no status)");
    return HTS_FALSE;
  }

  // drain headers to the blank line; cap the count so a flooding proxy can't
  // stall the crawl
  {
    int headers = 0;

    for (;;) {
      const int n = proxy_getline(soc, HTS_BUF(line), timeout);

      if (n < 0) {
        strcpybuff(retour->msg, "proxy CONNECT: truncated response");
        return HTS_FALSE;
      }
      if (n == 0)
        break; // blank line: tunnel ready
      if (++headers > 64) {
        strcpybuff(retour->msg, "proxy CONNECT: too many response headers");
        return HTS_FALSE;
      }
    }
  }

  return HTS_TRUE;
}

/* SOCKS5 client (RFC 1928, RFC 1929 auth), hostname mode only: the proxy
   resolves the origin name (remote DNS, curl's socks5h). The stream is the
   proxy socket, or a scripted buffer under -#test=socks5. */

#define SOCKS5_VERSION 0x05
#define SOCKS5_AUTH_VERSION 0x01
#define SOCKS5_METHOD_NONE 0x00
#define SOCKS5_METHOD_USERPASS 0x02
#define SOCKS5_METHOD_NOACCEPTABLE 0xFF
#define SOCKS5_CMD_CONNECT 0x01
#define SOCKS5_ATYP_IPV4 0x01
#define SOCKS5_ATYP_DOMAIN 0x03
#define SOCKS5_ATYP_IPV6 0x04
#define SOCKS5_MAXFIELD 255 /* one length byte: host, user and password */

typedef struct socks5_stream {
  T_SOC soc; /* INVALID_SOCKET when scripted (self-test) */
  int timeout;
  socks5_test_io *io;
} socks5_stream;

// Unsigned frames keep 0xFF and length bytes positive.
#define SOCKS5_BUF(ARR)                                                        \
  hts_buf_at((char *) (ARR), sizeof(ARR) + HTS_BUF_GUARD_(ARR))

static hts_boolean socks5_fail(hts_buf msg, const char *text) {
  hts_buf_cpy(msg, text);
  return HTS_FALSE;
}

/* Fill buf or fail, because a short read would desync the SOCKS stream. */
static hts_boolean socks5_read_n(socks5_stream *st, hts_buf buf) {
  const size_t n = buf.size;
  size_t got = 0;
  int stalls = 0;

  if (st->soc == INVALID_SOCKET) { /* scripted */
    socks5_test_io *const io = st->io;

    if (n > io->reply_len - io->consumed)
      return HTS_FALSE;
    memcpy(buf.p, io->reply + io->consumed, n);
    io->consumed += n;
    return HTS_TRUE;
  }
  while (got < n) {
    const int r = (int) recv(st->soc, buf.p + got, (int) (n - got), 0);

    if (r > 0) {
      got += (size_t) r;
      stalls = 0;
    } else if (r == 0) {
      return HTS_FALSE; // proxy closed mid-frame
    } else {
      const hts_boolean wouldblock = hts_socket_would_block();
      if (!wouldblock || !check_readinput_t(st->soc, st->timeout) ||
          ++stalls > 100)
        return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

static hts_boolean socks5_write_all(socks5_stream *st, hts_span buf) {
  const char *p = buf.p;
  size_t remain = buf.len;
  int stalls = 0;

  if (st->soc == INVALID_SOCKET) { /* scripted */
    socks5_test_io *const io = st->io;

    if (buf.len > sizeof(io->sent) - io->sent_len)
      return HTS_FALSE;
    memcpy(io->sent + io->sent_len, buf.p, buf.len);
    io->sent_len += buf.len;
    return HTS_TRUE;
  }
  while (remain > 0) {
    // Not sendc(): the socket is still plain here, and that would route to TLS
    const int n = hts_send_nosignal(st->soc, p, remain);

    if (n > 0) {
      p += n;
      remain -= (size_t) n;
      stalls = 0;
    } else {
      const hts_boolean wouldblock = hts_socket_would_block();
      if (!wouldblock || !check_writeinput_t(st->soc, st->timeout) ||
          ++stalls > 100)
        return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

static const char *socks5_rep_message(unsigned char rep) {
  switch (rep) {
  case 0x01:
    return "general failure";
  case 0x02:
    return "connection not allowed by ruleset";
  case 0x03:
    return "network unreachable";
  case 0x04:
    return "host unreachable";
  case 0x05:
    return "connection refused";
  case 0x06:
    return "TTL expired";
  case 0x07:
    return "command not supported";
  case 0x08:
    return "address type not supported";
  default:
    return "unknown error";
  }
}

/* The reply's BND.ADDR is variable-length: consume exactly what ATYP says, or
   the leftover bytes prepend to the first origin (or TLS) read. */
static hts_boolean socks5_read_reply(socks5_stream *st, hts_buf msg) {
  unsigned char head[4];
  unsigned char addr[SOCKS5_MAXFIELD];
  unsigned char port[2];
  size_t addrlen;

  if (!socks5_read_n(st, SOCKS5_BUF(head)))
    return socks5_fail(msg, "SOCKS5: no reply from proxy");
  if (head[0] != SOCKS5_VERSION)
    return socks5_fail(msg, "SOCKS5: bad version in reply");
  if (head[1] != 0x00) {
    hts_buf_printf_clip(msg, "SOCKS5 connect failed: %s",
                        socks5_rep_message(head[1]));
    return HTS_FALSE;
  }
  switch (head[3]) {
  case SOCKS5_ATYP_IPV4:
    addrlen = 4;
    break;
  case SOCKS5_ATYP_IPV6:
    addrlen = 16;
    break;
  case SOCKS5_ATYP_DOMAIN: {
    unsigned char len[1];

    if (!socks5_read_n(st, SOCKS5_BUF(len)))
      return socks5_fail(msg, "SOCKS5: truncated reply");
    addrlen = len[0]; // <= 255, always fits addr[]
    break;
  }
  default: // unknown length: the stream cannot be resynchronized
    return socks5_fail(msg, "SOCKS5: unknown address type in reply");
  }
  if (!socks5_read_n(st, hts_buf_at((char *) addr, addrlen)))
    return socks5_fail(msg, "SOCKS5: truncated reply address");
  if (!socks5_read_n(st, SOCKS5_BUF(port))) // BND.PORT, unused
    return socks5_fail(msg, "SOCKS5: truncated reply port");
  return HTS_TRUE;
}

static hts_boolean socks5_negotiate(socks5_stream *st, hts_span host, int port,
                                    hts_span user, hts_span pass, hts_buf msg) {
  // socks5_credentials refuses an empty username
  const hts_boolean want_auth = user.len != 0;
  unsigned char frame[3 + SOCKS5_MAXFIELD + SOCKS5_MAXFIELD];
  unsigned char rep[2];

  /* greeting */
  frame[0] = SOCKS5_VERSION;
  frame[1] = (unsigned char) (want_auth ? 2 : 1);
  frame[2] = SOCKS5_METHOD_NONE;
  frame[3] = SOCKS5_METHOD_USERPASS;
  if (!socks5_write_all(st, hts_span_at((const char *) frame, 2 + frame[1])))
    return socks5_fail(msg, "SOCKS5: write error");
  if (!socks5_read_n(st, SOCKS5_BUF(rep)))
    return socks5_fail(msg, "SOCKS5: no method reply from proxy");
  if (rep[0] != SOCKS5_VERSION)
    return socks5_fail(msg, "SOCKS5: bad version in method reply");
  switch (rep[1]) {
  case SOCKS5_METHOD_NONE:
    break;
  case SOCKS5_METHOD_USERPASS:
    if (!want_auth)
      return socks5_fail(msg,
                         "SOCKS5: proxy requires authentication, none given");
    /* RFC 1929 sub-negotiation; its version byte is 0x01, not 0x05 */
    frame[0] = SOCKS5_AUTH_VERSION;
    frame[1] = (unsigned char) user.len;
    memcpy(frame + 2, user.p, user.len);
    frame[2 + user.len] = (unsigned char) pass.len;
    memcpy(frame + 3 + user.len, pass.p, pass.len);
    if (!socks5_write_all(
            st, hts_span_at((const char *) frame, 3 + user.len + pass.len)))
      return socks5_fail(msg, "SOCKS5: write error");
    if (!socks5_read_n(st, SOCKS5_BUF(rep)))
      return socks5_fail(msg, "SOCKS5: no authentication reply");
    if (rep[1] != 0x00)
      return socks5_fail(msg, "SOCKS5: authentication failed");
    break;
  case SOCKS5_METHOD_NOACCEPTABLE:
    return socks5_fail(
        msg, "SOCKS5: proxy accepts no authentication method we offer");
  default:
    return socks5_fail(msg, "SOCKS5: proxy selected an unknown method");
  }

  /* CONNECT to the origin, by name */
  frame[0] = SOCKS5_VERSION;
  frame[1] = SOCKS5_CMD_CONNECT;
  frame[2] = 0x00; // RSV
  frame[3] = SOCKS5_ATYP_DOMAIN;
  frame[4] = (unsigned char) host.len;
  memcpy(frame + 5, host.p, host.len);
  frame[5 + host.len] = (unsigned char) (port >> 8);
  frame[6 + host.len] = (unsigned char) (port & 0xFF);
  if (!socks5_write_all(st, hts_span_at((const char *) frame, 7 + host.len)))
    return socks5_fail(msg, "SOCKS5: write error");

  return socks5_read_reply(st, msg);
}

/* Decode the proxy userinfo into the two RFC 1929 fields. Split on the first
   colon of the still-escaped string, so a %3A stays inside the username. */
static hts_boolean socks5_credentials(httrackp *opt, const char *proxy_name,
                                      hts_buf user, hts_buf pass, hts_buf msg) {
  const char *const a = jump_identification_const(proxy_name); // past the '@'
  const char *const astart = jump_protocol_const(proxy_name);
  char userinfo[1024];
  char *colon;

  if (a <= astart ||
      !hts_buf_put_span(HTS_BUF(userinfo), hts_span_between(astart, a - 1)))
    return socks5_fail(msg, "SOCKS5: credentials too long");
  colon = strchr(userinfo, ':');
  if (colon != NULL)
    *colon++ = '\0';
  hts_buf_cpy(
      user, unescape_http(OPT_GET_BUFF(opt), OPT_GET_BUFF_SIZE(opt), userinfo));
  hts_buf_cpy(pass, colon != NULL ? unescape_http(OPT_GET_BUFF(opt),
                                                  OPT_GET_BUFF_SIZE(opt), colon)
                                  : "");
  // a clipped secret would authenticate as another one, so reject it
  if (strlen(user.p) > SOCKS5_MAXFIELD || strlen(pass.p) > SOCKS5_MAXFIELD)
    return socks5_fail(msg, "SOCKS5: credentials too long");
  if (user.p[0] == '\0')
    return socks5_fail(msg, "SOCKS5: empty proxy username");
  return HTS_TRUE;
}

static hts_boolean socks5_handshake_stream(httrackp *opt, socks5_stream *st,
                                           const char *adr,
                                           const char *proxy_name, int ssl,
                                           hts_buf msg) {
  const char *const start = jump_identification_const(adr);
  const char *const portsep = hts_host_port(adr, start);
  const hts_span host =
      portsep != NULL ? hts_span_between(start, portsep) : hts_span_of(start);
  // sized for the whole userinfo: decoding shrinks, so an over-long credential
  // lands intact and is rejected below rather than silently clipped
  char user[1024] = "";
  char pass[1024] = "";
  int port = ssl ? 443 : 80;

  if (host.len == 0 || host.len > SOCKS5_MAXFIELD)
    return socks5_fail(msg, "SOCKS5: invalid origin host");
  if (host.p[0] == '[') // ATYP=domain cannot carry an IPv6 literal
    return socks5_fail(msg, "SOCKS5: IPv6 literal origin is not supported");
  if (!proxy_origin_is_visible(host))
    return socks5_fail(msg, "SOCKS5: invalid origin host");
  // An empty "host:" is refused here, unlike on the direct path.
  if (portsep != NULL && !hts_parse_url_port(portsep + 1, &port))
    return socks5_fail(msg, "SOCKS5: invalid origin port");
  if (link_has_authorization(proxy_name)) {
    if (!socks5_credentials(opt, proxy_name, HTS_BUF(user), HTS_BUF(pass), msg))
      return HTS_FALSE;
  }
  return socks5_negotiate(st, host, port, hts_span_of(user), hts_span_of(pass),
                          msg);
}

hts_boolean socks5_handshake(httrackp *opt, htsblk *retour, const char *adr,
                             int timeout) {
  socks5_stream st;
#if HTS_USEOPENSSL
  const int ssl = retour->ssl;
#else
  const int ssl = 0;
#endif

  if (retour->soc == INVALID_SOCKET)
    return HTS_FALSE;
  st.soc = retour->soc;
  st.timeout = timeout;
  st.io = NULL;
  return socks5_handshake_stream(opt, &st, adr, retour->req.proxy.name, ssl,
                                 HTS_BUF(retour->msg));
}

hts_boolean socks5_handshake_scripted(httrackp *opt, const char *adr,
                                      const char *proxy_name,
                                      socks5_test_io *io) {
  socks5_stream st;

  st.soc = INVALID_SOCKET;
  st.timeout = 0;
  st.io = io;
  io->consumed = 0;
  io->sent_len = 0;
  io->msg[0] = '\0';
  return socks5_handshake_stream(opt, &st, adr, proxy_name, 0,
                                 HTS_BUF(io->msg));
}
