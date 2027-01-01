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

Please visit our Website: http://www.httrack.com
*/

/* ------------------------------------------------------------ */
/* File: ProxyTrack, httrack cache-based proxy                  */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/*

/\/\/\/\/\/\/\/\/\/\/\/\/\ PENDING WORK /\/\/\/\/\/\/\/\/\/\/\/\/\
- Etag update handling
- Other cache archive handling (.arc)
- Live plug/unplug of archives
- Listing
\/\/\/\/\/\/\/\/\/\/\/\/\/ PENDING WORK \/\/\/\/\/\/\/\/\/\/\/\/\/

*/

/*
Architecture rough draft
Xavier Roche 2005

Aim: Building a sub-proxy to be linked with other top level proxies (such as Squid)
Basic design: Classical HTTP/1.0 proxy server, with ICP server support
Internal data design: HTTrack cache indexing in fast hashtables, with 'pluggable' design (add/removal of caches on-the-fly)

Index structure organization:
-----------------------------

foo/hts-cache/new.zip	-----> Index[0]   \
bar/hts-cache/new.zip   -----> Index[1]  >  Central Index Lookup (CIL)
baz/hts-cache/new.zip   -----> Index[2] /
..			-----> ..

Indexes are hashtables with URL (STRING) -> INTEGER lookup.

URL -----> CIL			Ask for index ID
URL -----> Index[ID]		Ask for index properties (ZIP cache index)

Lookup of an entry:
-------------------

ID = CIL[URL]
If ID is valid Then
	return SUCCESS
Else
	return FAILURE
EndIf

Fetching of an entry:
---------------------

RESOURCE = null
ID = CIL[URL]
If ID is valid Then
	OFFSET = Index[ID][URL]
	If OFFSET is valid Then
		RESOURCE = Fetch(ID, OFFSET)
	EndIf
EndIf

Removal of index N:
-------------------

For all entries in Index[N]
	URL(key) -----> Lookup all other caches
		Found: Replace in CIL
		Not Found: Delete entry in CIL
Done
Delete Index[N]

Adding of index N:
------------------

Build Index[N]
For all entries in Index[N]
	URL(key) -----> Lookup in CIL
		Found: Do nothing if corresponding Cache is newer than this one
		Not Found: Add/Replace entry in CIL
Done

Remark: If no cache newer than the added one is found, all entries can be added without any lookup (optim)

*/

/* HTTrack definitions */
#define HTSSAFE_ABORT_FUNCTION(A,B,C)
/* For the engine-only socket helpers, which htsbase.h already reaches */
#define HTS_INTERNAL_BYTECODE
#include "htsbase.h"
#include "htsnet.h"
#undef HTS_INTERNAL_BYTECODE
#include "htslib.h"
#include "htsthread.h"
#include "htsglobal.h"
#include "htsurlport.h"
#include "htsdate.h"
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#ifdef _WIN32
#else
#include <arpa/inet.h>
#endif
/* END specific definitions */

/* String */
#include "proxystrings.h"

/* Network base */
#include "htsbasenet.h"

/* définitions globales */
#include "htsglobal.h"

/* htsweb */
#include "coucal.h"

/* ProxyTrack */
#include "proxytrack.h"
#include "htsshared.h"

/* Store manager */
#include "../minizip/mztools.h"
#include "store.h"
#include "../htscache.h" /* the sizes htscachecodec.h expands */
#include "../htscachecodec.h"

/* threads */
#ifdef _WIN32
#include <process.h>            /* _beginthread, _endthread */
#else
#include <pthread.h>
#endif

/* External references */
#define webhttrack_lock(A) do{}while(0)

/* Static definitions */

/* Bound the next recv() on a client by `seconds`. */
static void set_recv_timeout(T_SOC soc, int seconds) {
#ifdef _WIN32
  DWORD tv = (DWORD) seconds * 1000;
#else
  struct timeval tv;

  tv.tv_sec = seconds;
  tv.tv_usec = 0;
#endif
  (void) setsockopt(soc, SOL_SOCKET, SO_RCVTIMEO, (const char *) &tv,
                    sizeof(tv));
}

/* recv() that gives up at `deadline`, so a client trickling bytes cannot hold
   the thread past it. */
static int recv_until(T_SOC soc, hts_buf buf, time_t deadline) {
  const time_t left = deadline - time(NULL);

  if (left <= 0)
    return -1;
  set_recv_timeout(soc, (int) left);
  return (int) recv(soc, buf.p, (int) buf.size, 0);
}

static String getip(SOCaddr * server) {
  String s = STRING_EMPTY;
  char *dotted = malloct(SOCADDR_INETNTOA_PORT_SIZE);

  if (dotted == NULL) {
    proxytrack_print_log(CRITICAL, "memory exhausted");
    return s;
  }
  // fails only on a buffer smaller than SOCADDR_INETNTOA_PORT_SIZE
  assertf(SOCaddr_inetntoa_port(dotted, SOCADDR_INETNTOA_PORT_SIZE, *server));
  StringAttach(&s, &dotted);
  return s;
}

/* Winsock codes are not in strerror(); read the system message table. */
static const char *socket_error_string(int err, hts_buf buf) {
#ifdef _WIN32
  DWORD len =
      FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                     NULL, (DWORD) err, 0, buf.p, (DWORD) buf.size, NULL);

  /* the table punctuates its strings with a trailing ".\r\n" */
  while (len != 0 && (unsigned char) buf.p[len - 1] <= ' ') {
    buf.p[--len] = '\0';
  }
  if (len == 0) {
    hts_buf_cpy_clip(buf, "unknown error");
  }
#else
  hts_buf_cpy_clip(buf, strerror(err));
#endif
  return buf.p;
}

/* hts_shared_gethost() uses getaddrinfo(), which never sets errno. */
#define SMALLSERVER_ERR_RESOLVE (-1)

/* socktype is SOCK_STREAM or SOCK_DGRAM. On INVALID_SOCKET *lasterr carries the
   error, read before the close() that would overwrite it. */
static T_SOC smallserver_init(const char *adr, int port, int socktype,
                              int *lasterr) {
  SOCaddr server;
  SOCaddr_initany(server);
  if (!hts_shared_gethost(adr, &server)) {
    *lasterr = SMALLSERVER_ERR_RESOLVE;
    return INVALID_SOCKET;
  }
  SOCaddr_initport(server, port);
  return hts_shared_listen(&server, socktype, 10, NULL, lasterr);
}

static int proxytrack_start(PT_Indexes indexes, T_SOC soc, T_SOC socICP);
int proxytrack_main(char *proxyAddr, int proxyPort, char *icpAddr, int icpPort,
                    PT_Indexes index) {
  int returncode = 0;
  int tcpErr = 0, udpErr = 0;
  T_SOC soc = smallserver_init(proxyAddr, proxyPort, SOCK_STREAM, &tcpErr);
  T_SOC socICP = smallserver_init(icpAddr, icpPort, SOCK_DGRAM, &udpErr);

  if (soc != INVALID_SOCKET && socICP != INVALID_SOCKET) {

    printf("HTTP Proxy installed on %s:%d/\n", proxyAddr, proxyPort);
    printf("ICP Proxy installed on %s:%d/\n", icpAddr, icpPort);
#ifndef _WIN32
    {
      pid_t pid = getpid();

      printf("PID=%d\n", (int) pid);
    }
#endif
    fflush(stdout);
    fflush(stderr);
    //
    if (!proxytrack_start(index, soc, socICP)) {
      int last_errno = errno;

      fprintf(stderr, "Unable to create the server: %s\n",
              strerror(last_errno));
      hts_closesocket(soc);
      printf("Done\n");
      returncode = 1;
    } else {
      returncode = 0;
    }
  } else {
    const hts_boolean icpFailed = (soc != INVALID_SOCKET);
    const int err = icpFailed ? udpErr : tcpErr;
    char errbuf[192];

    if (err == SMALLSERVER_ERR_RESOLVE) {
      fprintf(stderr,
              "Unable to initialize a temporary server : cannot resolve %s\n",
              icpFailed ? icpAddr : proxyAddr);
    } else {
      fprintf(stderr,
              "Unable to initialize a temporary server : cannot bind %s port %d"
              " on %s: %s (%d)\n",
              icpFailed ? "udp" : "tcp", icpFailed ? icpPort : proxyPort,
              icpFailed ? icpAddr : proxyAddr,
              socket_error_string(err, HTS_BUF(errbuf)), err);
    }
    returncode = 1;
  }
  printf("EXITED\n");
  fflush(stdout);
  fflush(stderr);
  return returncode;
}

static const char *GetHttpMessage(int statuscode) {
  const char *const text = hts_status_reason(statuscode);

  return text != NULL ? text : "Unknown HTTP Error";
}

static void proxytrack_add_DAV_Item(String * item, String * buff,
                                    const char *filename, size_t size,
                                    time_t timestamp, const char *mime,
                                    int isDir, int isRoot, int isDefault) {
  struct tm timetmbuf;
  struct tm *timetm = &timetmbuf;

  if (timestamp == (time_t) 0 || timestamp == (time_t) - 1) {
    timestamp = time(NULL);
  }
  if (hts_gmtime(timestamp, timetm)) {
    char tms[256 + 1];
    const char *name;

    hts_format_rfc822(HTS_BUF(tms), timetm, " GMT");

    if (mime == NULL || *mime == 0)
      mime = "application/octet-stream";

    StringLength(*buff) = 0;
    escapexml(filename, buff);

    name = strrchr(StringBuff(*buff), '/');
    if (name != NULL)
      name++;
    if (name == NULL || *name == 0) {
      if (strcmp(mime, "text/html") == 0)
        name = "Default Document for the Folder.html";
      else
        name = "Default Document for the Folder";
    }

    /* The path lands here twice and escapexml() expands '&' fivefold, so no
       fixed reserve bounds it (#836). */
    StringSprintf(
        *item,
        "<response xmlns=\"DAV:\">\r\n"
        "<href>/webdav%s%s</href>\r\n"
        "<propstat>\r\n"
        "<prop>\r\n"
        "<displayname>%s</displayname>\r\n"
        "<iscollection>%d</iscollection>\r\n"
        "<haschildren>%d</haschildren>\r\n"
        "<isfolder>%d</isfolder>\r\n"
        "<resourcetype>%s</resourcetype>\r\n"
        "<creationdate>%d-%02d-%02dT%02d:%02d:%02dZ</creationdate>\r\n"
        "<getlastmodified>%s</getlastmodified>\r\n"
        "<supportedlock></supportedlock>\r\n"
        "<lockdiscovery/>\r\n"
        "<getcontenttype>%s</getcontenttype>\r\n"
        "<getcontentlength>%d</getcontentlength>\r\n"
        "<isroot>%d</isroot>\r\n"
        "</prop>\r\n"
        "<status>HTTP/1.1 200 OK</status>\r\n"
        "</propstat>\r\n"
        "</response>\r\n",
        /* */
        (StringBuff(*buff)[0] == '/') ? "" : "/", StringBuff(*buff), name,
        isDir ? 1 : 0, isDir ? 1 : 0, isDir ? 1 : 0,
        isDir ? "<collection/>" : "", timetm->tm_year + 1900,
        timetm->tm_mon + 1, timetm->tm_mday, timetm->tm_hour, timetm->tm_min,
        timetm->tm_sec, tms, isDir ? "httpd/unix-directory" : mime, (int) size,
        isRoot ? 1 : 0);
  }
}

/* The RFC822 date of a cache entry as a time_t, clipped to its range, or 0 if
   it does not parse. */
static time_t get_time_rfc822(const char *s) {
  struct tm result;

  if (convert_time_rfc822(&result, s) == NULL)
    return (time_t) 0;
  return hts_time_clip(hts_utc_seconds(&result));
}

static PT_Element proxytrack_process_DAV_Request(PT_Indexes indexes,
                                                 const char *urlFull,
                                                 int depth) {
  const char *file = jump_protocol_and_auth(urlFull);

  if ((file = strchr(file, '/')) == NULL)
    return NULL;

  if (strncmp(file, "/webdav", 7) != 0) {
    PT_Element elt = PT_ElementNew();

    if (elt == NULL)
      return NULL;
    elt->statuscode = 405;
    strcpybuff(elt->msg, "Method Not Allowed");
    return elt;
  }

  /* Skip /webdav */
  file += 7;

  /* */
  {
    PT_Element elt = PT_ElementNew();
    int i, isDir;
    String url = STRING_EMPTY;
    String response = STRING_EMPTY;
    String item = STRING_EMPTY;
    String itemUrl = STRING_EMPTY;
    String buff = STRING_EMPTY;

    StringClear(response);
    StringClear(item);
    StringClear(itemUrl);
    StringClear(buff);

    /* Canonize URL */
    StringCopy(url, file + ((file[0] == '/') ? 1 : 0));
    if (StringLength(url) > 0) {
      if (StringBuff(url)[StringLength(url) - 1] == '/') {
        StringBuffRW(url)[StringLength(url) - 1] = '\0';
        StringLength(url)--;
      }
    }

    /* Form response */
    StringSprintf(response, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
                            "<multistatus xmlns=\"DAV:\">\r\n");
    /* */

    /* Root */
    StringLength(item) = 0;
    proxytrack_add_DAV_Item(&item, &buff, StringBuff(url), /*size */ 0,
      /*timestamp */ (time_t) 0, /*mime */ NULL, /*isDir */ 1, /*isRoot */ 1,
/*isDefault */ 0);
    StringMemcat(response, StringBuff(item), StringLength(item));

    /* Childrens (Depth > 0) */
    if (depth > 0) {
      time_t timestampRep = (time_t) - 1;
      const char *prefix = StringBuff(url);
      char **list = PT_Enumerate(indexes, prefix, 0);

      if (list != NULL) {
        for(isDir = 1; isDir >= 0; isDir--) {
          for(i = 0; list[i] != NULL; i++) {
            const char *thisUrl = list[i];
            const char *mimeType = "application/octet-stream";
            unsigned int thisUrlLen = (unsigned int) strlen(thisUrl);
            /* the folder's default document is enumerated as an empty name */
            int thisIsDir = (hts_lastchar(thisUrl) == '/') ? 1 : 0;

            /* Item URL */
            StringSprintf(itemUrl, "/%s/%s", prefix, thisUrl);
            if (!StringNotEmpty(itemUrl)) { /* formatting gave up: unnameable */
              continue;
            }
            if (thisIsDir) { /* drop the trailing '/' */
              StringPopRight(itemUrl);
            }

            if (thisIsDir == isDir) {
              size_t size = 0;
              time_t timestamp = (time_t) 0;
              PT_Element file = NULL;

              /* Item stats */
              if (!isDir) {
                file =
                  PT_ReadIndex(indexes, StringBuff(itemUrl) + 1, FETCH_HEADERS);
                if (file != NULL && file->statuscode == HTTP_OK) {
                  size = file->size;
                  if (file->lastmodified[0] != '\0') {
                    timestamp = get_time_rfc822(file->lastmodified);
                  }
                  if (timestamp == (time_t) 0) {
                    if (timestampRep == (time_t) - 1) {
                      timestampRep = 0;
                      if (file->indexId != -1) {
                        timestampRep =
                          PT_Index_Timestamp(PT_GetIndex
                                             (indexes, file->indexId));
                      }
                    }
                    timestamp = timestampRep;
                  }
                  if (hts_mime_declared(file->contenttype)) {
                    mimeType = file->contenttype;
                  }
                }
              }

              /* Add item */
              StringLength(item) = 0;
              proxytrack_add_DAV_Item(&item, &buff, StringBuff(itemUrl), size,
                                      timestamp, mimeType, isDir, /*isRoot */ 0,
                /*isDefault */ (thisUrlLen == 0));
              StringMemcat(response, StringBuff(item), StringLength(item));

              /* Wipe element */
              if (file != NULL)
                PT_Element_Delete(&file);
            }
          }
        }
        PT_Enumerate_Delete(&list);
      }                         /* items != NULL */
    }

    /* Depth > 0 */
    /* End of responses */
    StringCat(response, "</multistatus>\r\n");

    StringFree(item);
    StringFree(itemUrl);
    StringFree(url);
    StringFree(buff);

    if (elt != NULL) {
      elt->size = StringLength(response);
      elt->adr = StringAcquire(&response);
      elt->statuscode = 207; /* Multi-Status */
      strcpybuff(elt->charset, "utf-8");
      strcpybuff(elt->contenttype, "text/xml");
      strcpybuff(elt->msg, "Multi-Status");
    }
    StringFree(response);

    return elt;
  }
  return NULL;
}

static PT_Element proxytrack_process_HTTP_List(PT_Indexes indexes,
                                               const char *url) {
  char **list = PT_Enumerate(indexes, url, 0);

  if (list != NULL) {
    PT_Element elt = PT_ElementNew();
    int i, isDir;
    String html = STRING_EMPTY;

    StringClear(html);
    StringCat(html,
              "<html>" PROXYTRACK_COMMENT_HEADER
              DISABLE_IE_FRIENDLY_HTTP_ERROR_MESSAGES "<head>\r\n"
              "<title>ProxyTrack " PROXYTRACK_VERSION " Catalog</title>"
              "</head>\r\n" "<body>\r\n" "<h3>Directory index:</h3><br />"
              "<br />" "<hr>" "<tt>[DIR] <a href=\"..\">..</a></tt><br />");
    for(isDir = 1; isDir >= 0; isDir--) {
      for(i = 0; list[i] != NULL; i++) {
        char *thisUrl = list[i];
        int thisIsDir = (hts_lastchar(thisUrl) == '/') ? 1 : 0;

        if (thisIsDir == isDir) {
          if (isDir)
            StringCat(html, "<tt>[DIR] ");
          else
            StringCat(html, "<tt>&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;");
          StringCat(html, "<a href=\"");
          if (isDir) {
            StringCat(html, "http://proxytrack/");
          }
          StringCat(html, url);
          StringCat(html, list[i]);
          StringCat(html, "\">");
          StringCat(html, list[i]);
          StringCat(html, "</a></tt><br />");
        }
      }
    }
    StringCat(html, "</body>" "</html>");
    PT_Enumerate_Delete(&list);
    if (elt != NULL) {
      elt->size = StringLength(html);
      elt->adr = StringAcquire(&html);
      elt->statuscode = HTTP_OK;
      strcpybuff(elt->charset, "iso-8859-1");
      strcpybuff(elt->contenttype, "text/html");
      strcpybuff(elt->msg, "OK");
    }
    StringFree(html);
    return elt;
  }
  return NULL;
}

/* Returns 0 when the reader refused the body, because the send skips it and a
   kept-alive peer would desync. */
static size_t element_body_size(const PT_Element element) {
  return (element != NULL && element->adr != NULL) ? element->size : 0;
}

/* Drop the control bytes of a cache field, so it cannot end its header line. */
static void strip_controls(char *s) {
  char *out = s;

  for (; *s != '\0'; s++) {
    if ((unsigned char) *s >= 0x20 && *s != 0x7f)
      *out++ = *s;
  }
  *out = '\0';
}

/* Must a reply with this status end at its headers? */
static hts_boolean status_forbids_body(int code) {
  return code == HTTP_NO_CONTENT || code == HTTP_RESET_CONTENT ||
         code == HTTP_NOT_MODIFIED;
}

/* Fill all of buf: a slow client may split it over several recv(). */
static hts_boolean recv_exact(T_SOC soc, hts_buf buf, time_t deadline) {
  size_t got = 0;

  while (got < buf.size) {
    const int n = recv_until(soc, hts_buf_skip(buf, got), deadline);

    if (n <= 0)
      return HTS_FALSE;
    got += (size_t) n;
  }
  return HTS_TRUE;
}

/* Directives a mirror cannot follow: ProxyTrack serves no https. */
static hts_boolean policy_directive_dropped(hts_span directive) {
  static const char *const dropped[] = {
      HTS_SPAN_WORDS("upgrade-insecure-requests", "block-all-mixed-content")};
  hts_span name = directive;

  name.len = hts_span_find_any(name, " \t");
  return hts_span_index_ci(name, dropped) >= 0;
}

/* Append policy to out without the directives a mirror cannot follow. */
static void proxytrack_cat_policy(String *out, hts_span policy) {
  hts_span policies = policy, one;
  const char *policySep = "";

  while (hts_span_next_in(&policies, ',', &one)) {
    hts_span directive;
    const char *sep = policySep;

    while (hts_span_next_in(&one, ';', &directive)) {
      const hts_span d = hts_span_trim(directive, " \t", " \t");

      if (!hts_span_empty(d) && !policy_directive_dropped(d)) {
        StringCat(*out, sep);
        StringCatSpan(out, d);
        sep = "; ";
        policySep = ", ";
      }
    }
  }
}

/* Append the confining lines among a cached entry's other headers, so a copy
   is served as confined as the site served it. */
static void proxytrack_cat_confines(String *out, const char *cached) {
  hts_span rest = hts_span_of(cached != NULL ? cached : "");
  hts_header_field f;

  while (hts_header_next(&rest, &f)) {
    const hts_cache_confine *const c = hts_cache_confine_find(f.name, HTS_TRUE);
    String line = STRING_EMPTY;
    hts_span value;

    if (c == NULL || hts_span_empty(f.value)) {
      continue;
    }
    /* a forged cache must not end the line */
    value = hts_span_has_control(f.value, "\t") ? hts_span_of(c->stand_in)
                                                : f.value;
    if (strcmp(c->reply, "Content-Security-Policy") == 0) {
      proxytrack_cat_policy(&line, value);
    } else {
      StringCatSpan(&line, value);
    }
    if (StringNotEmpty(line)) {
      StringCatPrintf(*out, "%s: %s\r\n", c->reply, StringBuff(line));
    }
    StringFree(line);
  }
}

static void proxytrack_process_HTTP(PT_Indexes indexes, T_SOC soc_c) {
  const int timeout = 30; /* seconds a request may take */
  time_t deadline = 0;
  hts_boolean cut;
  int got;
  int buffer_size = 32768;
  char *buffer = (char *) malloct(buffer_size);
  const size_t line1Size = 1024;
  char *line1 = (char *) malloct(line1Size);
  const size_t lineSize = 8192;
  char *line = (char *) malloct(lineSize);
  int length = 0;
  int keepAlive = 1;

  String url = STRING_EMPTY;
  String urlRedirect = STRING_EMPTY;
  String headers = STRING_EMPTY;
  String output = STRING_EMPTY;
  String host = STRING_EMPTY;
  String localhost = STRING_EMPTY;

  String davHeaders = STRING_EMPTY;
  String davRequest = STRING_EMPTY;

  StringRoom(localhost, 256);
  if (gethostname(StringBuffRW(localhost), (int) StringCapacity(localhost) - 1)
      == 0) {
    StringLength(localhost) = (int) strlen(StringBuff(localhost));
  } else {
    StringCopy(localhost, "localhost");
  }

#ifdef _DEBUG
  Sleep(1000);
#endif

  if (buffer == NULL || line == NULL || line1 == NULL) {
    proxytrack_print_log(CRITICAL, "proxytrack_process_HTTP:memory exhausted");
    freet(buffer);
    freet(line1);
    freet(line);
    StringFree(localhost);
    hts_closesocket(soc_c);
    return;
  }

  do {
    const char *msgError = NULL;
    int msgCode = 0;
    PT_Element element = NULL;
    char *command;
    char *proto;
    char *surl;
    int headRequest = 0;
    int listRequest = 0;

    int davDepth = 0;
    hts_boolean closeAsked = HTS_FALSE;

    /* Clear context */
    length = 0;
    deadline = time(NULL) + timeout;
    line[0] = line1[0] = '\0';
    buffer[0] = '\0';
    command = line1;
    StringClear(url);
    StringClear(urlRedirect);
    StringClear(headers);
    StringClear(output);
    StringClear(host);
    StringClear(davHeaders);
    StringClear(davRequest);

    /* line1: "GET http://www.example.com/ HTTP/1.0" */
    /* A request line too long for line1 is served clipped. */
    if (hts_shared_linputsoc(soc_c, hts_buf_at(line1, line1Size - 2), deadline,
                             &cut) > 0 &&
        (surl = strchr(line1, ' ')) && !(*surl = '\0') && ++surl &&
        (proto = strchr(surl, ' ')) && !(*proto = '\0') && ++proto) {
      /* Set first, so Connection: and the errors below can clear it. */
      keepAlive = hts_strcasecmp(proto, "http/1.1") == 0;
      /* Flush headers */
      while ((got = hts_shared_linputsoc(soc_c, hts_buf_at(line, lineSize - 2),
                                         deadline, &cut)) > 0) {
        const char *a = line;

        if (cut) {
          /* A clipped header is not the one the client sent. */
        } else if (hts_skip_prefix_ci(&a, "Content-length:")) {
          LLint value;

          if (hts_scan_llint(&a, 0, INT_MAX, &value) == HTS_SCAN_OK) {
            length = (int) value;
          } else {
            msgCode = 500;
            msgError = "Bad HTTP Content-Length Field";
            keepAlive = 0;
            length = 0;
          }
        } else if (hts_strcasecmp(line, "Connection: close") == 0) {
          keepAlive = 0;
          closeAsked = HTS_TRUE;
        } else if (hts_strcasecmp(line, "Connection: keep-alive") == 0) {
          /* an earlier error or close stays final */
          keepAlive = msgCode == 0 && !closeAsked;
        } else if (hts_skip_prefix_ci(&a, "Host:")) {
          if (*a == ' ')
            a++;
          StringCopy(host, a);
        } else if (hts_skip_prefix_ci(&a, "Depth: ")) {
          LLint value;

          /* past 1 is refused below, so clamp rather than let it wrap */
          davDepth = hts_scan_llint(&a, 0, INT64_MAX, &value) == HTS_SCAN_OK
                         ? (int) (value < 2 ? value : 2)
                         : 0;
        }
      }
      /* Never parse the rest of a cut request as the next one. */
      if (got < 0)
        break;

      /* Flush body */
      if (length > 0) {
        if (length < 32768) {
          StringRoom(davRequest, length + 1);
          if (recv_exact(soc_c, hts_buf_at(StringBuffRW(davRequest), length),
                         deadline)) {
            StringBuffRW(davRequest)[length] = 0;
          } else {
            msgCode = 500;
            msgError = "Posted Data Read Error";
            keepAlive = 0;
          }
        } else {
          msgCode = 500;
          msgError = "Posted Data Too Large";
          keepAlive = 0;
        }
      }

      /* Switch protocol ID */
      if (hts_strcasecmp(command, "post") == 0) {
        msgCode = 404;
        msgError = "Proxy Error (POST Request Forbidden)";
      } else if (hts_strcasecmp(command, "get") == 0) {
        headRequest = 0;
      } else if (hts_strcasecmp(command, "head") == 0) {
        headRequest = 1;
      } else if (hts_strcasecmp(command, "options") == 0) {
        const char *options = "GET, HEAD, OPTIONS, POST, PROPFIND, TRACE" ", MKCOL, DELETE, PUT";       /* Not supported */

        msgCode = HTTP_OK;
        StringSprintf(headers,
                      "HTTP/1.1 %d %s\r\n"
                      "DAV: 1, 2\r\n"
                      "MS-Author-Via: DAV\r\n"
                      "Cache-Control: private\r\n"
                      "Allow: %s\r\n",
                      msgCode, GetHttpMessage(msgCode), options);
      } else if (hts_strcasecmp(command, "propfind") == 0) {
        if (davDepth > 1) {
          msgCode = 403;
          msgError = "DAV Depth Limit Forbidden";
        } else {
          listRequest = 2;      /* propfind */
        }
      } else if (hts_strcasecmp(command, "mkcol") == 0 ||
                 hts_strcasecmp(command, "delete") == 0 ||
                 hts_strcasecmp(command, "put") == 0 ||
                 hts_strcasecmp(command, "proppatch") == 0 ||
                 hts_strcasecmp(command, "lock") == 0 ||
                 hts_strcasecmp(command, "unlock") == 0 ||
                 hts_strcasecmp(command, "copy") == 0 ||
                 hts_strcasecmp(command, "trace") == 0) {
        msgCode = 403;
        msgError = "Method Forbidden";
      } else {
        msgCode = 501;
        msgError = "Proxy Error (Unsupported or Unknown HTTP Command Request)";
        keepAlive = 0;
      }
      if (hts_strcasecmp(proto, "http/1.0") == 0) {
        keepAlive = 0;
      } else if (hts_strcasecmp(proto, "http/1.1") != 0) {
        msgCode = 505;
        msgError = "Proxy Error (Unknown HTTP Version)";
        keepAlive = 0;
      }

      /* Post-process request */
      if (hts_shared_link_has_authority(surl)) {
        if (hts_strncasecmp(surl, "http://proxytrack/",
                            sizeof("http://proxytrack/") - 1) == 0) {
        }
        StringCopy(url, surl);
      } else {
        /* PT_ReadIndex() strips the scheme off this archive lookup key. */
        if (StringLength(host) > 0) {
          /* Direct hit */
          if (listRequest != 2 &&
              hts_strncasecmp(StringBuff(host), StringBuff(localhost),
                              StringLength(localhost)) == 0 &&
              (StringBuff(host)[StringLength(localhost)] == '\0' ||
               StringBuff(host)[StringLength(localhost)] == ':') &&
              surl[0] == '/') {
            const char *toHit = surl + 1;

            if (strncmp(toHit, "webdav/", 7) == 0) {
              toHit += 7;
            }
            /* Direct hit */
            StringCopy(url, "");
            if (!hts_shared_link_has_authority(toHit))
              StringCat(url, "http://");
            StringCat(url, toHit);
          } else if (hts_strncasecmp(surl, "/proxytrack/",
                                     sizeof("/proxytrack/") - 1) == 0) {
            const char *toHit = surl + sizeof("/proxytrack/") - 1;

            /* Direct hit */
            StringCopy(url, "");
            if (!hts_shared_link_has_authority(toHit))
              StringCat(url, "http://");
            StringCat(url, toHit);
          } else {
            /* Transparent proxy */
            StringCopy(url, "http://");
            StringCat(url, StringBuff(host));
            StringCat(url, surl);
          }
        } else {
          msgCode = 500;
          msgError =
            "Transparent Proxy Error ('Host' HTTP Request Header Field Missing)";
          keepAlive = 0;
        }
      }

      /* Response */
      if (msgCode == 0) {
        if (listRequest == 1) {
          element = proxytrack_process_HTTP_List(indexes, StringBuff(url));
        } else if (listRequest == 2) {
          if ((element =
               proxytrack_process_DAV_Request(indexes, StringBuff(url),
                                              davDepth)) != NULL) {
            msgCode = element->statuscode;
            StringSprintf(davHeaders, "DAV: 1, 2\r\n"
                                      "MS-Author-Via: DAV\r\n"
                                      "Cache-Control: private\r\n");
          }
        } else {
          element = PT_ReadIndex(indexes, StringBuff(url), FETCH_BODY);
        }
        if (element == NULL && listRequest == 2 && StringLength(url) > 0 &&
            StringBuff(url)[StringLength(url) - 1] == '/') {
          element = PT_Index_HTML_BuildRootInfo(indexes);
          if (element != NULL) {
            element->statuscode = 404;  /* HTML page, but in error */
          }
        }
        /* a refused record carries -1, which is no HTTP status */
        if (element != NULL && element->statuscode == STATUSCODE_INVALID)
          element->statuscode = 502;
        /* only a final three-digit status is a reply */
        if (element != NULL &&
            (element->statuscode < 200 || element->statuscode > 599))
          element->statuscode = 502;
        if (element != NULL) {
          /* lifted out of the format: a directive inside a macro argument list
             is undefined, and MSVC rejects it */
          const char *const davPart = StringBuff(davHeaders);
          /* send no type, nor charset, where the server sent none */
          const hts_boolean typed = hts_mime_declared(element->contenttype);
          const hts_boolean charset = typed && element->charset[0] != '\0';

          strip_controls(element->msg);
          strip_controls(element->contenttype);
          strip_controls(element->charset);
          strip_controls(element->lastmodified);
          strip_controls(element->etag);
          if (element->location != NULL)
            strip_controls(element->location);
          msgCode = element->statuscode;
          StringSprintf(
              headers,
              "HTTP/1.1 %d %s\r\n"
              "%s"
              "%s%s%s%s%s%s"
              "%s%s%s"
              "%s%s%s"
              "%s%s%s",
              /* */
              msgCode, element->msg, davPart,
              /* Content-type: foo; [ charset=bar ] */
              (typed ? "Content-Type: " : ""),
              (typed ? element->contenttype : ""),
              (charset ? "; charset=\"" : ""),
              (charset ? element->charset : ""), (charset ? "\"" : ""),
              (typed ? "\r\n" : ""),
              /* location */
              ((element->location != NULL && element->location[0])
                   ? "Location: "
                   : ""),
              ((element->location != NULL && element->location[0])
                   ? element->location
                   : ""),
              ((element->location != NULL && element->location[0]) ? "\r\n"
                                                                   : ""),
              /* last-modified */
              ((element->lastmodified[0]) ? "Last-Modified: " : ""),
              ((element->lastmodified[0]) ? element->lastmodified : ""),
              ((element->lastmodified[0]) ? "\r\n" : ""),
              /* etag */
              ((element->etag[0]) ? "ETag: " : ""),
              ((element->etag[0]) ? element->etag : ""),
              ((element->etag[0]) ? "\r\n" : ""));
          proxytrack_cat_confines(&headers, element->headers);
        } else {
          /* No query string, no ending / : check the the <url>/ page */
          if (StringLength(url) > 0
              && StringBuff(url)[StringLength(url) - 1] != '/'
              && strchr(StringBuff(url), '?') == NULL) {
            StringCopy(urlRedirect, StringBuff(url));
            StringCat(urlRedirect, "/");
            if (PT_LookupIndex(indexes, StringBuff(urlRedirect))) {
              msgCode = 301;    /* Moved Permanently */
              StringSprintf(headers,
                            "HTTP/1.1 %d %s\r\n"
                            "Content-Type: text/html\r\n"
                            "Location: %s\r\n",
                            /* */
                            msgCode, GetHttpMessage(msgCode),
                            StringBuff(urlRedirect));
              /* */
              StringSprintf(
                  output,
                  "<html"
                  ">" PROXYTRACK_COMMENT_HEADER DISABLE_IE_FRIENDLY_HTTP_ERROR_MESSAGES
                  "<head>"
                  "<title>ProxyTrack - Page has moved</title>"
                  "</head>\r\n"
                  "<body>"
                  "<h3>The correct location is:</h3><br />"
                  "<b><a href=\"%s\">%s</a></b><br />"
                  "<br />"
                  "<br />\r\n"
                  "<i>Generated by ProxyTrack " PROXYTRACK_VERSION
                  ", (C) Xavier Roche and other contributors</i>"
                  "\r\n"
                  "</body>"
                  "</header>",
                  StringBuff(urlRedirect), StringBuff(urlRedirect));
            }
          }
          if (msgCode == 0) {
            msgCode = 404;
            msgError = "Not Found in this cache";
          }
        }
      }
    } else {
      msgCode = 500;
      msgError = "Server Error";
      keepAlive = 0;
    }
    if (StringLength(headers) == 0) {
      if (msgCode == 0) {
        msgCode = 500;
        msgError = "Internal Proxy Error";
      } else if (msgError == NULL) {
        msgError = GetHttpMessage(msgCode);
      }
      StringSprintf(headers,
                    "HTTP/1.1 %d %s\r\n"
                    "Content-type: text/html\r\n",
                    msgCode, msgError);
      StringSprintf(
          output,
          "<html"
          ">" PROXYTRACK_COMMENT_HEADER DISABLE_IE_FRIENDLY_HTTP_ERROR_MESSAGES
          "<head>"
          "<title>ProxyTrack - HTTP Proxy Error %d</title>"
          "</head>\r\n"
          "<body>"
          "<h3>A proxy error has occurred while processing the "
          "request.</h3><br />"
          "<b>Error HTTP %d: <i>%s</i></b><br />"
          "<br />"
          "<br />\r\n"
          "<i>Generated by ProxyTrack " PROXYTRACK_VERSION
          ", (C) Xavier Roche and other contributors</i>"
          "\r\n"
          "</body>"
          "</html>",
          msgCode, msgCode, msgError);
    }
    /* a stored body after such a status would be read as the next reply */
    const hts_boolean sendBody = !headRequest && !status_forbids_body(msgCode);
    /* RFC 9110: no length on a 204, and a 304's would describe the page */
    if (msgCode != HTTP_NO_CONTENT && msgCode != HTTP_NOT_MODIFIED) {
      char tmp[20 + 1];         /* 2^64 = 18446744073709551616 */
      size_t dataSize = 0;

      if (sendBody) {
        dataSize = StringLength(output);
        if (dataSize == 0) {
          dataSize = element_body_size(element);
        }
      }
      hts_buf_printf_clip(HTS_BUF(tmp), "%d", (int) dataSize);
      StringCat(headers, "Content-length: ");
      StringCat(headers, tmp);
      StringCat(headers, "\r\n");
    }
    if (keepAlive) {
      StringCat(headers,
                "Connection: Keep-Alive\r\n"
                "Proxy-Connection: Keep-Alive\r\n");
    } else {
      StringCat(headers, "Connection: Close\r\n" "Proxy-Connection: Close\r\n");
    }
    if (msgCode != 500)
      StringCat(headers, "X-Cache: HIT from ");
    else
      StringCat(headers, "X-Cache: MISS from ");
    StringCat(headers, StringBuff(localhost));
    StringCat(headers, "\r\n");

    /* Logging */
    {
      const char *contentType = "text/html";
      size_t size = StringLength(output) ? StringLength(output)
                                         : element_body_size(element);
      /* */
      String ip = STRING_EMPTY;
      SOCaddr serverClient;
      SOClen lenServerClient = SOCaddr_capacity(serverClient);

      memset(&serverClient, 0, sizeof(serverClient));
      if (getsockname
          (soc_c, &SOCaddr_sockaddr(serverClient), &lenServerClient) == 0) {
        ip = getip(&serverClient);
      } else {
        StringCopy(ip, "unknown");
      }
      if (element != NULL && element->contenttype[0] != '\0') {
        contentType = element->contenttype;
      }
      proxytrack_print_log(LOG, "HTTP %s %d %d %s %s %s", StringBuff(ip),
                           msgCode, (int) size, command, StringBuff(url),
                           contentType);
      StringFree(ip);
    }

    /* Send reply */
    StringCat(headers,
              "Server: ProxyTrack " PROXYTRACK_VERSION " (HTTrack "
              HTTRACK_VERSIONID ")\r\n");
    StringCat(headers, "\r\n"); /* Headers separator */
    if ((size_t) send(soc_c, StringBuff(headers), (int) StringLength(headers),
                      0) != StringLength(headers) ||
        (sendBody && StringLength(output) > 0 &&
         (size_t) send(soc_c, StringBuff(output), (int) StringLength(output),
                       0) != StringLength(output)) ||
        (sendBody && StringLength(output) == 0 && element != NULL &&
         element->adr != NULL &&
         (size_t) send(soc_c, element->adr, (int) element->size, 0) !=
             element->size)) {
      keepAlive = 0;            /* Error, abort connection */
    }
    PT_Element_Delete(&element);

    /* Shutdown (FIN) and wait until confirmed */
    if (!keepAlive) {
      char c[1];

#ifdef _WIN32
      shutdown(soc_c, SD_SEND);
#else
      shutdown(soc_c, 1);
#endif
      deadline = time(NULL) + timeout;
      while (recv_until(soc_c, HTS_BUF(c), deadline) > 0)
        ;
    }
  } while(keepAlive);

  hts_closesocket(soc_c);

  StringFree(url);
  StringFree(urlRedirect);
  StringFree(headers);
  StringFree(output);
  StringFree(host);
  StringFree(localhost);
  StringFree(davHeaders);
  StringFree(davRequest);

  if (buffer)
    freet(buffer);
  if (line)
    freet(line);
  if (line1)
    freet(line1);
}

/* Generic threaded function start */

#ifdef _WIN32

static int startThread(void (*funct) (void *), void *param) {
  if (param != NULL) {
    if (_beginthread(funct, 0, param) == -1) {
      freet(param);
      return 0;
    }
    return 1;
  } else {
    return 0;
  }
}

#else

/* Generic threaded function start */
static int startThread(void* (*funct) (void *), void *param) {
  if (param != NULL) {
    pthread_t handle = 0;
    int retcode = pthread_create(&handle, NULL, funct, param);
    if (retcode != 0) {         /* error */
      freet(param);
      return 0;
    } else {
      /* detach the thread from the main process so that is can be independent */
      pthread_detach(handle);
      return 1;
    }
  } else {
    return 0;
  }
}

#endif

/* Generic socket/index structure */
typedef struct proxytrack_process_th_p {
  T_SOC soc_c;
  PT_Indexes indexes;
  void (*process) (PT_Indexes indexes, T_SOC soc_c);
} proxytrack_process_th_p;

#ifdef _WIN32
typedef void proxytrack_process_th_return_t;
#define PROXYTRACK_PROCESS_TH_RETURN return
#else
typedef void* proxytrack_process_th_return_t;
#define PROXYTRACK_PROCESS_TH_RETURN return NULL
#endif

/* Generic socket/index function stub */
static proxytrack_process_th_return_t proxytrack_process_th(void *param_) {
  proxytrack_process_th_p *param = (proxytrack_process_th_p *) param_;
  T_SOC soc_c = param->soc_c;
  PT_Indexes indexes = param->indexes;
  void (*process) (PT_Indexes indexes, T_SOC soc_c) = param->process;

  freet(param);
  process(indexes, soc_c);
  PROXYTRACK_PROCESS_TH_RETURN;
}

/* Process generic socket/index operation */
static int
proxytrack_process_generic(void (*process) (PT_Indexes indexes, T_SOC soc_c),
                           PT_Indexes indexes, T_SOC soc_c) {
  proxytrack_process_th_p *param = calloct(sizeof(proxytrack_process_th_p), 1);

  if (param != NULL) {
    param->soc_c = soc_c;
    param->indexes = indexes;
    param->process = process;
    return startThread(proxytrack_process_th, param);
  } else {
    proxytrack_print_log(CRITICAL,
                         "proxytrack_process_generic:Memory exhausted");
    return 0;
  }
  return 0;
}

/* Past this many client threads, a new client gets 503. */
#define PROXYTRACK_MAX_CLIENTS 256
static volatile int proxytrack_clients = 0;

static void proxytrack_process_HTTP_counted(PT_Indexes indexes, T_SOC soc_c) {
  proxytrack_process_HTTP(indexes, soc_c);
  hts_add_int(&proxytrack_clients, -1);
}

/* Process HTTP proxy requests */
static int proxytrack_process_HTTP_threaded(PT_Indexes indexes, T_SOC soc) {
  return proxytrack_process_generic(proxytrack_process_HTTP_counted, indexes,
                                    soc);
}

/* HTTP Server */
static int proxytrack_start_HTTP(PT_Indexes indexes, T_SOC soc) {
  while(soc != INVALID_SOCKET) {
    T_SOC soc_c;

    if ((soc_c = (T_SOC) accept(soc, NULL, NULL)) != INVALID_SOCKET) {
      if (hts_add_int(&proxytrack_clients, 1) > PROXYTRACK_MAX_CLIENTS) {
        static const char busy[] =
            "HTTP/1.1 503 Too Many Connections\r\nContent-Length: 0\r\n"
            "Connection: close\r\n\r\n";

        (void) send(soc_c, busy, (int) sizeof(busy) - 1, 0);
        hts_add_int(&proxytrack_clients, -1);
        hts_closesocket(soc_c);
      } else if (!proxytrack_process_HTTP_threaded(indexes, soc_c)) {
        proxytrack_print_log(CRITICAL,
                             "proxytrack_start_HTTP::Can not fork a thread");
        hts_add_int(&proxytrack_clients, -1);
        hts_closesocket(soc_c);
      }
    }
  }
  if (soc != INVALID_SOCKET) {
    hts_closesocket(soc);
  }
  return 1;
}

/* Network order is big endian */
#define READ_NET16(buffer) ( ( ((unsigned char*)buffer)[0] << 8 ) + ((unsigned char*)buffer)[1] )
#define READ_NET32(buffer) ( ( READ_NET16(buffer) << 16 ) + READ_NET16(((unsigned char*)buffer) + 2) )
#define WRITE_NET8(buffer, value) do { \
	((unsigned char*)buffer)[0] = (unsigned char)(value); \
} while(0)
#define WRITE_NET16(buffer, value) do { \
	((unsigned char*)buffer)[0] = (((unsigned short)(value)) >> 8) & 0xff; \
	((unsigned char*)buffer)[1] = ((unsigned short)(value)) & 0xff; \
} while(0)
#define WRITE_NET32(buffer, value) do { \
	WRITE_NET16(buffer, ( ((unsigned int)(value)) >> 16 ) & 0xffff); \
	WRITE_NET16(((unsigned char*)buffer) + 2, ( ((unsigned int)(value)) ) & 0xffff); \
} while(0)

static int ICP_reply(struct sockaddr *clientAddr, int clientAddrLen, T_SOC soc,
                     /* */
                     unsigned char Opcode, unsigned char Version,
                     unsigned short Message_Length, unsigned int Request_Number,
                     unsigned int Options, unsigned int Option_Data,
                     unsigned int Sender_Host_Address, unsigned char *Message) {
  int ret = 0;
  unsigned long int BufferSize;
  unsigned char *buffer;

  /* Count the NUL. RFC2186's 16 KB cap fits Message_Length (unsigned short) */
  if (Message_Length == 0 && Message != NULL)
    Message_Length = (unsigned short) (strlen((char *) Message) + 1);
  BufferSize = 20 + Message_Length;
  buffer = malloct(BufferSize);
  if (buffer != NULL) {
    WRITE_NET8(&buffer[0], Opcode);
    WRITE_NET8(&buffer[1], Version);
    WRITE_NET16(&buffer[2], Message_Length);
    WRITE_NET32(&buffer[4], Request_Number);
    WRITE_NET32(&buffer[8], Options);
    WRITE_NET32(&buffer[12], Option_Data);
    WRITE_NET32(&buffer[16], Sender_Host_Address);
    if (Message != NULL && Message_Length > 0) {
      memcpy(buffer + 20, Message, Message_Length);
    }
    if ((unsigned long int) sendto(soc, buffer, BufferSize, 0, clientAddr,
                                   clientAddrLen) == BufferSize) {
      ret = 1;
    }
    freet(buffer);
  }
  return ret;
}

/* ICP Server */
static int proxytrack_start_ICP(PT_Indexes indexes, T_SOC soc) {
  /* "ICP messages MUST not exceed 16,384 octets in length." (RFC2186) */
  int bufferSize = 16384;
  unsigned char *buffer = (unsigned char *) malloct(bufferSize + 1);

  if (buffer == NULL) {
    proxytrack_print_log(CRITICAL, "proxytrack_start_ICP:memory exhausted");
    hts_closesocket(soc);
    return -1;
  }
  while(soc != INVALID_SOCKET) {
    SOCaddr clientAddr;
    SOClen clientAddrLen = SOCaddr_capacity(clientAddr);
    int n;

    memset(&clientAddr, 0, sizeof(clientAddr));
    n = (int) recvfrom(soc, (char *) buffer, bufferSize, 0,
                       &SOCaddr_sockaddr(clientAddr), &clientAddrLen);
    if (n != -1) {
      const char *LogRequest = "ERROR";
      const char *LogReply = "ERROR";
      unsigned char *UrlRequest = NULL;

      if (n >= 20) {
        enum {
          ICP_OP_MIN = 0,
          ICP_OP_INVALID = 0,
          ICP_OP_QUERY = 1,
          ICP_OP_HIT = 2,
          ICP_OP_MISS = 3,
          ICP_OP_ERR = 4,
          ICP_OP_SECHO = 10,
          ICP_OP_DECHO = 11,
          ICP_OP_MISS_NOFETCH = 21,
          ICP_OP_DENIED = 22,
          ICP_OP_HIT_OBJ = 23,
          ICP_OP_MAX = ICP_OP_HIT_OBJ
        };
        unsigned char Opcode = buffer[0];
        unsigned char Version = buffer[1];
        unsigned short Message_Length = READ_NET16(&buffer[2]);
        unsigned int Request_Number = READ_NET32(&buffer[4]); /* Session ID */
        unsigned char *Payload = &buffer[20];
        /* Opcodes a cache receives in return, from a peer or an echo port */
        const hts_boolean isReply =
            Opcode == ICP_OP_HIT || Opcode == ICP_OP_MISS ||
            Opcode == ICP_OP_ERR || Opcode == ICP_OP_SECHO ||
            Opcode == ICP_OP_DECHO || Opcode == ICP_OP_MISS_NOFETCH ||
            Opcode == ICP_OP_DENIED || Opcode == ICP_OP_HIT_OBJ;

        /* Clear past the datagram, or strlen() reads the previous one */
        memset(&buffer[n], 0, (size_t) (bufferSize + 1 - n));
        if (isReply) {
          /* never answered (RFC 2186), or two caches could loop */
          LogRequest = "REPLY";
          LogReply = "IGNORED";
        } else if (Message_Length <= bufferSize - 20) {
          if (Opcode >= ICP_OP_MIN && Opcode <= ICP_OP_MAX) {
            if (Version == 2) {
              switch (Opcode) {
              case ICP_OP_QUERY:
                {
                  unsigned int UrlRequestSize;

                  UrlRequest = &Payload[4];
                  UrlRequestSize = (unsigned int) strlen((char *) UrlRequest);
                  LogRequest = "ICP_OP_QUERY";
                  if (indexes == NULL) {
                    ICP_reply(&SOCaddr_sockaddr(clientAddr), clientAddrLen, soc, ICP_OP_DENIED,
                              Version, 0, Request_Number, 0, 0, 0, UrlRequest);
                    LogReply = "ICP_OP_DENIED";
                  } else if (PT_LookupIndex(indexes, (char*) UrlRequest)) {
                    ICP_reply(&SOCaddr_sockaddr(clientAddr), clientAddrLen, soc, ICP_OP_HIT,
                              Version, 0, Request_Number, 0, 0, 0, UrlRequest);
                    LogReply = "ICP_OP_HIT";
                  } else {
                    if (UrlRequestSize > 0
                        && UrlRequest[UrlRequestSize - 1] != '/'
                        && strchr((char*) UrlRequest, '?') == NULL) {
                      char *UrlRedirect = malloct(UrlRequestSize + 1 + 1);

                      if (UrlRedirect != NULL) {
                        hts_buf_printf_clip(
                            hts_buf_at(UrlRedirect, UrlRequestSize + 2), "%s/",
                            UrlRequest);
                        if (PT_LookupIndex(indexes, UrlRedirect)) {     /* We'll generate a redirect */
                          ICP_reply(&SOCaddr_sockaddr(clientAddr), clientAddrLen, soc, ICP_OP_HIT,
                                    Version, 0, Request_Number, 0, 0, 0,
                                    UrlRequest);
                          LogReply = "ICP_OP_HIT";
                          freet(UrlRedirect);
                          break;
                        }
                        freet(UrlRedirect);
                      }
                    }
                    /* We won't retrive the cache MISS online, no way! */
                    ICP_reply(&SOCaddr_sockaddr(clientAddr), clientAddrLen, soc,
                              ICP_OP_MISS_NOFETCH, Version, 0, Request_Number,
                              0, 0, 0, UrlRequest);
                    LogReply = "ICP_OP_MISS_NOFETCH";
                  }
              } break;
              default:
                LogRequest = "NOTIMPLEMENTED";
                LogReply = "ICP_OP_ERR";
                ICP_reply(&SOCaddr_sockaddr(clientAddr), clientAddrLen, soc, ICP_OP_ERR, Version,
                          0, Request_Number, 0, 0, 0, NULL);
                break;
              }
            } else {
              ICP_reply(&SOCaddr_sockaddr(clientAddr), clientAddrLen, soc, ICP_OP_ERR, 2, 0,
                        Request_Number, 0, 0, 0, NULL);
            }
          }                     /* Ignored (RFC2186) */
        } else {
          ICP_reply(&SOCaddr_sockaddr(clientAddr), clientAddrLen, soc, ICP_OP_ERR, Version, 0,
                    Request_Number, 0, 0, 0, NULL);
        }
      }

      /* Logging */
      {
        String ip = STRING_EMPTY;
        SOCaddr serverClient;
        int lenServerClient = (int) sizeof(serverClient);

        SOCaddr_copyaddr(serverClient, lenServerClient, &clientAddr,
                         clientAddrLen);
        if (lenServerClient > 0) {
          ip = getip(&clientAddr);
        } else {
          StringCopy(ip, "unknown");
        }
        proxytrack_print_log(LOG, "ICP %s %s/%s %s", StringBuff(ip), LogRequest,
                             LogReply, (UrlRequest ? (char*) UrlRequest : "-"));
        StringFree(ip);
      }

    }
  }
  if (soc != INVALID_SOCKET) {
    hts_closesocket(soc);
  }
  freet(buffer);
  return 1;
}

static void proxytrack_start_ICP_th(PT_Indexes indexes, T_SOC soc) {
  (void) proxytrack_start_ICP(indexes, soc);
}

static int proxytrack_start(PT_Indexes indexes, T_SOC soc, T_SOC socICP) {
  int ret = 1;

  if (proxytrack_process_generic(proxytrack_start_ICP_th, indexes, socICP)) {
    if (!proxytrack_start_HTTP(indexes, soc)) {
      ret = 0;
    }
  } else {
    ret = 0;
  }
  return ret;
}
