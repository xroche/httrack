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
/* File: basic FTP protocol manager .h                          */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSFTP_DEFH
#define HTSFTP_DEFH

#include "htsbase.h"
#include "htsbasenet.h"
#include "htsthread.h"
#include "htsbuf.h"

/* Forward definitions */
#ifndef HTS_DEF_FWSTRUCT_lien_back
#define HTS_DEF_FWSTRUCT_lien_back
typedef struct lien_back lien_back;
#endif
#ifndef HTS_DEF_FWSTRUCT_httrackp
#define HTS_DEF_FWSTRUCT_httrackp
typedef struct httrackp httrackp;
#endif

#ifndef HTS_DEF_FWSTRUCT_hts_fetch_end
#define HTS_DEF_FWSTRUCT_hts_fetch_end
typedef struct hts_fetch_end hts_fetch_end;
#endif

/* Download structure */
#ifndef HTS_DEF_FWSTRUCT_FTPDownloadStruct
#define HTS_DEF_FWSTRUCT_FTPDownloadStruct
typedef struct FTPDownloadStruct FTPDownloadStruct;
#endif
struct FTPDownloadStruct {
  lien_back *pBack;
  hts_fetch_end *pEnd; /* Set by the FTP worker. */
  httrackp *pOpt;
  FTPDownloadStruct *pNext; /* live-worker list, owned by htsftp.c */
  /* Did back_launch_ftp() reach its end? launch_ftp() clears it. */
  hts_boolean body_returned;
};

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE
/* Why lien_back.stop_ftp was raised, which the worker reports as its error. */
typedef enum ftp_stop_reason {
  FTP_STOP_USER = 1, /* a cancel, a cutting stop or teardown */
  FTP_STOP_TIME = 2, /* the --max-time cap */
  FTP_STOP_SIZE = 3  /* the --max-size cap */
} ftp_stop_reason;

/* Ask the FTP worker of back to stop for why, unless a reason is already set,
   and return whether this call set it. The only writer of stop_ftp outside
   self-tests. */
hts_boolean ftp_flag_stop(lien_back *back, ftp_stop_reason why);

/* Capacity of every FTP control-line buffer; send_line() adds the CRLF. */
#define FTP_LINE_SIZE 1024

void launch_ftp(FTPDownloadStruct *params);
/* Cancel every live FTP worker and block until each stops touching its backlog
   slot and opt. Call before freeing either. */
void ftp_stop_workers(void);
/* Is a live FTP worker still running for opt? */
hts_boolean ftp_workers_hold(const httrackp *opt);
/* Run a worker's tail on a finished and on a cut-short transfer, asserting what
   the crawl thread reads back. Returns the number of failed checks. */
int ftp_worker_selftests(void);
/* Hand a backlog slot back from a real worker thread and reap it with
   back_wait(), asserting the payload it published, that no worker is left on
   the live list, and that a held list blocks the handoff. Returns the number of
   failed checks. */
int ftp_handoff_selftests(httrackp *opt);

/* Log through the worker's resume checks and assert they took no rotating
   buffer of opt. Returns the number of failed checks. */
int ftp_scratch_selftests(httrackp *opt);

/* Assert hts_wait_stopped() on an ended opt waits for that opt's FTP workers
   only. Returns the number of failed checks. */
int ftp_wait_stopped_selftests(void);

/* Assert a command exchange on the connected pair SOC, PEER fails when BACK is
   stopped, even with its reply in. Returns the number of failed checks. */
int ftp_exchange_selftests(lien_back *back, T_SOC soc, T_SOC peer);

/* Send one command line plus CRLF. A peer that stops reading fails it after
   timeout seconds, --max-time or a stop on the optional back. */
HTS_CHECK_RESULT hts_boolean send_line(lien_back *back, T_SOC soc,
                                       const char *data, int timeout,
                                       const httrackp *opt);

/* What get_ftp_line() read: a reply, or why there is none. */
typedef enum hts_ftp_line_status {
  HTS_FTP_LINE_OK = 0,
  HTS_FTP_LINE_ERROR, /* socket error, the peer closed, or an empty reply */
  HTS_FTP_LINE_TIMEOUT
} hts_ftp_line_status;

/* Read one control-channel reply into line, clipped at 1023 bytes as read and
   again to the line's size. A size-0 line discards
   the reply. On failure line is left empty. Optional back ends the wait on a
   stop, opt clips it to --max-time. */
HTS_CHECK_RESULT hts_ftp_line_status get_ftp_line(lien_back *back, T_SOC soc,
                                                  hts_buf line, int timeout,
                                                  const httrackp *opt);
/* Start of the authority in a URL address: the scheme and its slashes skipped.
   Bracket-aware, unlike a hand-rolled split on the first ':'. */
char *ftp_jump_authority(char *url_adr);
/* Split "host[:port]" (host may be a "[IPv6]" literal) into host and *port.
   Returns HTS_FALSE with host emptied and the reason in err when the host does
   not fit or the port is malformed; an empty ":" keeps the caller's default
   port (#614). */
HTS_CHECK_RESULT hts_boolean ftp_split_hostport(const char *adr, hts_buf host,
                                                int *port, hts_buf err);
/* Split a "user[:pass]" userinfo, without its '@', on its first raw colon and
   percent-decode each field into NUL-terminated user/pass buffers. Returns
   HTS_FALSE and empties both when a decoded field does not fit, as a clipped
   one would name another account, or holds a control byte. Both sizes must be
   nonzero. */
HTS_CHECK_RESULT hts_boolean ftp_split_userpass(hts_span info, hts_buf user,
                                                hts_buf pass);
/* Percent-decode the path of URL file part fil into path, stopping at its
   first '?' as the saved name does. Returns HTS_FALSE with path emptied when
   it does not fit or decodes to a control byte, NUL included. */
HTS_CHECK_RESULT hts_boolean ftp_decode_path(const char *fil, hts_buf path);
/* ftp_split_userpass() into the caller's fixed buffers; a buffer too wide for
   its "USER <user>" line would be clipped again when the command is built. */
#define ftp_split_userpass_buf(info, user, pass)                               \
  (HTS_COMPILE_ASSERT(sizeof(user) + sizeof("USER ") - 1 <= FTP_LINE_SIZE &&   \
                      sizeof(pass) + sizeof("PASS ") - 1 <= FTP_LINE_SIZE),    \
   ftp_split_userpass((info), HTS_BUF(user), HTS_BUF(pass)))
/* Build "<verb> <path>" into line. The path is quoted whenever a bare one
   would give the server a second token; it must already have been screened
   for control bytes. Returns HTS_FALSE and empties line when the command does
   not fit, as a clipped one would name a different file. */
HTS_CHECK_RESULT hts_boolean ftp_command(hts_buf line, const char *verb,
                                         const char *path);
/* ftp_command() into a control line of the one capacity every FTP buffer has;
   anything narrower fails the build rather than refusing a path that fits. */
#define ftp_command_line(line, verb, path)                                     \
  (HTS_COMPILE_ASSERT(sizeof(line) == FTP_LINE_SIZE),                          \
   ftp_command(HTS_BUF(line), (verb), (path)))
/* Parse a PASV reply's "(h1,h2,h3,h4,p1,p2)" into ip as a dotted address and
   *port. Each field must be 1 to 3 digits in 0..255. Returns HTS_FALSE and
   leaves *port alone for any other reply, or a zero port. */
HTS_CHECK_RESULT hts_boolean ftp_parse_pasv(const char *line, hts_buf ip,
                                            int *port);
/* Parse an EPSV reply's "(|||port|)" into *port, which must be 1..65535.
   Returns HTS_FALSE and leaves *port alone for any other reply. */
HTS_CHECK_RESULT hts_boolean ftp_parse_epsv(const char *line, int *port);
/* Parse the byte count after a SIZE reply's first space into *size. A missing,
   signed or too big count returns HTS_FALSE and leaves *size alone. */
hts_boolean ftp_parse_size(const char *line, LLint *size);
/* Parse an MDTM reply "213 YYYYMMDDHHMMSS" (UTC) into *tm_time. Returns
   HTS_FALSE for any other reply or an out-of-range field. */
HTS_CHECK_RESULT hts_boolean ftp_parse_mdtm(const char *line,
                                            struct tm *tm_time);
T_SOC get_datasocket(hts_buf to_send);
char *linejmp(char *line);

/* What a poll of a socket saw, without blocking. */
typedef enum hts_poll_result {
  HTS_POLL_ERROR = -1, /**< select() flagged the socket, or it is unusable */
  HTS_POLL_NONE = 0,   /**< nothing yet */
  HTS_POLL_READY = 1   /**< readable, or for a connect, writable */
} hts_poll_result;

HTS_CHECK_RESULT hts_poll_result check_socket_connect(T_SOC soc);
#endif

#endif
