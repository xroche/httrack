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
/* File: URL catch .h                                           */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

// Fichier intercepteur d'URL .h

#ifndef HTS_CATCHURL_DEFH
#define HTS_CATCHURL_DEFH

#include "htsbasenet.h"
#include "htsbuf.h"

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE

// Capacity contract for the catch_url() 'data' buffer (32 Kb).
#define CATCH_URL_DATA_SIZE 32768

/* Longest request header line kept, above Apache's 8190 and under nginx's 8k.
   It stays a quarter of the block above, which bounds the header loop. */
#define CATCH_URL_LINE_MAX 8191
#define CATCH_URL_LINE_SIZE (CATCH_URL_LINE_MAX + 1)

#define CATCH_URL_STR_(x) #x
#define CATCH_URL_STR(x) CATCH_URL_STR_(x)

/* Longest request method kept; catch_url() documents its 32-byte buffer. */
#define CATCH_URL_METHOD_MAX 31
#define CATCH_URL_METHOD_SIZE (CATCH_URL_METHOD_MAX + 1)

/* Why a capture stopped. The browser resends the same request on retry, so the
   user needs to know which of these happened. */
typedef enum {
  CATCH_URL_OK = 0,
  CATCH_URL_ERR_REQUEST, /* no request line, or one too long or malformed */
  CATCH_URL_ERR_URL,     /* the request line named no absolute URL */
  CATCH_URL_ERR_HEADER,  /* one header line did not fit CATCH_URL_LINE_SIZE */
  CATCH_URL_ERR_BLOCK,   /* the headers did not fit CATCH_URL_DATA_SIZE */
  CATCH_URL_ERR_ACCEPT,  /* accept() failed with a lasting error */
  CATCH_URL_ERR_RECV,    /* the browser stalled or failed mid-request */
  CATCH_URL_ERR_TUNNEL   /* the browser asked for an https tunnel (CONNECT) */
} catch_url_status;

/* A capture gives up on a browser silent for this many seconds. */
#define CATCH_URL_TIMEOUT 30

/* Like catch_url(), but returns why the capture failed. A method or URL too
   long for its buffer is refused. url is always NUL-terminated. It is empty on
   CATCH_URL_ERR_ACCEPT, and otherwise holds the browser's "ip:port" until the
   request line parses into it. On CATCH_URL_OK, data holds the request line,
   the headers and any POST body. data is emptied on CATCH_URL_ERR_HEADER,
   CATCH_URL_ERR_BLOCK and a CATCH_URL_ERR_RECV after the request line, and
   left untouched on the other failures. */
catch_url_status catch_url_capture(T_SOC soc, hts_buf url, hts_buf method,
                                   hts_buf data);

/* Like catch_url_capture(), but gives up after timeout seconds of silence.
   The listener soc stays open. */
catch_url_status catch_url_capture_timeout(T_SOC soc, hts_buf url,
                                           hts_buf method, hts_buf data,
                                           int timeout);

/* Describes a catch_url_capture() status to the user. */
const char *catch_url_strerror(catch_url_status status);

/* The shell a printed command line is meant to be pasted into. */
typedef enum {
  CATCH_URL_SHELL_POSIX,  /* sh, bash, dash, zsh: single quotes */
  CATCH_URL_SHELL_WINDOWS /* cmd.exe and PowerShell: double quotes */
} catch_url_shell;

/* Write into out the quoted "<url>" POSTTOK "file:<dest>" argument, which no
   shell of that kind expands. Bytes outside printable ASCII, and those the
   quoting cannot hold, are percent-encoded. FALSE, with out emptied, unless
   it all fits, or for Windows when url holds a '%'. */
HTS_CHECK_RESULT hts_boolean catch_url_shell_arg(hts_buf out, const char *url,
                                                 const char *dest,
                                                 catch_url_shell shell);

/* Write into out the lines --catchurl prints for a capture: the URL and the
   command line to run, or for Windows, when url holds a '%', the URL and a
   note to quote it by hand. FALSE, with out emptied, unless it all fits. */
HTS_CHECK_RESULT hts_boolean catch_url_command(hts_buf out, const char *url,
                                               const char *dest,
                                               catch_url_shell shell);

#define CATCH_RESPONSE \
  "HTTP/1.0 200 OK\r\n"\
  "Content-type: text/html\r\n"\
  "\r\n"\
  "<!-- Generated by HTTrack Website Copier -->\r\n"\
  "<HTML><HEAD>\r\n"\
  "<TITLE>Link caught!</TITLE>\r\n"\
  "<SCRIPT LANGUAGE=\"Javascript\">\r\n"\
  "<!--\r\n"\
  "function back() {\r\n"\
  "  history.go(-1);\r\n"\
  "}\r\n"\
  "// -->\r\n"\
  "</SCRIPT>\r\n"\
  "</HEAD>\r\n"\
  "<BODY>\r\n"\
  "<H2>Link captured into HTTrack Website Copier, you can now restore your proxy preferences!</H2>\r\n"\
  "<BR><BR>\r\n"\
  "<H3><A HREF=\"javascript:back();\">Clic here to go back</A></H3>\r\n"\
  "</BODY></HTML>"\
  "<!-- Generated by HTTrack Website Copier -->\r\n"\
  "\r\n"\

#endif

#endif
