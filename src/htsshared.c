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
/* File: file, URL, socket and hex helpers that htsserver,     */
/*       proxytrack and libhttrack each compile in, unexported  */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/* For the engine-only socket helpers; libhttrack defines it already. */
#ifndef HTS_INTERNAL_BYTECODE
#define HTS_INTERNAL_BYTECODE
#endif
#include "htsshared.h"
#include "htsctype.h"
#include "htsnet.h"
#include "htsinternal.h"

#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

hts_boolean hts_shared_linput_drops(char c, int flags) {
  return c == 13 || c == 9 || c == 12 ||
         (c == 0 && (flags & HTS_LINPUT_SKIP_NUL) != 0);
}

int hts_shared_linput(FILE *fp, hts_buf s, int flags) {
  int c = EOF;
  size_t j = 0;

  assertf(s.size > 1);
  while (j + 1 < s.size) {
    c = fgetc(fp);
    if (c == 10)
      c = -1;
    else if (c != EOF && !hts_shared_linput_drops((char) c, flags))
      s.p[j++] = (char) c;
    if (c == EOF) /* end of file, or the newline set it */
      break;
  }
  if (j + 1 == s.size && c != EOF) {
    /* Stopped at the bound: consume the newline, or the next read returns "" */
    if ((flags & HTS_LINPUT_DROP_TAIL) != 0) {
      while ((c = fgetc(fp)) != 10 && c != EOF)
        ;
    } else {
      while ((c = fgetc(fp)) == 13)
        ;
      if (c != 10 && c != EOF)
        ungetc(c, fp);
    }
  }
  s.p[j] = '\0';
  return (int) j;
}

hts_boolean hts_shared_fexist(const char *s) {
  struct stat st;

  memset(&st, 0, sizeof(st));
  return stat(s, &st) == 0 && S_ISREG(st.st_mode);
}

hts_boolean hts_shared_link_has_authority(const char *lien) {
  const char *a = lien;

  if (hts_isalpha((const unsigned char) *a)) {
    while (hts_isalpha((const unsigned char) *a))
      a++;
    if (*a == ':')
      a++;
    else
      return HTS_FALSE;
  }
  return strncmp(a, "//", 2) == 0;
}

hts_boolean hts_url_absolute(hts_buf out, const char *adr, const char *fil) {
  return hts_buf_printf(out, "%s%s%s%s",
                        hts_shared_link_has_authority(adr) ? "" : "http://",
                        adr, fil[0] != '\0' && fil[0] != '/' ? "/" : "", fil);
}

hts_boolean hts_shared_readable(T_SOC soc, time_t deadline) {
  fd_set fds;
  struct timeval tv;
  time_t left = 0;

  if (soc == INVALID_SOCKET || !hts_soc_selectable(soc))
    return HTS_FALSE;
  if (deadline != 0) {
    left = deadline - time(NULL);
    if (left <= 0)
      return HTS_FALSE;
  }
  FD_ZERO(&fds);
  FD_SET(soc, &fds);
  tv.tv_sec = (long) left;
  tv.tv_usec = 0;
  /* No deadline: wait forever. */
  struct timeval *const timeout = deadline != 0 ? &tv : NULL;
  return select((int) soc + 1, &fds, NULL, NULL, timeout) > 0 &&
         FD_ISSET(soc, &fds);
}

int hts_shared_linputsoc(T_SOC soc, hts_buf s, time_t deadline,
                         hts_boolean *cut) {
  int c;
  size_t j = 0;
  hts_boolean ended = HTS_FALSE;

  *cut = HTS_FALSE;
  hts_buf_cpy(s, "");
  if (!hts_shared_readable(soc, deadline))
    return -1;
  do {
    unsigned char ch;

    if (hts_shared_readable(soc, deadline) &&
        recv(soc, (char *) &ch, 1, 0) == 1) {
      c = ch;
    } else {
      c = EOF;
    }
    switch (c) {
    case EOF:
    case 13:
    case 9:
    case 12:
      break;
    case 10:
      ended = HTS_TRUE;
      break;
    default:
      if (j + 1 < s.size)
        s.p[j++] = (char) c;
      else
        *cut = HTS_TRUE;
      break;
    }
  } while (!ended && c != EOF);
  if (!ended) {
    /* a line the deadline or the peer cut off is not a line */
    hts_buf_cpy(s, "");
    return -1;
  }
  s.p[j] = '\0';
  return (int) j;
}

hts_boolean hts_shared_gethost(const char *hostname, SOCaddr *server) {
  if (hostname != NULL && *hostname != '\0') {
#if HTS_INET6 == 0
    /* ipV4 resolver */
    struct hostent *hp = gethostbyname(hostname);

    if (hp != NULL) {
      if (hp->h_length) {
        SOCaddr_copyaddr2(*server, hp->h_addr_list[0], hp->h_length);
        return HTS_TRUE;
      }
    }
#else
    /* ipV6 resolver */
    struct addrinfo *res = NULL;
    struct addrinfo hints;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = PF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    if (getaddrinfo(hostname, NULL, &hints, &res) == 0) {
      if (res) {
        if ((res->ai_addr) && (res->ai_addrlen)) {
          SOCaddr_copyaddr2(*server, res->ai_addr, res->ai_addrlen);
          freeaddrinfo(res);
          return HTS_TRUE;
        }
      }
    }
    if (res) {
      freeaddrinfo(res);
    }
#endif
  }
  return HTS_FALSE;
}

T_SOC hts_shared_listen(SOCaddr *addr, int socktype, int backlog,
                        SOCaddr *bound, int *lasterr) {
  const T_SOC soc = (T_SOC) socket(SOCaddr_sinfamily(*addr), socktype, 0);
  int err;

  if (soc == INVALID_SOCKET) {
    err = hts_socket_errno();
  } else {
    if (bind(soc, &SOCaddr_sockaddr(*addr), SOCaddr_size(*addr)) == 0) {
      SOClen len = SOCaddr_capacity(*bound);

      if ((bound == NULL ||
           getsockname(soc, &SOCaddr_sockaddr(*bound), &len) == 0) &&
          (socktype != SOCK_STREAM || listen(soc, backlog) == 0)) {
        if (lasterr != NULL)
          *lasterr = 0;
        return soc;
      }
    }
    /* read before the close, which may overwrite it */
    err = hts_socket_errno();
    hts_closesocket(soc);
  }
  if (lasterr != NULL)
    *lasterr = err;
  return INVALID_SOCKET;
}

hts_boolean hts_hex_encode(hts_span raw, hts_buf out) {
  static const char digits[] = "0123456789abcdef";
  size_t i;

  if (out.size == 0)
    return HTS_FALSE;
  if (raw.len > (out.size - 1) / 2) {
    out.p[0] = '\0';
    return HTS_FALSE;
  }
  for (i = 0; i < raw.len; i++) {
    const unsigned char c = (unsigned char) raw.p[i];

    out.p[2 * i] = digits[c >> 4];
    out.p[2 * i + 1] = digits[c & 0x0f];
  }
  out.p[2 * raw.len] = '\0';
  return HTS_TRUE;
}
