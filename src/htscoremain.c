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
/* File: opt->c subroutines:                                 */
/*       main routine (first called)                            */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htscoremain.h"

#include "httrack-library.h"
#include "htsglobal.h"
#include "htscore.h"
#include "htsio.h"
#include "htsdefines.h"
#include "htsalias.h"
#include "htscmdline.h"
#include "htslines.h"
#include "htswarc.h"
#include "htschanges.h"
#include "htsrun.h"
#include "htscontrol.h"
#include "htsbauth.h"
#include "htswrap.h"
#include "htsmodules.h"
#include <limits.h>
#include <float.h>
#include <stdint.h>
#include "htszlib.h"
#include "htscharset.h"
#include "htsselftest.h"
#include "htscrashtest.h"
#include "htsmd5.h"
#include "htsthread.h"
#include "htsfetch.h"
#include "htsbundle.h"
#include "htssandbox.h"
#include "htsencoding.h"
#include "htswinprofile.h"

/* hts_self_path() */
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
/* These BSDs name the running binary through sysctl, which needs no /proc.
   OpenBSD has no equivalent and stays on argv[0]. */
#if defined(HAVE_SYS_SYSCTL_H) &&                                              \
    (defined(__FreeBSD__) || defined(__DragonFly__) || defined(__NetBSD__))
#include <sys/types.h>
#include <sys/sysctl.h>
#ifdef KERN_PROC_PATHNAME
#define HTS_SELF_PATH_SYSCTL 1
#endif
#endif
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#ifdef _WIN32
#include <process.h>
#endif
#ifdef _WIN32
#else
#ifndef HTS_DO_NOT_USE_UID
/* setuid */
#include <pwd.h>
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#endif
#endif

/* Set the error hts_errmsg() returns; aborts when msg does not fit. */
static void cmdl_panic(httrackp *opt, const char *msg) {
  strcpybuff(opt->state._hts_errmsg, msg);
}

/* Set hts_errmsg() to say why the mirror that just ended exits with status. */
static void mirror_exit_message(httrackp *opt, int status) {
  switch (status) {
  case HTS_EXIT_MIRROR_ABORTED:
    cmdl_panic(opt, "mirror aborted before completion, see the log file");
    break;
  case HTS_EXIT_WARC_INCOMPLETE:
    cmdl_panic(opt,
               "the WARC archive is incomplete or missing, see the log file");
    break;
  case HTS_EXIT_CAPPED:
    cmdl_panic(opt, "the mirror stopped at its --max-size or --max-time cap");
    break;
  case HTS_EXIT_INTERRUPTED:
    cmdl_panic(opt, "the mirror was stopped before the end");
    break;
  case HTS_EXIT_FAILED:
    cmdl_panic(opt, "nothing was mirrored, so the previous mirror is kept");
    break;
  case HTS_EXIT_OUTPUT_LOST:
    cmdl_panic(opt, "an output file could not be written, see the log file");
    break;
  }
}

/* Append s to the request in opt->state.HTbuff. Aborts on overflow. */
static void ht_print(httrackp *opt, const char *s) {
  strcatbuff(opt->state.HTbuff, s);
}

/* A data directory is one that carries the templates path_bin is read for. */
static int datadir_has_templates(const char *dir) {
  char catbuff[CATBUFF_SIZE];

  return dir != NULL && *dir != '\0' &&
         hts_fpath_join(HTS_BUF(catbuff), dir, "templates/index-header.html") &&
         fexist(catbuff);
}

/* htsbacktrace.c copies the Linux branch: it is program-side and cannot reach
   this hidden symbol, so a fix here belongs there too (#997). */
const char *hts_self_path(hts_buf dst) {
  /* An empty dst holds no terminator, and readlink() would get SIZE_MAX. */
  if (dst.size == 0)
    return NULL;
#if defined(_WIN32)
  const DWORD n = GetModuleFileNameA(NULL, dst.p, (DWORD) dst.size);

  /* Pre-Win8 returns nSize on truncation without terminating: a full buffer
     is a failure, not a path. */
  if (n > 0 && (size_t) n < dst.size)
    return dst.p;
#elif defined(__APPLE__)
  uint32_t n = (uint32_t) dst.size;

  if (_NSGetExecutablePath(dst.p, &n) == 0)
    return dst.p;
#elif defined(HTS_SELF_PATH_SYSCTL)
  /* FreeBSD and DragonFly put the pid last, NetBSD puts it third, and 9 is the
     pathname on DragonFly but KERN_PROC_SV_NAME on FreeBSD (#1506). */
#if defined(__NetBSD__)
  int mib[4] = {CTL_KERN, KERN_PROC_ARGS, -1, KERN_PROC_PATHNAME};
#else
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
#endif
  size_t n = dst.size;

  /* All three report strlen + 1, so 1 is the empty path and dst.p[n - 1] is the
     kernel's own terminator. */
  if (sysctl(mib, 4, dst.p, &n, NULL, 0) == 0 && n > 1 && n <= dst.size &&
      dst.p[n - 1] == '\0')
    return dst.p;
#else
  /* Linux; anywhere else this is simply absent and argv[0] has to do. */
  const ssize_t n = readlink("/proc/self/exe", dst.p, dst.size - 1);

  if (n > 0 && (size_t) n < dst.size - 1) {
    dst.p[n] = '\0';
    return dst.p;
  }
#endif
  /* GetModuleFileNameA() and sysctl() leave a clipped path on failure, so
     empty dst. */
  dst.p[0] = '\0';
  return NULL;
}

/* Grants path, the current folder when empty. HTS_FALSE leaves why in msg. */
static hts_boolean sandbox_grant(hts_sandbox_policy *p, const char *path,
                                 hts_sandbox_access access, hts_buf msg) {
  if (path[0] == '\0')
    path = ".";
  if (hts_sandbox_allow(p, path, access))
    return HTS_TRUE;
  hts_buf_printf_clip(
      msg, "%s is the root, holds the home folder or cannot be opened", path);
  return HTS_FALSE;
}

#ifndef _WIN32
static void sandbox_grant_link(void *arg, const char *path,
                               const struct stat *target) {
  if (target != NULL && S_ISDIR(target->st_mode))
    (void) !hts_sandbox_allow((hts_sandbox_policy *) arg, path,
                              HTS_SANDBOX_WRITE);
}
#endif

/* Grants the folders that symbolic links right inside folder point to, so a
   host folder moved to another disk stays writable. A target that is the
   root or holds the home folder is left out, so saving through it fails. */
static hts_boolean sandbox_grant_links(void *arg, const char *folder,
                                       hts_boolean links) {
#ifndef _WIN32
  if (links)
    hts_folder_links(folder, sandbox_grant_link, arg);
#else
  (void) arg;
  (void) folder;
  (void) links;
#endif
  return HTS_TRUE;
}

/* Grants WRITE on each folder hts_write_folders() lists. */
typedef struct sandbox_grant_write {
  hts_sandbox_policy *p;
  hts_buf msg;
} sandbox_grant_write;

static hts_boolean sandbox_grant_folder(void *arg, const char *folder,
                                        hts_boolean links) {
  sandbox_grant_write *const g = (sandbox_grant_write *) arg;

  (void) links;
  return sandbox_grant(g->p, folder, HTS_SANDBOX_WRITE, g->msg);
}

/* Grants name for reading when it is a regular file, never a link that
   could open a whole folder. */
static hts_boolean sandbox_grant_plain_file(hts_sandbox_policy *p,
                                            const char *name) {
#ifndef _WIN32
  struct stat st;

  if (lstat(name, &st) != 0 || !S_ISREG(st.st_mode))
    return HTS_TRUE;
#endif
  return hts_sandbox_allow(p, name, HTS_SANDBOX_READ);
}

/* Grants each '\n'-separated path of lines. */
static hts_boolean sandbox_grant_lines(hts_sandbox_policy *p, const char *lines,
                                       hts_sandbox_access access, hts_buf msg) {
  hts_span rest = hts_span_of(lines);

  while (!hts_span_empty(rest)) {
    const hts_span line = hts_span_take_until(&rest, "\n");
    char BIGSTK path[HTS_URLMAXSIZE * 2];

    rest = hts_span_skip(rest, 1);
    if (!hts_span_empty(line) && (!hts_buf_put_span(HTS_BUF(path), line) ||
                                  !sandbox_grant(p, path, access, msg)))
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

typedef enum sandbox_plan {
  SANDBOX_OFF,     /* not asked for, or -V without --sandbox */
  SANDBOX_SKIPPED, /* writes only, and it cannot work here */
  SANDBOX_PLANNED, /* p is ready to apply */
  SANDBOX_REFUSED  /* --sandbox cannot hold: the crawl must not start */
} sandbox_plan;

/* Decides the sandbox before the engine writes anything, and fills p, which
   the caller frees. msg says why for SKIPPED and REFUSED. */
static sandbox_plan engine_sandbox_plan(httrackp *opt, hts_sandbox_policy *p,
                                        hts_buf msg) {
  const hts_boolean strict = opt->sandbox == HTS_SANDBOX_MODE_STRICT;
  sandbox_grant_write g = {.p = p, .msg = msg};
  hts_boolean granted;

  switch (opt->sandbox) {
  case HTS_SANDBOX_MODE_UNSET:
  case HTS_SANDBOX_MODE_OFF:
    return SANDBOX_OFF;
  case HTS_SANDBOX_MODE_WRITES:
    if (opt->sys_com_exec)
      return SANDBOX_OFF;
    break;
  case HTS_SANDBOX_MODE_STRICT:
    break;
  }
  if (!hts_sandbox_supported(msg))
    return strict ? SANDBOX_REFUSED : SANDBOX_SKIPPED;
  p->confine_reads = p->confine_exec = p->restrict_syscalls = strict;
  hts_buf_cpy(msg,
              "/tmp is the root, holds the home folder or cannot be opened");
  if (!hts_sandbox_allow_system(p, opt->sys_com_exec))
    return strict ? SANDBOX_REFUSED : SANDBOX_SKIPPED;
  hts_buf_cpy(msg, "out of memory, or an output folder name is too long");
  granted =
      hts_write_folders(opt, sandbox_grant_folder, &g) &&
      (StringLength(opt->path_bin) == 0 ||
       sandbox_grant(p, StringBuff(opt->path_bin), HTS_SANDBOX_READ, msg)) &&
      (StringLength(opt->bundle_dir) == 0 ||
       sandbox_grant(p, StringBuff(opt->bundle_dir), HTS_SANDBOX_READ, msg)) &&
      (StringLength(opt->filelist) == 0 ||
       sandbox_grant(p, StringBuff(opt->filelist), HTS_SANDBOX_READ, msg)) &&
      /* The crawl also loads this cookie jar from the current folder. */
      sandbox_grant_plain_file(p, "cookies.txt") &&
      sandbox_grant_lines(p, StringBuff(opt->sandbox_read), HTS_SANDBOX_READ,
                          msg) &&
      /* emptied before the sandbox applies, so no write can change it */
      (StringLength(opt->control_file) == 0 ||
       sandbox_grant(p, StringBuff(opt->control_file), HTS_SANDBOX_READ, msg));
  if (!granted)
    return strict ? SANDBOX_REFUSED : SANDBOX_SKIPPED;
  return SANDBOX_PLANNED;
}

/* Applies a planned sandbox just before the crawl starts, and logs what the
   plan decided. Returns HTS_FALSE, with hts_errmsg() set, when the crawl must
   not start. */
static hts_boolean engine_sandbox_apply(httrackp *opt, sandbox_plan plan,
                                        hts_sandbox_policy *p, hts_buf msg) {
  hts_sandbox_result r;

  switch (plan) {
  case SANDBOX_OFF:
  case SANDBOX_REFUSED: /* refused before any write */
    return HTS_TRUE;
  case SANDBOX_SKIPPED:
    hts_log_print(opt, LOG_DEBUG, "sandbox: not used: %s", msg.p);
    return HTS_TRUE;
  case SANDBOX_PLANNED:
    break;
  }
  /* The mirror's own links are only known once its folders exist. The plan
     walked the same list, so every name fits. */
  (void) !hts_write_folders(opt, sandbox_grant_links, p);
  r = hts_sandbox_apply(p, msg);
  if (r == HTS_SANDBOX_APPLIED) {
    hts_log_print(opt, LOG_INFO, "sandbox: the crawl is confined by %s", msg.p);
    return HTS_TRUE;
  }
  /* A failed apply may have confined the process halfway. */
  if (opt->sandbox != HTS_SANDBOX_MODE_STRICT && r != HTS_SANDBOX_FAILED) {
    hts_log_print(opt, LOG_DEBUG, "sandbox: not used: %s", msg.p);
    return HTS_TRUE;
  }
  hts_log_print(opt, LOG_ERROR, "sandbox: %s", msg.p);
  hts_buf_printf_clip(HTS_BUF(opt->state._hts_errmsg),
                      "cannot confine the crawl: %s", msg.p);
  return HTS_FALSE;
}

void hts_resolve_datadir(hts_buf dst, const char *selfpath,
                         const char *builtin) {
  /* An installed tree that was moved, then a flat one with templates/ beside
     the binary. */
  static const char *const layout[] = {"../share/httrack/", ""};
  char exedir[HTS_URLMAXSIZE * 2];
  const char *base = NULL;
  const char *fallback;

  if (!datadir_has_templates(builtin)) {
    base = hts_dirname_of(HTS_BUF(exedir), selfpath);
  }
  if (base != NULL) {
    size_t i;

    for (i = 0; i < sizeof(layout) / sizeof(layout[0]); i++) {
      char cand[HTS_URLMAXSIZE * 2];

      /* A long argv[0] can overflow cand, so skip a clipped path. */
      if (!hts_buf_printf(HTS_BUF(cand), "%s%s", base, layout[i]))
        continue;
      if (datadir_has_templates(cand)) {
        hts_buf_cpy_clip(dst, cand);
        return;
      }
    }
  }
  /* Windows has no compiled-in data directory, so there the executable's own
     is all we have. */
  fallback = (builtin != NULL && *builtin != '\0') ? builtin
             : (base != NULL)                      ? base
                                                   : "";
  hts_buf_cpy_clip(dst, fallback);
}

/* Append CMD's arguments to the pending request, each behind a space, ending
   in " ..." if they do not all fit. Clipped rather than bounded because
   ht_print() aborts on overflow and a command line outgrows HTbuff easily. */
static void cmdl_print_args(httrackp *opt, const cmdl_argv *cmd) {
  /* what the caller still has to append: "?", the line break, the NUL */
  static const size_t tail = sizeof("?" LF);
  int i;

  for (i = 1; i < cmd->argc; i++) {
    const size_t spare = sizeof(opt->state.HTbuff) - tail - sizeof(" ...");
    const size_t used = strlen(opt->state.HTbuff);

    if (used >= spare || strlen(cmd->argv[i]) >= spare - used) {
      /* clipped rather than ht_print()ed, so the mark fits whatever the caller
         wrote before it */
      strlncatbuff(opt->state.HTbuff, " ...", sizeof(opt->state.HTbuff),
                   sizeof(opt->state.HTbuff) - 1 - used);
      return;
    }
    ht_print(opt, " ");
    ht_print(opt, cmd->argv[i]);
  }
}

/* Grow the url buffer to at least size, or panic and return HTS_FALSE. */
static hts_boolean ensure_url_capacity(httrackp *opt, char **url,
                                       size_t *urlsize, size_t size) {
  if (*urlsize < size || *url == NULL) {
    *urlsize = size;
    if (*url == NULL) {
      *url = (char *) malloct(*urlsize);
      if (*url != NULL)
        (*url)[0] = '\0';
    } else {
      *url = (char *) realloct(*url, *urlsize);
    }
    if (*url == NULL) {
      cmdl_panic(opt, "* memory exhausted");
      return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

/* glued_int() for an enum, narrower than an int under -fshort-enums. A read
   level is >= 0, so -1 means no digits. A refusal returns -1. */
#define readGluedEnum(at, field, max)                                          \
  do {                                                                         \
    int level_ = -1;                                                           \
                                                                               \
    if (!glued_int((at), &level_, (max)))                                      \
      return -1;                                                               \
    if (level_ >= 0)                                                           \
      (field) = level_;                                                        \
  } while (0)

hts_scan_result cmdl_glued_llint(char **com, LLint min, LLint max, LLint *out) {
  const char *const digits = *com + 1;
  const char *end;
  const hts_boolean ok = hts_parse_llint(digits, &end, min, max, out);

  if (end == digits)
    return HTS_SCAN_NONE;
  *com += end - digits; // Onto the last digit, which the caller steps past.
  return ok ? HTS_SCAN_OK : HTS_SCAN_REFUSED;
}

hts_scan_result cmdl_glued_int(char **com, int min, int max, int *out) {
  LLint value;
  const hts_scan_result got = cmdl_glued_llint(com, min, max, &value);

  if (got == HTS_SCAN_OK)
    *out = (int) value;
  return got;
}

/* The option being read: its argument argv[*na] and the cursor *com in it. */
typedef struct cmdl_at {
  httrackp *opt;
  char **com;
  char **argv;
  const int *na;
} cmdl_at;

/* Panic on a glued value above its maximum, and return HTS_FALSE. */
static hts_boolean glued_refuse(const cmdl_at *at) {
  char s[256];

  snprintf(s, sizeof(s), "Value out of range in option %s", at->argv[*at->na]);
  cmdl_panic(at->opt, s);
  return HTS_FALSE;
}

/* Read the glued digits at the cursor into *out, up to max. With no digits,
 *out is unchanged. Returns HTS_FALSE after a panic when above max. */
static hts_boolean glued_int(const cmdl_at *at, int *out, int max) {
  return cmdl_glued_int(at->com, 0, max, out) != HTS_SCAN_REFUSED ||
         glued_refuse(at);
}

/* glued_int() for a 64-bit field. */
static hts_boolean glued_llint(const cmdl_at *at, LLint *out, LLint max) {
  return cmdl_glued_llint(at->com, 0, max, out) != HTS_SCAN_REFUSED ||
         glued_refuse(at);
}

/* Is the on/off option at com on? A glued 0 turns it off and is consumed. */
/* --single-file rewrites the pages after the manifest has described them. */
#define MANIFEST_SINGLE_FILE_CONFLICT                                          \
  "--manifest and --single-file cannot be used together yet: the manifest "    \
  "would describe the pages before --single-file rewrites them."

static hts_boolean glued_onoff(char **com) {
  if ((*com)[1] != '0')
    return HTS_TRUE;
  (*com)++;
  return HTS_FALSE;
}

/* Panic with msg, and ask to remove the quotes of value if it has any. */
static void cmdl_panic_value(httrackp *opt, const char *msg,
                             const char *value) {
  char s[HTS_CDLMAXSIZE * 2 + 256];

  char shown[HTS_CDLMAXSIZE];

  if (hts_is_quoted(hts_span_of(value)))
    snprintf(s, sizeof(s), "%s: \"%s " HTS_QUOTED_HINT, msg,
             adr_nologin_r(HTS_BUF(shown), value + 1));
  else
    snprintf(s, sizeof(s), "%s", msg);
  cmdl_panic(opt, s);
}

/* Prints a --host-alias rule with the login of each of its names masked. */
static void print_rule_nologin(const char *rule) {
  while (*rule != '\0') {
    char tok[HTS_CDLMAXSIZE];
    char shown[HTS_CDLMAXSIZE + 8];
    size_t n = strcspn(rule, ",=");

    if (n >= sizeof(tok))
      n = sizeof(tok) - 1;
    memcpy(tok, rule, n);
    tok[n] = '\0';
    fputs(adr_nologin_r(HTS_BUF(shown), tok), stdout);
    rule += n;
    if (*rule == ',' || *rule == '=')
      putchar(*rule++);
  }
  putchar('\n');
}

/* Panic on com, the end of option arg that no option takes. When com is
   quoted, the message names the option before it. */
static void cmdl_bad_option(httrackp *opt, const char *arg, const char *prefix,
                            const char *com) {
  char s[HTS_CDLMAXSIZE * 2 + 256];

  if (hts_is_quoted(hts_span_of(com)))
    snprintf(s, sizeof(s), "Option %.*s: %s " HTS_QUOTED_HINT,
             (int) (com - arg), arg, com);
  else
    snprintf(s, sizeof(s), "invalid option %s%c\n", prefix, *com);
  cmdl_panic(opt, s);
}

/* Read a --warc-max-size value: digits, with spaces around them. */
static hts_boolean cmdl_warc_size(const char *val, LLint *out) {
  char *end;
  LLint v;

  while (hts_isspace((unsigned char) *val))
    val++;
  errno = 0;
  v = strtoll(val, &end, 10);
  while (hts_isspace((unsigned char) *end))
    end++;
  if (!hts_isdigit((unsigned char) *val) || *end != '\0' || errno == ERANGE)
    return HTS_FALSE;
  *out = v;
  return HTS_TRUE;
}

/* Read a --single-file-max-size value: a positive number. */
static hts_boolean cmdl_single_size(const char *val, LLint *out) {
  char *end;
  LLint v;

  errno = 0;
  v = strtoll(val, &end, 10);
  if (!hts_isdigit((unsigned char) val[0]) || *end != '\0' || errno == ERANGE ||
      v <= 0)
    return HTS_FALSE;
  *out = v;
  return HTS_TRUE;
}

/* Read a --pause MIN[:MAX] range in seconds, 0 <= MIN <= MAX <= 86400. */
static hts_boolean cmdl_pause_range(const char *val, double *pmin,
                                    double *pmax) {
  const int nf = optpause_read(val, pmin, pmax);

  if (nf < 2)
    *pmax = *pmin; /* a single value means a fixed delay */
  /* NaN fails every comparison, so this refuses it before a cast */
  return nf >= 1 && *pmin >= 0 && *pmax >= *pmin && *pmax <= 86400;
}

/* How a live option row reads its value. */
typedef enum live_kind {
  LIVE_INT,     /* digits, 0 to INT_MAX */
  LIVE_LLINT,   /* digits, 0 to INT64_MAX */
  LIVE_SOCKETS, /* -c: digits, at least 1, or nothing for 4 */
  LIVE_RATE,    /* -%c: a rate as optrate_read() reads it */
  LIVE_ONOFF,   /* nothing or 1 for on, 0 for off */
  LIVE_FILES,   /* -m: N, ,N or N,M */
  LIVE_STRING   /* -F: any text */
} live_kind;

/* The field a live option row writes. */
typedef enum live_field {
  LIVE_MAXSOC,
  LIVE_MAXRATE,
  LIVE_MAXCONN,
  LIVE_TIMEOUT,
  LIVE_RATEOUT,
  LIVE_MAXTIME,
  LIVE_MAXSITE,
  LIVE_MAXFILES,
  LIVE_RETRY,
  LIVE_HOSTCONTROL,
  LIVE_NEARLINK,
  LIVE_ERRPAGE,
  LIVE_EXTERNAL,
  LIVE_FRAGMENT,
  LIVE_USER_AGENT,
  LIVE_PARSEALL,
  LIVE_TEST_ALL,
  LIVE_DELETE_OLD
} live_field;

typedef struct live_row {
  const char *name; /* short form, as optreal_find() spells it */
  live_kind kind;
  live_field field;
} live_row;

/* The options copy_htsopt() copies, plus -X, spelled as on the command line. */
static const live_row live_rows[] = {
    {"-c", LIVE_SOCKETS, LIVE_MAXSOC},    {"-A", LIVE_INT, LIVE_MAXRATE},
    {"-%c", LIVE_RATE, LIVE_MAXCONN},     {"-T", LIVE_INT, LIVE_TIMEOUT},
    {"-J", LIVE_INT, LIVE_RATEOUT},       {"-E", LIVE_INT, LIVE_MAXTIME},
    {"-M", LIVE_LLINT, LIVE_MAXSITE},     {"-m", LIVE_FILES, LIVE_MAXFILES},
    {"-R", LIVE_INT, LIVE_RETRY},         {"-H", LIVE_INT, LIVE_HOSTCONTROL},
    {"-n", LIVE_ONOFF, LIVE_NEARLINK},    {"-o", LIVE_ONOFF, LIVE_ERRPAGE},
    {"-x", LIVE_ONOFF, LIVE_EXTERNAL},    {"-G", LIVE_LLINT, LIVE_FRAGMENT},
    {"-F", LIVE_STRING, LIVE_USER_AGENT}, {"-%P", LIVE_ONOFF, LIVE_PARSEALL},
    {"-t", LIVE_ONOFF, LIVE_TEST_ALL},    {"-X", LIVE_ONOFF, LIVE_DELETE_OLD}};

/* A value read for a live option row. */
typedef struct live_value {
  LLint n, n2; /* the number; n2 is -m's HTML limit */
  hts_boolean has_n, has_n2;
  double rate;
  const char *text;
} live_value;

/* Read the digits at *s, which must be all of the value or stop at stop. */
static hts_boolean live_read_digits(const char **s, LLint max, char stop,
                                    LLint *out) {
  const char *end;

  if (!hts_isdigit((unsigned char) **s) ||
      !hts_parse_llint(*s, &end, 0, max, out))
    return HTS_FALSE;
  *s = end;
  return **s == '\0' || **s == stop;
}

/* Read val as kind; HTS_FALSE for a value the command line would refuse. */
static hts_boolean live_read(live_kind kind, const char *val, live_value *v) {
  switch (kind) {
  case LIVE_INT:
  case LIVE_LLINT:
    v->has_n = HTS_TRUE;
    return live_read_digits(&val, kind == LIVE_INT ? INT_MAX : INT64_MAX, '\0',
                            &v->n);
  case LIVE_SOCKETS:
    v->has_n = HTS_TRUE;
    if (*val == '\0') {
      v->n = 4;
      return HTS_TRUE;
    }
    if (!live_read_digits(&val, INT_MAX, '\0', &v->n))
      return HTS_FALSE;
    v->n = hts_max_i64(v->n, 1);
    return HTS_TRUE;
  case LIVE_RATE: {
    const size_t span = optrate_read(val, &v->rate);

    if (v->rate < 0 || val[span] != '\0')
      return HTS_FALSE;
    if (v->rate > 0 && v->rate < 1e-6)
      v->rate = 1e-6;
    return HTS_TRUE;
  }
  case LIVE_ONOFF:
    v->has_n = HTS_TRUE;
    v->n = strcmp(val, "0") != 0;
    return val[0] == '\0' || strcmp(val, "0") == 0 || strcmp(val, "1") == 0;
  case LIVE_FILES:
    if (*val != ',') {
      if (!live_read_digits(&val, INT64_MAX, ',', &v->n))
        return HTS_FALSE;
      v->has_n = HTS_TRUE;
    }
    if (*val == ',') {
      val++;
      if (!live_read_digits(&val, INT64_MAX, '\0', &v->n2))
        return HTS_FALSE;
      v->has_n2 = HTS_TRUE;
    }
    return *val == '\0';
  case LIVE_STRING:
    v->text = val;
    return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Write v into the field of row; the caller holds opt->state.lock. */
static void live_write(httrackp *opt, live_field field, const live_value *v) {
  switch (field) {
  case LIVE_MAXSOC:
    opt->maxsoc = (int) v->n;
    break;
  case LIVE_MAXRATE:
    opt->maxrate = (int) v->n;
    break;
  case LIVE_MAXCONN:
    opt->maxconn = (float) v->rate;
    break;
  case LIVE_TIMEOUT:
    opt->timeout = (int) v->n;
    break;
  case LIVE_RATEOUT:
    opt->rateout = (int) v->n;
    break;
  case LIVE_MAXTIME:
    opt->maxtime = (int) v->n;
    break;
  case LIVE_MAXSITE:
    opt->maxsite = v->n;
    break;
  case LIVE_MAXFILES:
    if (v->has_n)
      opt->maxfile_nonhtml = v->n;
    if (v->has_n2)
      opt->maxfile_html = v->n2;
    break;
  case LIVE_RETRY:
    opt->retry = (int) v->n;
    break;
  case LIVE_HOSTCONTROL:
    opt->hostcontrol = (int) v->n;
    break;
  case LIVE_NEARLINK:
    opt->nearlink = v->n != 0;
    break;
  case LIVE_ERRPAGE:
    opt->errpage = v->n != 0;
    break;
  case LIVE_EXTERNAL:
    opt->external = v->n != 0;
    break;
  case LIVE_FRAGMENT:
    opt->fragment = v->n;
    break;
  case LIVE_USER_AGENT:
    StringCopy(opt->user_agent, v->text);
    opt->user_agent_send = StringNotEmpty(opt->user_agent);
    break;
  case LIVE_PARSEALL:
    opt->parseall = v->n != 0;
    break;
  case LIVE_TEST_ALL:
    if (v->n != 0)
      opt->travel |= HTS_TRAVEL_TEST_ALL;
    else
      opt->travel &= ~HTS_TRAVEL_TEST_ALL;
    break;
  case LIVE_DELETE_OLD:
    opt->delete_old = v->n != 0;
    break;
  }
}

/* The hts_optalias row of the long option name (no dashes, no value), read
   past a no, wide- or tiny- prefix, or -1. */
static int live_long_find(hts_span name) {
  char buf[64];
  int pos;

  if (!hts_buf_put_span(HTS_BUF(buf), name))
    return -1;
  if ((pos = optalias_find(buf)) >= 0)
    return pos;
  if (strncmp(buf, "no", 2) == 0 && (pos = optalias_find(buf + 2)) >= 0)
    return pos;
  return strncmp(buf, "wide-", 5) == 0 || strncmp(buf, "tiny-", 5) == 0
             ? optalias_find(buf + 5)
             : -1;
}

/* Is the long option name (no dashes, no value) one hts_optalias knows? */
static hts_boolean live_long_known(hts_span name) {
  return live_long_find(name) >= 0;
}

HTSEXT_API hts_live_result hts_set_live_option(httrackp *opt, const char *arg) {
  char BIGSTK argbuf[2][HTS_CDLMAXSIZE];
  char BIGSTK word[HTS_CDLMAXSIZE];
  char *ret_argv[2] = {argbuf[0], argbuf[1]};
  char name[8];
  char *val;
  const live_row *row = NULL;
  live_value v = {0, 0, HTS_FALSE, HTS_FALSE, 0, NULL};
  hts_security_capped capped;
  hts_boolean running;
  size_t at = 1, i;

  if (arg == NULL || arg[0] != '-' || arg[1] == '\0')
    return HTS_LIVE_UNKNOWN;
  if (strlen(arg) >= HTS_CDLMAXSIZE)
    return HTS_LIVE_BAD_VALUE;
  /* --max-rate=50000 becomes -A50000, --user-agent=X becomes -F and X */
  if (arg[1] == '-') {
    const char *const eq = strchr(arg + 2, '=');
    const char *const argv[1] = {word};
    char error[256];
    int ret_argc = 0;

    if (!live_long_known(hts_span_at(
            arg + 2, eq != NULL ? (size_t) (eq - (arg + 2)) : strlen(arg + 2))))
      return HTS_LIVE_UNKNOWN;
    /* --user-agent=X is one word to the command line, cleaned whole */
    strcpybuff(word, arg);
    cmdl_clean_word(word);
    if (optalias_check(1, argv, 0, &ret_argc, ret_argv, HTS_CDLMAXSIZE,
                       HTS_BUF(error)) == 0)
      return HTS_LIVE_BAD_VALUE;
    if (ret_argc == 2)
      val = argbuf[1];
    else
      val = NULL;
  } else {
    strcpybuff(argbuf[0], arg);
    val = NULL;
  }
  if (argbuf[0][0] != '-' || !optcluster_next(argbuf[0], &at, HTS_BUF(name)))
    return HTS_LIVE_UNKNOWN;
  for (i = 0; i < sizeof(live_rows) / sizeof(live_rows[0]); i++) {
    if (strcmp(live_rows[i].name, name) == 0) {
      row = &live_rows[i];
      break;
    }
  }
  if (row == NULL)
    return optreal_find(name) >= 0 ? HTS_LIVE_NOT_LIVE : HTS_LIVE_UNKNOWN;
  if (val == NULL) {
    val = argbuf[0] + strlen(name);
    /* -F Mozilla: the value is the command line's next word, cleaned alone */
    if (row->kind == LIVE_STRING && *val == ' ')
      cmdl_clean_word(++val);
    else
      cmdl_clean_word(argbuf[0]);
  } else if (argbuf[0][strlen(name)] != '\0')
    return HTS_LIVE_BAD_VALUE;
  if (!live_read(row->kind, val, &v))
    return HTS_LIVE_BAD_VALUE;
  if (opt == NULL)
    return HTS_LIVE_NOT_LIVE;

  hts_mutexlock(&opt->state.lock);
  running = opt->state._hts_in_mirror != 0;
  if (running) {
    live_write(opt, row->field, &v);
    capped = hts_security_caps_apply(opt);
    /* the engine thread logs it: the caller may not own the log */
    hts_security_caps_defer(opt, capped);
  }
  hts_mutexrelease(&opt->state.lock);
  if (!running)
    return HTS_LIVE_NOT_LIVE;
  return capped.maxsoc || capped.maxrate || capped.maxconn ? HTS_LIVE_CLAMPED
                                                           : HTS_LIVE_OK;
}

/* How the parse loop reads what is glued after a short option. */
typedef enum check_glue {
  GLUE_NONE,   /* nothing: a digit after it is read as an option */
  GLUE_ZERO,   /* one 0, which turns it off */
  GLUE_DIGITS, /* any digit run, never refused (-f2) */
  GLUE_NUMBER, /* a number up to max, and in mask if set */
  GLUE_NEEDED, /* GLUE_NUMBER, but a missing number is refused */
  GLUE_GONE    /* an option no longer supported, refused whatever follows */
} check_glue;

/* How the parse loop reads a value glued to these short options, where the
   alias table's class gets it wrong or the option is not in that table. Each
   row overrides the class. Mask bit N allows the value N. */
static const struct {
  const char *name;
  check_glue glue;
  LLint max;
  unsigned mask;
} check_glued[] = {
    {"-f", GLUE_DIGITS, 0, 0},
    {"-L", GLUE_DIGITS, 0, 0},
    {"-N", GLUE_DIGITS, 0, 0},
    {"-O", GLUE_DIGITS, 0, 0},
    {"-%c", GLUE_NONE, 0, 0}, /* only warns, and optcluster_next() read it */
    {"-%O", GLUE_NONE, 0, 0},
    {"-%t", GLUE_ZERO, 0, 0},
    {"-%U", GLUE_GONE, 0, 0},
    {"-%J", GLUE_NEEDED, INT64_MAX, 0},
    {"-r", GLUE_NUMBER, INT_MAX - 1, 0},
    {"-o", GLUE_NUMBER, 1, 0},
    {"-b", GLUE_NUMBER, 1, 0},
    {"-u", GLUE_NUMBER, 2, 0},
    {"-K", GLUE_NUMBER, HTS_URLMODE_TRANSPARENT_PROXY, 0},
    {"-s", GLUE_NUMBER, HTS_ROBOTS_ALWAYS_STRICT, 0},
    {"-C", GLUE_NUMBER, HTS_CACHE_TEST_UPDATE, 0},
    {"-%I", GLUE_NUMBER, HTS_KINDEX_HTML, 0},
    {"-%v", GLUE_NUMBER, HTS_VERBOSE_FULL, 0},
    {"-%N", GLUE_NUMBER, HTS_SAVENAME_DELAYED_HARD, 0},
#if HTS_INET6 == 0
    {"-@i", GLUE_DIGITS, 0, 0},
#else
    {"-@i", GLUE_NUMBER, INT_MAX,
     (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 6)},
#endif
    {"-@m", GLUE_NUMBER, INT_MAX, 3},
    {"-@c", GLUE_NUMBER, INT_MAX, 3},
    {"-@s", GLUE_NUMBER, INT_MAX, 3}};

/* What the walk learns about one word of hts_words_dangerous(). */
typedef struct check_danger {
  hts_boolean danger;  /* the word is dangerous */
  hts_boolean bundle;  /* it names a login bundle */
  hts_boolean exposes; /* it sets a proxy or an extra header */
} check_danger;

/* Fills DANGER, unless it is NULL, for the option NAME (NULL for a bare word)
   of class D. An address class judges VALUE, and a NULL VALUE is judged where
   the value is read. */
static void danger_mark(check_danger *danger, const char *name, hts_optdanger d,
                        const char *value) {
  if (danger == NULL)
    return;
  if (name != NULL && optexposes_bundle(name))
    danger->exposes = HTS_TRUE;
  switch (d) {
  case HTS_OPTDANGER_UNSET:
  case HTS_OPTDANGER_DANGEROUS:
    danger->danger = HTS_TRUE;
    break;
  case HTS_OPTDANGER_ADDRESS:
    if (value != NULL && !hts_words_address_ok(value))
      danger->danger = HTS_TRUE;
    if (value != NULL && value[0] != '+' && value[0] != '-' &&
        strstrcase(value, HTS_BUNDLE_SUFFIX) != NULL)
      danger->bundle = HTS_TRUE;
    break;
  case HTS_OPTDANGER_HARMLESS:
    break;
  }
}

/* Is the short form in word one the parse loop reads, with its glued values?
   Each option it names marks DANGER as danger_mark() does. */
static hts_live_result check_short(const char *word, check_danger *danger) {
  size_t at = 1;

  while (word[at] != '\0') {
    const size_t from = at;
    const live_row *row = NULL;
    check_glue glue = GLUE_NONE;
    LLint max = INT_MAX;
    unsigned mask = 0;
    hts_boolean listed = HTS_FALSE;
    char name[8], val[HTS_CDLMAXSIZE];
    size_t start, i;
    int pos;

    /* the parse loop steps over a space or a dash (-c8 -r2 in one word) */
    if (word[at] == ' ' || word[at] == '-') {
      at++;
      continue;
    }
    /* the parse loop names the option before a quoted rest, not a bad letter */
    if (hts_is_quoted(hts_span_of(word + at)))
      return HTS_LIVE_BAD_VALUE;
    if (!optcluster_next(word, &at, HTS_BUF(name)))
      return HTS_LIVE_UNKNOWN;
    danger_mark(danger, name, optdanger_short(name), NULL);
    /* -&P is -%P, so the name past its dash is as long as its spelling */
    start = from + strlen(name + 1);
    pos = optreal_find(name);
    switch (pos >= 0 ? optclass_of(pos) : HTS_OPT_UNKNOWN) {
    case HTS_OPT_ONOFF:
      glue = GLUE_ZERO;
      break;
    case HTS_OPT_LEVEL:
    case HTS_OPT_PARAM:
      glue = GLUE_NUMBER;
      break;
    case HTS_OPT_UNKNOWN:
    case HTS_OPT_SINGLE:
    case HTS_OPT_PARAM1:
    case HTS_OPT_PARAM0:
    case HTS_OPT_PARAMN:
      break;
    }
    for (i = 0; i < sizeof(check_glued) / sizeof(check_glued[0]); i++) {
      if (strcmp(check_glued[i].name, name) == 0) {
        listed = HTS_TRUE;
        glue = check_glued[i].glue;
        max = check_glued[i].max;
        mask = check_glued[i].mask;
      }
    }
    if (pos < 0 && !listed)
      return HTS_LIVE_UNKNOWN;
    for (i = 0; i < sizeof(live_rows) / sizeof(live_rows[0]); i++) {
      if (strcmp(live_rows[i].name, name) == 0)
        row = &live_rows[i];
    }
    switch (glue) {
    case GLUE_NONE:
      break;
    case GLUE_GONE:
      return HTS_LIVE_BAD_VALUE;
    case GLUE_ZERO:
      if (word[at] == '0')
        at++;
      break;
    case GLUE_DIGITS:
      at += strspn(word + at, "0123456789");
      break;
    case GLUE_NUMBER:
    case GLUE_NEEDED:
      at += strspn(word + at, "0123456789");
      /* -m reads N,M */
      if (strcmp(name, "-m") == 0 && word[at] == ',' &&
          hts_isdigit((unsigned char) word[at + 1]))
        at += 1 + strspn(word + at + 1, "0123456789");
      if (at == start) {
        if (glue == GLUE_NEEDED)
          return HTS_LIVE_BAD_VALUE;
        break;
      }
      memcpy(val, word + start, at - start);
      val[at - start] = '\0';
      if (row != NULL && row->kind != LIVE_ONOFF && row->kind != LIVE_STRING) {
        live_value v = {0, 0, HTS_FALSE, HTS_FALSE, 0, NULL};

        if (!live_read(row->kind, val, &v))
          return HTS_LIVE_BAD_VALUE;
      } else {
        const char *end;
        LLint n;

        if (!hts_parse_llint(val, &end, 0, max, &n) ||
            (mask != 0 && (n >= 32 || (mask & (1u << n)) == 0)))
          return HTS_LIVE_BAD_VALUE;
      }
      break;
    }
  }
  return HTS_LIVE_OK;
}

/* The parse loop refuses a value of max bytes or more for these options. */
static const struct {
  const char *name;
  size_t max;
  const char *msg;
} value_max[] = {
    {"-N", HTS_USERDEF_MAXSIZE, "Userdef structure string too long"},
    {"-%L", HTS_FILELIST_MAXSIZE, "File list string too long"},
    {"-%b", HTS_BINDHOST_MAXSIZE, "Hostname string too long"},
    {"-%l", HTS_LANGISO_MAXSIZE, "Lang list string too long"},
    {"-%a", HTS_ACCEPT_MAXSIZE, "Accept list string too long"},
    {"-%F", HTS_FOOTER_MAXSIZE, "Footer string too long"},
    {"-%R", HTS_REFERER_MAXSIZE, "Referer URL too long"},
    {"-%E", HTS_FROMEMAIL_MAXSIZE, "From email too long"}};

/* The message refusing val as too long for the short option name, or NULL. */
static const char *cmdl_value_too_long(const char *name, const char *val) {
  size_t i;

  /* -%a measures a kind=list past its kind */
  if (strcmp(name, "-%a") == 0 && hts_accept_kind_of(val) >= 0)
    val = strchr(val, '=') + 1;
  for (i = 0; i < sizeof(value_max) / sizeof(value_max[0]); i++) {
    if (strcmp(name, value_max[i].name) == 0)
      return strlen(val) >= value_max[i].max ? value_max[i].msg : NULL;
  }
  return NULL;
}

/* HTS_FALSE after a panic when val is too long for the short option name. */
static hts_boolean cmdl_value_fits(httrackp *opt, const char *name,
                                   const char *val) {
  const char *const why = cmdl_value_too_long(name, val);

  if (why != NULL)
    cmdl_panic(opt, why);
  return why == NULL;
}

/* Does VAL hold no blank inside its host or port? Blanks around VAL and in the
   password are allowed. */
static hts_boolean cmdl_proxy_ok(const char *val) {
  const hts_span v = hts_span_trim(hts_span_of(val), " ", " ");
  const char *const at = strrchr(val, '@');
  const hts_span host = at != NULL ? hts_span_between(at + 1, v.p + v.len) : v;

  return hts_span_find(host, ' ') == host.len;
}

/* Would the command line take val as the value of the short option name? */
static hts_live_result check_detached(const char *name, const char *val) {
  char why[256];
  double pmin = 0, pmax = 0;
  LLint size;
  hts_boolean ok = HTS_TRUE;

  if (strcmp(name, "-%C") == 0)
    ok = hts_host_alias_rule_ok(val);
  else if (strcmp(name, "-@H") == 0)
    ok = hts_control_hosts_ok(val, HTS_BUF(why));
  else if (strcmp(name, "-%rs") == 0)
    ok = !hts_is_quoted(hts_span_of(val)) && cmdl_warc_size(val, &size);
  else if (strcmp(name, "-%Zs") == 0)
    ok = cmdl_single_size(val, &size);
  else if (strcmp(name, "-%G") == 0)
    ok = cmdl_pause_range(val, &pmin, &pmax);
  else if (strcmp(name, "-%X") == 0)
    ok = val[0] != '\0';
  else if (strcmp(name, "-P") == 0)
    ok = cmdl_proxy_ok(val);
  return ok && cmdl_value_too_long(name, val) == NULL ? HTS_LIVE_OK
                                                      : HTS_LIVE_BAD_VALUE;
}

void cmdl_clean_word(char *word) {
  char *a;

  /* the start list splits on all of them, so a word must stay one token */
  while ((a = strpbrk(word, "\r\n\t\f\v")) != NULL)
    *a = ' ';
  if (strcmp(word, HTS_NOPARAM) == 0 || strcmp(word, HTS_NOPARAM2) == 0)
    word[0] = '\0';
  if (strncmp(word, "-&", 2) == 0)
    word[1] = '%';
}

/* hts_check_option(), marking DANGER as danger_mark() does. */
static hts_live_result check_option(const char *raw, check_danger *danger) {
  char BIGSTK argbuf[2][HTS_CDLMAXSIZE];
  char *ret_argv[2] = {argbuf[0], argbuf[1]};
  char BIGSTK arg[HTS_CDLMAXSIZE];

  if (raw == NULL)
    return HTS_LIVE_UNKNOWN;
  if (strlen(raw) >= HTS_CDLMAXSIZE)
    return HTS_LIVE_BAD_VALUE;
  /* judge the word the command line reads, -&P0 as -%P0 */
  strcpybuff(arg, raw);
  cmdl_clean_word(arg);
  /* a bare - or + is --deny or --allow with no filter */
  if (strcmp(arg, "-") == 0 || strcmp(arg, "+") == 0)
    return HTS_LIVE_BAD_VALUE;
  /* a URL, a scan rule or an empty word, but every --word is an option */
  if (strncmp(arg, "--", 2) != 0 && !hts_rule_would_be_read_as_opt(arg)) {
    danger_mark(danger, NULL, HTS_OPTDANGER_ADDRESS, arg);
    return hts_is_quoted(hts_span_of(arg)) || (arg[0] != '+' && arg[0] != '-' &&
                                               hts_bundle_refusal(arg) != NULL)
               ? HTS_LIVE_BAD_VALUE
               : HTS_LIVE_OK;
  }
  if (arg[1] == '-') {
    const char *const eq = strchr(arg + 2, '=');
    /* stands for the next word, where a detached value would be */
    const char *const argv[2] = {arg, "x"};
    char error[256];
    int ret_argc = 0, used;
    const int pos = live_long_find(hts_span_at(
        arg + 2, eq != NULL ? (size_t) (eq - (arg + 2)) : strlen(arg + 2)));

    if (pos < 0)
      return HTS_LIVE_UNKNOWN;
    used = optalias_check(2, argv, 0, &ret_argc, ret_argv, HTS_CDLMAXSIZE,
                          HTS_BUF(error));
    if (used == 0)
      return strncmp(error, "Unknown option", 14) == 0 ? HTS_LIVE_UNKNOWN
                                                       : HTS_LIVE_BAD_VALUE;
    /* a value glued with = is judged here, --allow=x as its rule +x */
    danger_mark(danger, argbuf[0], optdanger_of(pos),
                used == 2 ? NULL : argbuf[ret_argc == 2 ? 1 : 0]);
    /* the actions the parse loop takes as --word; it refuses any other */
    if (strncmp(argbuf[0], "--", 2) == 0)
      return strcmp(argbuf[0] + 2, "clean") == 0 ||
                     strcmp(argbuf[0] + 2, "tide") == 0 ||
                     strcmp(argbuf[0] + 2, "catchurl") == 0 ||
                     strcmp(argbuf[0] + 2, "bundle-dir") == 0 ||
                     strcmp(argbuf[0] + 2, "allow-root") == 0
                 ? HTS_LIVE_OK
                 : HTS_LIVE_BAD_VALUE;
    if (ret_argc == 2)
      return used == 2 ? HTS_LIVE_OK : check_detached(argbuf[0], argbuf[1]);
    /* --allow=x and --deny=x expand to a filter, which is not an option */
    if (!hts_rule_would_be_read_as_opt(argbuf[0]))
      return HTS_LIVE_OK;
  } else
    strcpybuff(argbuf[0], arg);
  return check_short(argbuf[0], danger);
}

HTSEXT_API hts_live_result hts_check_option(const char *raw) {
  return check_option(raw, NULL);
}

HTSEXT_API int hts_main(int argc, char **argv) {
  httrackp *opt = hts_create_opt();
  int ret = hts_main2(argc, argv, opt);

  hts_free_opt(opt);
  return ret;
}

/* Write the progress lock at PATH, dated one second back so a request written
   the instant the file appears sorts after it. False when it could not be
   written at all. */
static hts_boolean write_progress_lock(httrackp *opt, const char *path,
                                       const char *t, int argc, char **argv) {
  FILE *fp = hts_fopen_private(path, "wb"); /* it echoes argv */
  int i;

  if (fp == NULL)
    return HTS_FALSE;
  fprintf(fp, "Mirror in progress since %s .. please wait!" LF, t);
  for (i = 0; i < argc; i++) {
    if (strchr(argv[i], ' ') == NULL)
      fprintf(fp, "%s ", argv[i]);
    else // entre ""
      fprintf(fp, "\"%s\" ", argv[i]);
  }
  fprintf(fp, LF);
  fprintf(fp, "To pause the engine: create an empty file named "
              "'" HTS_PAUSE_LOCKNAME "' (an earlier run's copy is"
              " ignored, so create it again)" LF);
  fprintf(fp, "To stop it and keep the mirror: create an empty file named "
              "'" HTS_ABORT_LOCKNAME "' (an earlier run's copy is"
              " ignored, so create it again)" LF);
  fprintf(fp, "PID=%d\n", (int) getpid());
#ifndef _WIN32
  fprintf(fp, "UID=%d\n", (int) getuid());
  fprintf(fp, "GID=%d\n", (int) getgid());
#endif
  fprintf(fp, "START=" LLintP "\n", (LLint) time(NULL));
  fclose(fp);
  /* Whole-second filesystems tie two files written in the same second, and the
     backdate is what breaks that tie. */
  if (!hts_file_backdate(path, 1) && opt->log != NULL)
    hts_log_print(opt, LOG_WARNING,
                  "engine: could not date hts-in_progress.lock back, so a"
                  " stop request written in this first second is ignored");
  return HTS_TRUE;
}

/* Deletes dir + name when it exists. */
static void unlink_if_exists(httrackp *opt, const char *dir, const char *name) {
  const char *const path = hts_optpath(opt, dir, name);

  if (fexist_utf8(path))
    UNLINK(path);
}

/* Removes the entries of hts-cache/ref, then the directory. A symlinked ref is
   left alone, so it cannot reach cookies.txt or winprofile.ini. */
static void purge_ref_dir(httrackp *opt) {
  const char *const refdir = hts_logpath(opt, CACHE_REFNAME);
  DIR *dir = NULL;
  struct dirent *entry;
#ifndef _WIN32
  struct stat st;

  if (lstat(refdir, &st) != 0 || !S_ISDIR(st.st_mode))
    return;
#endif
  dir = opendir(refdir);
  while (dir != NULL && (entry = readdir(dir)) != NULL) {
    if (entry->d_name[0] != '\0' && entry->d_name[0] != '.') {
      char rel[HTS_URLMAXSIZE];

      if (snprintf(rel, sizeof(rel), "%s/%s", CACHE_REFNAME, entry->d_name) <
          (int) sizeof(rel)) {
        const char *const path = hts_logpath(opt, rel);
        (void) UNLINK(path);
      }
    }
  }
  if (dir != NULL)
    (void) closedir(dir);
  (void) RMDIR(hts_logpath(opt, CACHE_REFNAME));
}

static int hts_main_run(int argc, char **argv, httrackp *opt, cmdl_argv *x_cmd,
                        char **url);
static hts_boolean cmdl_shortopt_has(const char *s, char c);
static hts_boolean cmdl_shortopt_named(const char *s, const char *opt);
static void cmdl_doit_line(String *line, const cmdl_argv *cmd);

// Main, récupère les paramètres et appelle le robot
HTSEXT_API int hts_main2(int argc, char **argv, httrackp * opt) {
  cmdl_argv x_cmd = {NULL, NULL, NULL, 0, 0, {NULL, 0, 0}};
  char *url = NULL;
  int code;

  // Set ended state (3.48-14)
  hts_mutexlock(&opt->state.lock);
  opt->state.is_ended = 0;
  hts_mutexrelease(&opt->state.lock);
  /* a run that returns before the mirror must not report the previous one */
  opt->run_outcome = HTS_RUN_RUNNING;
  opt->run_reason = HTS_RUN_REASON_NONE;

  code = hts_main_run(argc, argv, opt, &x_cmd, &url);
  freet(url);
  cmdl_free(&x_cmd);
  /* last, so the copy counts every error the run logged */
  hts_stats_publish(opt, -1);

  // Set ended state (3.48-14)
  hts_mutexlock(&opt->state.lock);
  opt->state.is_ended = 1;
  hts_mutexrelease(&opt->state.lock);

  return code;
}

/* Counts one more URL; a -1 count (-i, --continue) restarts from zero. */
static void cmdl_count_url(int *count) {
  if (*count < 0)
    *count = 0;
  (*count)++;
}

/* Does the -N word take the next word as its template? Glued, it reads digits.
 */
static hts_boolean cmdl_lone_n(const char *word) {
  return strcmp(word, "-N") == 0;
}

/* Steps *AT through cluster WORD as optcluster_next() does, setting *VALUE to
   the index of the word the option takes from *NEXT on (-qO <path>), -2 when
   it needs one and none is there, or -1. PARAM, or NULL, marks the words taken
   as a value even when they begin with '-'. */
static hts_boolean cmdl_cluster_step(const char *word, size_t *at, hts_buf name,
                                     int argc, char *const *argv,
                                     const hts_boolean *param, int *next,
                                     int *value) {
  int pos;

  if (!optcluster_next(word, at, name))
    return HTS_FALSE;
  pos = optreal_find(name.p);
  *value = -1;
  if (pos < 0 || (optclass_of(pos) != HTS_OPT_PARAM1 && !cmdl_lone_n(word)))
    return HTS_TRUE;
  if (*next >= argc ||
      (argv[*next][0] == '-' && (param == NULL || !param[*next]))) {
    *value = -2;
    return HTS_TRUE;
  }
  *value = (*next)++;
  return HTS_TRUE;
}

/* Returns the index past the word at NA and the values it takes. */
static int cmdl_next_unit(const cmdl_argv *cmd, int na) {
  const char *const word = cmd->argv[na];
  char name[8];
  size_t at = 1;
  int next = na + 1;
  int value;

  if (strcmp(word, "--bundle-dir") == 0)
    return next < cmd->argc ? next + 1 : next;
  if (word[0] != '-' || word[1] == '-' || !hts_rule_would_be_read_as_opt(word))
    return next;
  while (cmdl_cluster_step(word, &at, HTS_BUF(name), cmd->argc, cmd->argv,
                           cmd->param, &next, &value)) {
    /* the parse loop refuses the line there, so -F --clean cleans nothing */
    if (value == -2)
      return next < cmd->argc ? next + 1 : next;
  }
  return next;
}

/* Does root run this process, as its user or its effective user? */
static hts_boolean hts_running_as_root(void) {
#if !defined(_WIN32) && !defined(HTS_DO_NOT_USE_UID)
  return getuid() == 0 || geteuid() == 0;
#else
  return HTS_FALSE;
#endif
}

/* May this run go on? Takes --allow-root out of CMD, and sets the error when
   root runs without it. */
static hts_boolean cmdl_root_allowed(httrackp *opt, cmdl_argv *cmd) {
  int i = 1;

  while (i < cmd->argc) {
    if (strcmp(cmd->argv[i], "--allow-root") == 0) {
      opt->refuse_root = HTS_FALSE;
      cmdl_del(cmd, i);
    } else {
      i = cmdl_next_unit(cmd, i);
    }
  }
  if (opt->refuse_root && hts_running_as_root()) {
    cmdl_panic(opt, "refusing to run as root: run as another user, or pass "
                    "--allow-root to run anyway");
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Copies to CMD each word, from ARGV[FIRST] on, that an option of cluster WORD
   takes as its value (-qO <path>), counting a list's (-q%L) as URLs. Returns
   how many, or -1 out of memory. */
static int cmdl_cluster_params(cmdl_argv *cmd, const char *word, int argc,
                               char **argv, int first, int *argv_url) {
  char name[8];
  size_t at = 1;
  int next = first;
  int value;

  while (cmdl_cluster_step(word, &at, HTS_BUF(name), argc, argv, NULL, &next,
                           &value)) {
    if (value < 0)
      continue;
    if (!cmdl_add(cmd, argv[value]))
      return -1;
    cmdl_mark_param(cmd, cmd->argc - 1);
    if (strcmp(name, "-%L") == 0)
      cmdl_count_url(argv_url);
  }
  return next - first;
}

/* The verdict on the cleaned word at *na and the values it takes, stepping *na
   past them all, and marking DANGER as danger_mark() does. */
static hts_live_result check_argv_word(int argc, char *const *words, int *na,
                                       check_danger *danger) {
  char BIGSTK argbuf[2][HTS_CDLMAXSIZE];
  char *tmp_argv[2] = {argbuf[0], argbuf[1]};
  char error[HTS_CDLMAXSIZE];
  const int word = *na;
  int tmp_argc = 0, used, value;
  hts_live_result r;

  used = optalias_check(argc, (const char *const *) words, word, &tmp_argc,
                        tmp_argv, HTS_CDLMAXSIZE, HTS_BUF(error));
  if (used == 0)
    return strncmp(error, "Unknown option", 14) == 0 ? HTS_LIVE_UNKNOWN
                                                     : HTS_LIVE_BAD_VALUE;
  *na = word + used;
  /* the parse loop reads the word after a bare + or - as a word of its own */
  if (used == 2 && tmp_argc == 2 &&
      optclass_of(optreal_find(argbuf[0])) == HTS_OPT_PARAM0)
    return check_option(argbuf[1], danger);
  /* a lone -N always takes the next word (case 'N') */
  if (used == 1 && cmdl_lone_n(argbuf[0]))
    return HTS_LIVE_BAD_VALUE;
  /* a taken value is checked in its expansion (--depth 3 is -r3) */
  if ((r = check_option(used == 2 ? argbuf[0] : words[word], danger)) !=
      HTS_LIVE_OK)
    return r;
  if (used == 2 && tmp_argc == 2) {
    danger_mark(danger, argbuf[0], optdanger_short(argbuf[0]), argbuf[1]);
    return check_detached(argbuf[0], argbuf[1]);
  }
  if (tmp_argc == 1 && hts_rule_would_be_read_as_opt(argbuf[0]) &&
      strncmp(argbuf[0], "--", 2) != 0 && optreal_find(argbuf[0]) < 0) {
    char name[8];
    size_t at = 1;

    /* the values a cluster takes (-qO <path>), as hts_main_run() reads them */
    while (cmdl_cluster_step(argbuf[0], &at, HTS_BUF(name), argc, words, NULL,
                             na, &value)) {
      if (value == -2)
        return HTS_LIVE_BAD_VALUE;
      if (value >= 0)
        danger_mark(danger, name, optdanger_short(name), words[value]);
      if (value >= 0 && (r = check_detached(name, words[value])) != HTS_LIVE_OK)
        return r;
    }
  }
  return HTS_LIVE_OK;
}

/* Sets MARKS[FROM..TO), unless MARKS is NULL. */
static void words_mark(hts_boolean *marks, int from, int to) {
  for (; marks != NULL && from < to; from++)
    marks[from] = HTS_TRUE;
}

/* hts_check_argv(), unless MARKS is not NULL: then the walk sets MARKS[i] for
   each word i of an option danger_mark() marks or the command line refuses,
   with the values it takes, and goes on to the end. A login bundle is marked
   too when a proxy or an extra header is on the line. */
static hts_live_result check_argv_all(int argc, const char *const *argv,
                                      int *bad_index, hts_boolean *marks) {
  char **words;
  hts_boolean *bundled = NULL;
  hts_boolean exposed = HTS_FALSE;
  hts_live_result r = HTS_LIVE_OK;
  int bad = -1, na;

  if (bad_index != NULL)
    *bad_index = -1;
  if (argc < 1 || argv == NULL)
    return HTS_LIVE_UNKNOWN;
  for (na = 0; na < argc; na++) {
    if (argv[na] == NULL) {
      if (bad_index != NULL)
        *bad_index = na;
      return HTS_LIVE_UNKNOWN;
    }
  }
  /* the command line refuses a long word before anything else */
  for (na = 0; na < argc; na++) {
    if (strlen(argv[na]) >= HTS_CDLMAXSIZE) {
      if (bad_index != NULL)
        *bad_index = na;
      return HTS_LIVE_BAD_VALUE;
    }
  }
  if ((words = calloct((size_t) argc, sizeof(*words))) == NULL ||
      (marks != NULL &&
       (bundled = calloct((size_t) argc, sizeof(*bundled))) == NULL)) {
    freet(words);
    words_mark(marks, 1, argc);
    return HTS_LIVE_BAD_VALUE;
  }
  for (na = 0; na < argc && r == HTS_LIVE_OK; na++) {
    if ((words[na] = strdupt(argv[na])) == NULL)
      r = HTS_LIVE_BAD_VALUE;
    else if (na > 0)
      cmdl_clean_word(words[na]);
  }
  if (r != HTS_LIVE_OK)
    words_mark(marks, 1, argc);
  for (na = 1; na < argc && r == HTS_LIVE_OK;) {
    check_danger danger = {HTS_FALSE, HTS_FALSE, HTS_FALSE};

    bad = na;
    r = check_argv_word(argc, words, &na, marks != NULL ? &danger : NULL);
    exposed = exposed || danger.exposes;
    if (marks != NULL && (danger.danger || r != HTS_LIVE_OK)) {
      na = hts_max_int(na, bad + 1);
      words_mark(marks, bad, na);
      r = HTS_LIVE_OK;
    } else if (danger.bundle)
      words_mark(bundled, bad, na);
  }
  /* the proxy or the header would see the login bundle */
  for (na = 0; exposed && marks != NULL && na < argc; na++)
    if (bundled[na])
      marks[na] = HTS_TRUE;
  freet(bundled);
  if (r == HTS_LIVE_OK)
    bad = -1;
  if (bad_index != NULL)
    *bad_index = bad;
  for (na = 0; na < argc; na++)
    freet(words[na]);
  freet(words);
  return r;
}

HTSEXT_API hts_live_result hts_check_argv(int argc, char **argv,
                                          int *bad_index) {
  return check_argv_all(argc, (const char *const *) argv, bad_index, NULL);
}

HTSEXT_API hts_boolean hts_words_dangerous(int n, const char *const *words,
                                           hts_boolean *marks) {
  const char **argv;
  hts_boolean *walk;
  hts_boolean any = HTS_FALSE;
  int *from;
  int i, k = 1;

  if (n < 0)
    return HTS_TRUE;
  for (i = 0; marks != NULL && i < n; i++)
    marks[i] = HTS_FALSE;
  if (n == 0)
    return HTS_FALSE;
  /* fail closed: every word goes */
  if (words == NULL || n == INT_MAX) {
    words_mark(marks, 0, n);
    return HTS_TRUE;
  }
  argv = calloct((size_t) n + 1, sizeof(*argv));
  walk = calloct((size_t) n + 1, sizeof(*walk));
  from = calloct((size_t) n + 1, sizeof(*from));
  if (argv == NULL || walk == NULL || from == NULL) {
    freet(argv);
    freet(walk);
    freet(from);
    words_mark(marks, 0, n);
    return HTS_TRUE;
  }
  /* a word the command line refuses outright goes alone, the rest is walked */
  argv[0] = "httrack";
  for (i = 0; i < n; i++) {
    if (words[i] == NULL || strlen(words[i]) >= HTS_CDLMAXSIZE) {
      words_mark(marks, i, i + 1);
      any = HTS_TRUE;
    } else {
      from[k] = i;
      argv[k++] = words[i];
    }
  }
  /* the marks carry the verdict */
  (void) check_argv_all(k, argv, NULL, walk);
  for (i = 1; i < k; i++) {
    if (walk[i]) {
      words_mark(marks, from[i], from[i] + 1);
      any = HTS_TRUE;
    }
  }
  freet(argv);
  freet(walk);
  freet(from);
  return any;
}

/* May the option at NA take a '-' word that optalias_check() put there as its
   parameter? A clustered or quoted spelling may not (#1425). */
static hts_boolean optparam_dash_ok(const cmdl_argv *cmd, int na) {
  return na + 1 < cmd->argc && cmd->param[na + 1];
}

/* Advances *NA to the word after the option, its value. HTS_FALSE after a panic
   with MSG and EXAMPLE (NULL for none) when that word is missing or reads as an
   option. */
static hts_boolean cmdl_take_value(httrackp *opt, const cmdl_argv *cmd, int *na,
                                   const char *msg, const char *example) {
  if (*na + 1 >= cmd->argc ||
      (cmd->argv[*na + 1][0] == '-' && !optparam_dash_ok(cmd, *na))) {
    cmdl_panic(opt, msg);
    if (example != NULL)
      printf("Example: %s\n", example);
    return HTS_FALSE;
  }
  (*na)++;
  return HTS_TRUE;
}

/* Store the --bundle-dir at na in opt and cmd as an absolute path, so doit.log
   finds it from anywhere. HTS_FALSE after a panic. */
static hts_boolean bundle_dir_set(httrackp *opt, cmdl_argv *cmd, int na) {
  const char *const dir = na + 1 < cmd->argc ? cmd->argv[na + 1] : NULL;
  const hts_boolean relative = dir != NULL && dir[0] != '/' && dir[0] != '\\' &&
                               !(dir[0] != '\0' && dir[1] == ':');
  char cwd[HTS_URLMAXSIZE] = "";
  char abs[HTS_URLMAXSIZE];
  char *copy;

  if (dir == NULL || (dir[0] == '-' && !optparam_dash_ok(cmd, na)) ||
      (relative && getcwd(cwd, sizeof(cwd)) == NULL) ||
      !slprintfbuff(abs, sizeof(abs), "%s%s%s", cwd, relative ? "/" : "",
                    dir) ||
      (copy = hts_arena_strdup(&cmd->tokens, abs)) == NULL) {
    cmdl_panic(opt, "Option bundle-dir needs a blank space and a folder");
    return HTS_FALSE;
  }
  cmd->argv[na + 1] = copy;
  StringCopy(opt->bundle_dir, abs);
  return HTS_TRUE;
}

/* Print the headers -#C lists for `url`, read back out of the ZIP cache. */
static void cmdl_print_cache_entry(httrackp *opt, cache_back *cache,
                                   const char *url, int sendb) {
  lien_adrfilsave afs;
  htsblk r;
  char msg[256], cdate[256];

  memset(&afs, 0, sizeof(afs));
  /* the entry name is read back from the cache: list an unparsable or
     unreadable one anyway, since its presence is what -#C is asked about */
  if (ident_url_absolute(url, &afs.af) == -1) {
    fprintf(stdout, "X-URL: %s\r\nX-Cache-Entry-Unreadable: yes\r\n\r\n", url);
    return;
  }
  r = cache_read_ro(opt, cache, afs.af.adr, afs.af.fil, "", hts_buf_none());
  if (r.statuscode == STATUSCODE_INVALID) {
    fprintf(stdout, "X-URL: %s\r\nX-Cache-Entry-Unreadable: yes\r\n\r\n", url);
    freet(r.adr);
    return;
  }

  infostatuscode_sized(HTS_SIZED(msg), r.statuscode);
  time_gmt_rfc822(HTS_BUF(cdate));

  fprintf(stdout, "HTTP/1.1 %d %s\r\n", r.statuscode, r.msg[0] ? r.msg : msg);
  fprintf(stdout, "X-Host: %s\r\n", afs.af.adr);
  fprintf(stdout, "X-File: %s\r\n", afs.af.fil);
  fprintf(stdout, "X-URL: %s\r\n", url);
  if (url_savename(&afs, /*former */ NULL, /*referer_adr */ NULL,
                   /*referer_fil */ NULL, /*opt */ opt, /*sback */ NULL,
                   /*cache */ cache, /*hash */ NULL, /*ptr */ 0,
                   /*numero_passe */ 0, /*mime_type */ NULL) != -1) {
    if (fexist_utf8(afs.save)) {
      fprintf(stdout, "Content-location: %s\r\n", afs.save);
    }
  }
  fprintf(stdout, "Date: %s\r\n", cdate);
  fprintf(stdout, "Server: HTTrack Website Copier/" HTTRACK_VERSION "\r\n");
  if (r.lastmodified[0]) {
    fprintf(stdout, "Last-Modified: %s\r\n", r.lastmodified);
  }
  if (r.etag[0]) {
    fprintf(stdout, "Etag: %s\r\n", r.etag);
  }
  if (r.totalsize >= 0) {
    fprintf(stdout, "Content-Length: " LLintP "\r\n", r.totalsize);
  }
  fprintf(stdout, "X-Content-Length: " LLintP "\r\n",
          (r.size >= 0) ? r.size : (-r.size));
  if (r.contenttype[0]) {
    fprintf(stdout, "Content-Type: %s\r\n", hts_effective_mime(r.contenttype));
  }
  if (r.cdispo[0]) {
    fprintf(stdout, "Content-Disposition: %s\r\n", r.cdispo);
  }
  if (r.contentencoding[0]) {
    fprintf(stdout, "Content-Encoding: %s\r\n", r.contentencoding);
  }
  if (r.is_chunk) {
    fprintf(stdout, "Transfer-Encoding: chunked\r\n");
  }
#if HTS_USEOPENSSL
  if (r.ssl) {
    fprintf(stdout, "X-SSL: yes\r\n");
  }
#endif
  if (r.is_write) {
    fprintf(stdout, "X-Direct-To-Disk: yes\r\n");
  }
  if (r.compressed) {
    fprintf(stdout, "X-Compressed: yes\r\n");
  }
  if (r.notmodified) {
    fprintf(stdout, "X-Not-Modified: yes\r\n");
  }
  if (r.is_chunk) {
    fprintf(stdout, "X-Chunked: yes\r\n");
  }
  fprintf(stdout, "\r\n");
  /* Send the body */
  if (sendb && r.adr) {
    fprintf(stdout, "%s\r\n", r.adr);
  }
  freet(r.adr);
}

/* Feeds the log backstop the passwords of the blank-separated start URLs,
   but not of the +/- filters among them, of the proxy and --why, and the
   secret -%X values. */
static void hts_secret_learn_options(httrackp *opt, const char *urls) {
  const char *u = urls;

  while (*u != '\0') {
    const size_t n = strcspn(u, HTS_BLANKS);
    char word[HTS_URLMAXSIZE * 2];

    // a start URL never exceeds the URL buffers, so a longer word is no URL
    if (n != 0 && *u != '+' && *u != '-' &&
        hts_buf_put_span(HTS_BUF(word), hts_span_at(u, n)))
      hts_secret_add_login(opt, word);
    u += n != 0 ? n : 1;
  }
  hts_secret_add_login(opt, StringBuff(opt->proxy.name));
  hts_secret_add_login(opt, StringBuff(opt->why_url));
  hts_secret_add_headers(opt, StringBuff(opt->headers));
}

/* Rewrites each blank-separated start URL of *url, which holds *url_sz bytes,
   but not the +/- filters, with hts_escape_typed_login(). Returns HTS_FALSE
   when out of memory. */
static hts_boolean hts_escape_start_logins(char **url, size_t *url_sz) {
  char *u = *url;
  const size_t cap = strlen(u) * 3 + 1; // an escape is three bytes
  char *const out = (char *) malloct(cap);
  size_t len = 0;

  if (out == NULL)
    return HTS_FALSE;
  while (*u != '\0') {
    const size_t n = strcspn(u, HTS_BLANKS);

    if (n == 0) {
      out[len++] = *u++;
    } else if (*u == '+' || *u == '-') {
      memcpy(out + len, u, n);
      len += n;
      u += n;
    } else {
      const char c = u[n];

      u[n] = '\0';
      // cap holds three bytes per input byte, so the escape cannot clip
      (void) hts_escape_typed_login(u, hts_buf_at(out + len, cap - len));
      len += strlen(out + len);
      u[n] = c;
      u += n;
    }
  }
  out[len] = '\0';
  freet(*url);
  *url = out;
  *url_sz = cap;
  return HTS_TRUE;
}

/* HTS_TRUE when status accepts --control, else HTS_FALSE with why in the
   error message. */
static hts_boolean control_file_status_ok(httrackp *opt,
                                          hts_control_file_status status) {
  if (status == HTS_CONTROL_FILE_OK)
    return HTS_TRUE;
  hts_buf_printf_clip(HTS_BUF(opt->state._hts_errmsg), "--control: %s %s",
                      StringBuff(opt->control_file),
                      hts_control_file_why(status));
  return HTS_FALSE;
}

/* hts_control_file_check() on --control, if any, before the sandbox plan.
   HTS_FALSE says why in the error message. */
static hts_boolean control_file_usable(httrackp *opt) {
  return StringLength(opt->control_file) == 0 ||
         control_file_status_ok(opt,
                                hts_control_file_check(opt, HTS_FALSE, NULL));
}

/* Which option can --clean-urls not work with? Its name goes in buf, and the
   reason is returned. NULL when there is none. */
static const char *clean_urls_conflict(const httrackp *opt, hts_buf buf) {
  if (opt->savename_type > 0 && opt->savename_type % 100 != 0) {
    hts_buf_printf_clip(buf, "-N%d", opt->savename_type);
    return "its structure drops the URL path";
  }
  if (opt->single_file || opt->mimehtml) {
    (void) !hts_buf_try_cpy(buf, opt->single_file ? "-%Z" : "-%M");
    return "it makes a mirror that works without a web server";
  }
  if (opt->savename_83 == HTS_SAVENAME_83_DOS ||
      opt->savename_83 == HTS_SAVENAME_83_ISO9660) {
    (void) !hts_buf_try_cpy(
        buf, opt->savename_83 == HTS_SAVENAME_83_DOS ? "-L0" : "-L2");
    return "its short names cannot keep a URL's folder names";
  }
  if (opt->savename_delayed == HTS_SAVENAME_DELAYED_NONE) {
    (void) !hts_buf_try_cpy(buf, "-%N0");
    return "a page's type would then be guessed from its URL";
  }
  return NULL;
}

/* How reading hts-cache/doit.log ended. */
typedef enum doit_log_read {
  DOIT_LOG_OK,
  DOIT_LOG_ABSENT,   /**< no file to read */
  DOIT_LOG_TOO_LONG, /**< the line was cut, so it would resume another mirror */
  DOIT_LOG_NO_MEMORY,
} doit_log_read;

/* Split the stored hts-cache/doit.log line into *tokens, which point into
   *line. The caller frees *tokens with freet() and *line with StringFree(),
   whatever the result. */
static doit_log_read read_doit_log(httrackp *opt, String *line, char ***tokens,
                                   int *ntokens) {
  FILE *const fp = FOPEN(hts_logpath(opt, "hts-cache/doit.log"), "rb");
  hts_boolean cut;

  *tokens = NULL;
  *ntokens = 0;
  if (fp == NULL)
    return DOIT_LOG_ABSENT;
  /* a TAB is argument data, since the writer leaves it unquoted */
  cut = hts_readline_alloc(fp, line, HTS_READLINE_ALLOC_MAX, HTS_LINE_DROP_FF);
  fclose(fp);
  if (cut)
    return DOIT_LOG_TOO_LONG;
  /* "" unquotes to empty but is still a real token (#106) */
  *tokens = hts_split_args(StringBuffRW(*line), ntokens,
                           HTS_SPLIT_STRIP_QUOTES | HTS_SPLIT_DROP_EMPTY);
  return *tokens != NULL ? DOIT_LOG_OK : DOIT_LOG_NO_MEMORY;
}

/* Does the stored hts-cache/doit.log hold --clean-urls? HTS_DEFAULT when
   there is none to read. */
static hts_tristate stored_clean_urls(httrackp *opt) {
  String line = STRING_EMPTY;
  hts_tristate found = HTS_DEFAULT;
  char **tokens;
  int ntokens, i;

  if (read_doit_log(opt, &line, &tokens, &ntokens) == DOIT_LOG_OK) {
    found = HTS_FALSE;
    /* doit.log stores the short form */
    for (i = 0; i < ntokens; i++) {
      if (strcmp(tokens[i], "-@U") == 0)
        found = HTS_TRUE;
    }
  }
  freet(tokens);
  StringFree(line);
  return found;
}

/* The caller frees x_cmd and *url, the start URLs, on every return. */
static int hts_main_run(int argc, char **argv, httrackp *opt, cmdl_argv *x_cmd,
                        char **url) {
  int argv_url = -1;          // 0: use the cache and doit.log
  /* the stored doit.log's --clean-urls differs from this run's */
  hts_boolean clean_urls_switched = HTS_FALSE;
  char *argv_firsturl = NULL; // names the project by default
  size_t url_sz = 65535;

  /* 0, HTS_EXIT_MIRROR_ABORTED or HTS_EXIT_WARC_INCOMPLETE */
  int exit_code = 0;

  // the parametres
  int httrack_logmode = 3;      // ONE log file

  if (!ensure_url_capacity(opt, url, &url_sz, 65536))
    return -1;
  /* a library caller may run twice on one opt */
  hts_bundle_free(opt);
  StringCopy(opt->bundle_dir, "");

  // Create options
  _DEBUG_HEAD = 0;              // pas de debuggage en têtes

  /* command max-size check (3.43 ; 3.42-4) */
  {
    int i;

    for(i = 0; i < argc; i++) {
      if (strlen(argv[i]) >= HTS_CDLMAXSIZE) {
        cmdl_panic(opt, "argument too long");
        return -1;
      }
    }
  }

  /* Init root dir */
  hts_rootdir(argv[0]);

#ifdef _WIN32
#else
  /* Terminal is a tty, may ask questions and display funny information */
  if (hts_stdout_isterminal()) {
    opt->quiet = HTS_FALSE;
    opt->verbosedisplay = HTS_VERBOSE_SIMPLE;
  }
  /* Not a tty, no stdin input or funny output! */
  else {
    opt->quiet = HTS_TRUE;
    opt->verbosedisplay = HTS_VERBOSE_NONE;
  }
#endif

  // Data directory holding the HTML templates
  {
    char datadir[HTS_URLMAXSIZE * 2];
    char selfbuff[HTS_URLMAXSIZE * 2];
    const char *self = hts_self_path(HTS_BUF(selfbuff));

#ifdef HTS_HTTRACKDIR
    const char *const builtin = HTS_HTTRACKDIR;
#else
    const char *const builtin = "";
#endif

    if (self == NULL && argc > 0) {
      self = argv[0];
    }
    hts_resolve_datadir(HTS_BUF(datadir), self, builtin);
    StringCopy(opt->path_bin, datadir);
  }

  /* filter CR, LF, TAB.. */
  {
    int na;

    for (na = 1; na < argc; na++)
      cmdl_clean_word(argv[na]);
  }

  /* create the token block for the transformed command line */
  if (!cmdl_init(x_cmd, argc)) {
    cmdl_panic(opt, "Error, not enough memory");
    return -1;
  }

  /* Create new argc/argv, replace alias, count URLs, treat -h, -q, -i */
  {
    char BIGSTK _tmp_argv[2][HTS_CDLMAXSIZE];
    char BIGSTK tmp_error[HTS_CDLMAXSIZE];
    char *tmp_argv[2];
    int tmp_argc;
    int na;

    tmp_argv[0] = _tmp_argv[0];
    tmp_argv[1] = _tmp_argv[1];
    //
    argv_url = 0;               /* pour comptage */
    //
    if (!cmdl_add(x_cmd, argv[0])) {
      cmdl_panic(opt, "Error, not enough memory");
      return -1;
    }
    na = 1;                     /* commencer après nom_prg */
    while(na < argc) {
      int result = 1;

      tmp_argv[0][0] = tmp_argv[1][0] = '\0';

      /* Vérifier argv[] non vide */
      if (strnotempty(argv[na])) {

        /* Resolve an option alias, if any */
        result = optalias_check(argc, (const char *const *) argv, na, &tmp_argc,
                                (char **) tmp_argv, sizeof(_tmp_argv[0]),
                                HTS_BUF(tmp_error));
        if (!result) {
          cmdl_panic(opt, tmp_error);
          return -1;
        }
        /* an option that parsed, but not as asked (a --wide-/--tiny- prefix
           the alias cannot carry) */
        if (tmp_error[0] != '\0')
          fprintf(stderr, "* %s\n", tmp_error);

        /* Copier */
        if (!cmdl_add(x_cmd, tmp_argv[0]) ||
            (tmp_argc > 1 && !cmdl_add(x_cmd, tmp_argv[1]))) {
          cmdl_panic(opt, "Error, not enough memory");
          return -1;
        }
        if (tmp_argc > 1)
          cmdl_mark_param(x_cmd, x_cmd->argc - 1);

        /* Compter URLs et détecter -i,-q.. */
        if (tmp_argc == 1) {    /* pas -P & co */
          if (!hts_rule_would_be_read_as_opt(tmp_argv[0])) { /* not -c0 & co */
            cmdl_count_url(&argv_url);
            if (!argv_firsturl)
              argv_firsturl = x_cmd->argv[x_cmd->argc - 1];
          } else {
            if (strcmp(tmp_argv[0], "-h") == 0) {
              help(argv[0], !opt->quiet);
              return 0;
            } else if (strcmp(tmp_argv[0], "-#h") == 0) {
              printf("HTTrack version " HTTRACK_VERSION "%s\n",
                     hts_get_version_info(opt));
              return 0;
            } else {
              if (strncmp(tmp_argv[0], "--", 2)) { /* not a long option */
                if (cmdl_shortopt_has(tmp_argv[0], 'q'))
                  opt->quiet = HTS_TRUE; // never ask questions (nohup)
                if (cmdl_shortopt_has(tmp_argv[0], 'i')) { // doit.log!
                  argv_url = -1;
                  opt->quiet = HTS_TRUE;
                }
                if (optreal_find(tmp_argv[0]) < 0) {
                  const int taken = cmdl_cluster_params(
                      x_cmd, tmp_argv[0], argc, argv, na + result, &argv_url);

                  if (taken < 0) {
                    cmdl_panic(opt, "Error, not enough memory");
                    return -1;
                  }
                  result += taken;
                }
              } else if (strcmp(tmp_argv[0] + 2, "quiet") == 0) {
                opt->quiet = HTS_TRUE; // never prompt, for example under nohup
              } else if (strcmp(tmp_argv[0] + 2, "continue") == 0) {
                argv_url = -1;  /* forcer */
                opt->quiet = HTS_TRUE;
              }
            }
          }
        } else if (tmp_argc == 2) {
          if ((strcmp(tmp_argv[0], "-%L") == 0)) // URL list
            cmdl_count_url(&argv_url);
        }
      }

      na += result;
    }
    if (argv_url < 0)
      argv_url = 0;

    /* Nouveaux argc et argv */
    argv = x_cmd->argv;
    argc = x_cmd->argc;
  }
  /* typed words only, so a project's doit.log or rc file cannot grant it */
  if (!cmdl_root_allowed(opt, x_cmd))
    return -1;
  argc = x_cmd->argc; /* without --allow-root */

  // Option O and includerc
  {
    int loops = 0;

    while (loops < 2) {
      int na;

      for(na = 1; na < argc; na++) {

        /* another option's value is not an option (--user-agent -Oz) */
        if (hts_rule_would_be_read_as_opt(argv[na]) &&
            !x_cmd->param[na]) { // option
          const char *const word = argv[na];
          char name[8];
          size_t at = 1;
          int next = na + 1;
          int value;

          /* the word the parse loop gives -O, past -P's in -PO */
          while (cmdl_cluster_step(word, &at, HTS_BUF(name), argc, argv,
                                   x_cmd->param, &next, &value)) {
            if (strcmp(name, "-O") == 0) {
              if (value < 0) {
                cmdl_panic(opt, "Option O needs to be followed by a blank "
                                "space, and a path (or path,path)");
                printf("Example: -O /binary/\n");
                printf("Example: -O /binary/,/log/\n");
                return -1;
              } else {
                int i /*, j */ ;
                int inQuote;
                String *path;
                hts_boolean one_path = HTS_FALSE;

                if (word[at] == '1') /* only 1 arg */
                  one_path = HTS_TRUE;
                StringClear(opt->path_html);
                StringClear(opt->path_log);
                for (i = 0 /*, j = 0 */, inQuote = 0, path = &opt->path_html;
                     argv[value][i] != 0; i++) {
                  /* a plain -O strips quotes, which group a comma */
                  if (!one_path && argv[value][i] == '"') {
                    inQuote = !inQuote;
                  } else if (!inQuote && !one_path && argv[value][i] == ',') {
                    path = &opt->path_log;
                  } else {
                    StringAddchar(*path, argv[value][i]);
                  }
                }
                if (StringLength(opt->path_log) == 0) {
                  StringCopyS(opt->path_log, opt->path_html);
                }

                check_path(&opt->path_log, argv_firsturl);
                if (check_path(&opt->path_html, argv_firsturl)) {
                  opt->dir_topindex = HTS_TRUE; // rebuilt top index
                }
              }
            }
          }

        } // arg

      }                         // for

      // path_html is already UTF-8 (argv is UTF-8 on Windows via
      // hts_argv_utf8), so no re-encoding.
      StringCopyN(opt->path_html_utf8, StringBuff(opt->path_html),
                  StringLength(opt->path_html));
      /* url_savename() would abort on the first long name under it */
      if (StringLength(opt->path_html_utf8) >= HTS_SAVENAME_CAP) {
        char msg[256];

        snprintf(msg, sizeof(msg),
                 "Error, the mirror path is too long (%d bytes, at most %d)",
                 /* not counting the slash check_path() appended */
                 (int) StringLength(opt->path_html_utf8) - 1,
                 HTS_SAVENAME_CAP - 2);
        cmdl_panic(opt, msg);
        return -1;
      }

      /* if doit.log exists, or if new URL(s) defined, 
         then DO NOT load standard config files */
      /* (config files are added in doit.log) */
      /* recreate a doit.log (no old doit.log or new URLs (and parameters)) */
      if ((strnotempty(StringBuff(opt->path_log)))
          || (strnotempty(StringBuff(opt->path_html))))
        loops++;                // do not loop once again and do not include rc file (O option exists)
      else {
        /* Pass 2 only looks for an -O the rc file gave, so read it once. */
        if (loops == 0 &&
            ((!fexist_utf8(hts_logpath(opt, "hts-cache/doit.log"))) ||
             (argv_url > 0))) {
          /* first rc file that exists wins */
          const hts_buf rcbuf = OPT_GET_HTS_BUF(opt);
          cmdl_file_result res =
              optinclude_file(hts_logpath(opt, HTS_HTTRACKRC), x_cmd);

          if (res == CMDL_FILE_MISSING)
            res = optinclude_file(HTS_HTTRACKRC, x_cmd);
          /* $HOME is not ours to bound, so a long one skips this rc */
          if (res == CMDL_FILE_MISSING &&
              hts_fpath_join(rcbuf, hts_gethome(), "/" HTS_HTTRACKRC))
            res = optinclude_file(rcbuf.p, x_cmd);
#ifdef HTS_HTTRACKCNF
          if (res == CMDL_FILE_MISSING)
            res = optinclude_file(HTS_HTTRACKCNF, x_cmd);
#endif
          if (res == CMDL_FILE_NOMEM) {
            cmdl_panic(opt, "Error, not enough memory");
            return -1;
          }
          /* the array may have been grown and moved */
          argv = x_cmd->argv;
          argc = x_cmd->argc;
        } else
          loops++;              // do not loop once again
      }

      loops++;
    } // while

  }                             // traiter -O

  /* load doit.log and insert in current command line */
  if (fexist_utf8(hts_logpath(opt, "hts-cache/doit.log")) && (argv_url <= 0)) {
    String buff = STRING_EMPTY;
    char **tokens;
    int ntokens;
    const doit_log_read got = read_doit_log(opt, &buff, &tokens, &ntokens);

    if (got == DOIT_LOG_TOO_LONG) {
      StringFree(buff);
      cmdl_panic(opt, "Error, hts-cache/doit.log is too long to resume "
                      "the mirror");
      return -1;
    }
    if (got != DOIT_LOG_ABSENT) {
      int insert_after = 1; /* insert after the program name */
      int i;
      hts_boolean ok;

      for (i = 0; tokens != NULL && i < ntokens; i++) {
        /* inserted in order, after the program name */
        if (!cmdl_ins(x_cmd, tokens[i], insert_after))
          break;
        /* this engine wrote the line and parsed it once already */
        cmdl_mark_param(x_cmd, insert_after);
        insert_after++;
      }
      ok = tokens != NULL && i == ntokens;
      freet(tokens);
      StringFree(buff);
      if (!ok) {
        cmdl_panic(opt, "Error, not enough memory");
        return -1;
      }
      /* the array may have been grown and moved */
      argv = x_cmd->argv;
      argc = x_cmd->argc;
    }
  }

  /* Must run before the tree is created. */
  opt->html_tree_new = hts_path_absent(StringBuff(opt->path_html));

  // No new cache but an old one? promote it
  hts_cache_reconcile(opt, CACHE_RECONCILE_PROMOTE);

  /* Interrupted mirror over a pre-3.31 (2003) cache: cache_init() refuses that
     .dat/.ndx pair, so say so rather than send the user restoring it. */
  if (!opt->quiet) {
    if (fexist_utf8(hts_logpath(opt, "hts-in_progress.lock"))) {
      if ((fexist_utf8(hts_logpath(opt, "hts-cache/old.dat"))) &&
          (fexist_utf8(hts_logpath(opt, "hts-cache/old.ndx")))) {
        if (opt->log != NULL) {
          fprintf(opt->log, "Warning!\n");
          fprintf(opt->log,
                  "An aborted mirror has been detected, over a cache this "
                  "version can no longer read: hts-cache/old.dat and old.ndx "
                  "are the pre-3.31 format, dropped in 2003.\n");
          fprintf(opt->log,
                  "Restart HTTrack with --continue (-iC1) to go on; the site "
                  "will be mirrored again from scratch.\n");
        }
        return 0;
      }
    }
  }
  // remplacer "macros" comme --spider
  // permet de lancer httrack sans a avoir à se rappeler de syntaxes comme
  // p0C0I0Qc32 ..
  {
    int i;

    /* case-sensitive, as the option names the parse loop reads */
    for (i = 1; i < argc; i = cmdl_next_unit(x_cmd, i)) {
      if (argv[i][0] == '-') {
        if (argv[i][1] == '-') {        // --xxx
          if (strcmp(argv[i] + 2, "clean") == 0 ||
              strcmp(argv[i] + 2, "tide") == 0) {
            argv[i][1] = '\0';
            {
              static const char *const log_names[] = {
                  "hts-log.txt",           "hts-err.txt",
                  "hts-cache/new.zip",     "hts-cache/old.zip",
                  "hts-cache/new.dat",     "hts-cache/new.ndx",
                  "hts-cache/old.dat",     "hts-cache/old.ndx",
                  "hts-cache/new.lst",     "hts-cache/old.lst",
                  "hts-cache/new.txt",     "hts-cache/old.txt",
                  "hts-cache/damaged.zip", "hts-cache/damaged.lst",
                  "hts-cache/damaged.txt", "hts-cache/readme.txt",
                  "hts-cache/repair.zip",  "hts-cache/doit.log",
                  "hts-in_progress.lock"};
              size_t i;

              unlink_if_exists(opt, StringBuff(opt->path_html), "index.html");
              for (i = 0; i < sizeof(log_names) / sizeof(log_names[0]); i++)
                unlink_if_exists(opt, StringBuff(opt->path_log), log_names[i]);
            }
            purge_ref_dir(opt);
            RMDIR(hts_logpath(opt, "hts-cache"));
            //
          } else if (strcmp(argv[i] + 2, "catchurl") == 0) {
            /* capture a URL through a temporary proxy */
            argv_url = 1; // the URL arguments must still be passed on
            /* argv[i] is "--catchurl"; "#P" fits after its first char */
            strlcpybuff(argv[i] + 1, "#P", strlen(argv[i] + 1) + 1);
            //
          } else if (strcmp(argv[i] + 2, "updatehttrack") == 0) {
            /* Never implemented anywhere, and refusing it stops the untouched
               string being re-walked as the cluster -u -p -d -a -t -e -h, whose
               h exits 0 with an empty mirror. */
            char s[HTS_CDLMAXSIZE + 256];

            slprintfbuff_clip(s, sizeof(s), "%s is not implemented", argv[i]);
            cmdl_panic(opt, s);
            return -1;
          } else if (strcmp(argv[i] + 2, "bundle-dir") == 0) {
            /* the option parser reads it */
          }
          //
          else {
            char s[HTS_CDLMAXSIZE + 256];

            slprintfbuff_clip(s, sizeof(s), "%s not recognized", argv[i]);
            cmdl_panic(opt, s);
            return -1;
          }
        }
      }
    }
  }

  /* Engine self-tests: -#test lists them, -#test=NAME [args] runs one. Handled
     here, ahead of the no-URL usage gate below, so they need no dummy URL. */
  {
    int k;

    for (k = 1; k < argc; k = cmdl_next_unit(x_cmd, k)) {
      const char *const a = argv[k];

      if (a[0] == '-' && a[1] == '#' && strncmp(a + 2, "test", 4) == 0 &&
          (a[6] == '\0' || a[6] == '=')) {
#ifdef HTS_NO_SELFTEST
        const int code = 1;

        fprintf(stderr, "httrack: this build has no engine self-tests "
                        "(built with HTS_NO_SELFTEST)\n");
#else
        const char *const name = a[6] == '=' ? a + 7 : NULL;
        const int code = hts_selftest(opt, name, argc - (k + 1), &argv[k + 1]);
#endif

        return code;
      }
    }
  }

  /* -#c[=KIND]: crash on purpose, to test crash handlers only (see
     htscrashtest.h). Handled here so it needs no dummy URL either. */
#ifdef HTS_CRASH_TEST
  {
    int k;

    for (k = 1; k < argc; k = cmdl_next_unit(x_cmd, k)) {
      const char *const a = argv[k];

      if (a[0] == '-' && a[1] == '#' && a[2] == 'c' &&
          (a[3] == '\0' || a[3] == '=')) {
        const hts_crash_test_result done =
            hts_crash_test(a[3] == '=' ? a + 4 : NULL);

        if (done == HTS_CRASH_UNKNOWN) {
          char s[256];

          snprintf(s, sizeof(s), "Option #c expects one of: %s",
                   hts_crash_test_kinds());
          cmdl_panic(opt, s);
          return -1;
        }
        if (done == HTS_CRASH_RAN) {
          return -1;
        }
        /* Armed: the fault waits for a worker, so the mirror has to run. The
           option parser below takes the argument again, and skips it. */
        break;
      }
    }
  }
#endif

  // Pas d'URL
  if (argv_url == 0) {
    /* A previous cache exists: rename it. */
    if (fexist_utf8(hts_logpath(opt, "hts-cache/new.zip")) ||
        (fexist_utf8(hts_logpath(opt, "hts-cache/new.dat")) &&
         fexist_utf8(hts_logpath(opt, "hts-cache/new.ndx")))) {
      /* A cache is present. */
      if (fexist_utf8(hts_logpath(opt, "hts-cache/doit.log"))) {
        if (x_cmd->tokens.chunks != NULL) {
          int m;

          // mode 1: valid cache (lock file exists), 2: cache to check
          if (fexist_utf8(hts_logpath(opt, "hts-in_progress.lock"))) {
            m = 1;
          } else {
            m = 2;
          }
          opt->cache = m;

          if (opt->quiet == 0) {        // sinon on continue automatiquement
            HT_REQUEST_START;
            ht_print(opt,
                     "A cache (hts-cache/) has been found in the directory ");
            ht_print(opt, StringBuff(opt->path_log));
            ht_print(opt, LF);
            if (m == 1) {
              ht_print(opt, "That means that a transfer has been aborted" LF);
              ht_print(opt, "OK to Continue ");
            } else {
              ht_print(
                  opt,
                  "That means you can update faster the remote site(s)" LF);
              ht_print(opt, "OK to Update ");
            }
            ht_print(opt, "httrack");
            cmdl_print_args(opt, x_cmd);
            ht_print(opt, "?" LF);
            HT_REQUEST_END;
            if (!ask_continue(opt)) {
              return 0;
            }
          }

        } else {
          cmdl_panic(opt, "Error, not enough memory");
          return -1;
        }
      } else { // log existe pas
        cmdl_panic(opt, "A cache has been found, but no command line");
        printf("Please launch httrack with proper parameters to reuse the "
               "cache\n");
        return -1;
      }

    } else { // no URL given and no cache to resume
      cmdl_panic(opt, "No URL to mirror, and no cache to resume from");
      if (opt->quiet) {
        help(argv[0], !opt->quiet);
        return -1;
      } else {
        help_wizard(opt);
        return -1;
      }
      return 0;
    }
  } else {                      // plus de 2 paramètres
    // Does a lock file exist?
    if (fexist_utf8(hts_logpath(opt, "hts-in_progress.lock"))) {

      opt->cache = HTS_CACHE_PRIORITY; // cache prioritaire
      if (opt->quiet == 0) {
        if ((fexist_utf8(hts_logpath(opt, "hts-cache/new.zip"))) ||
            (fexist_utf8(hts_logpath(opt, "hts-cache/new.dat")) &&
             fexist_utf8(hts_logpath(opt, "hts-cache/new.ndx")))) {
          HT_REQUEST_START;
          ht_print(opt, "There is a lock-file in the directory ");
          ht_print(opt, StringBuff(opt->path_log));
          ht_print(opt,
                   LF "That means that a mirror has not been terminated" LF);
          ht_print(opt, "Be sure you call httrack with proper parameters" LF);
          ht_print(opt,
                   "(The cache allows you to restart faster the transfer)" LF);
          HT_REQUEST_END;
          if (!ask_continue(opt)) {
            return 0;
          }
        }
      }
    } else if (fexist_utf8(hts_optpath(opt, StringBuff(opt->path_html),
                                       "index.html"))) {
      opt->cache = HTS_CACHE_TEST_UPDATE;
      if (opt->quiet == 0) {
        if ((fexist_utf8(hts_logpath(opt, "hts-cache/new.zip"))) ||
            (fexist_utf8(hts_logpath(opt, "hts-cache/new.dat")) &&
             fexist_utf8(hts_logpath(opt, "hts-cache/new.ndx")))) {
          HT_REQUEST_START;
          ht_print(opt, "There is an index.html and a hts-cache folder in the "
                        "directory ");
          ht_print(opt, StringBuff(opt->path_log));
          ht_print(opt, LF "A site may have been mirrored here, that could "
                           "mean that you want to update it" LF);
          ht_print(opt, "Be sure parameters are ok" LF);
          HT_REQUEST_END;
          if (!ask_continue(opt)) {
            return 0;
          }
        } else {
          HT_REQUEST_START;
          ht_print(opt, "There is an index.html in the directory ");
          ht_print(opt, StringBuff(opt->path_log));
          ht_print(opt, " but no cache" LF);
          ht_print(opt, "A site may have been mirrored here, and erased.." LF);
          ht_print(opt, "Be sure parameters are ok" LF);
          HT_REQUEST_END;
          if (!ask_continue(opt)) {
            return 0;
          }
        }
      }
    }
  }

  // Treat parameters
  // Traiter les paramètres
  {
    char *com;
    int na;
    int prev_opt = 0;

    /* the flags below are indexed with argv, which still aliases x_cmd */
    assertf(argv == x_cmd->argv && argc == x_cmd->argc);

    for(na = 1; na < argc; na++) {
      /* the tokens the loop stepped over were the previous option's */
      if (prev_opt != 0)
        x_cmd->span[prev_opt] = na - prev_opt;
      prev_opt = hts_rule_would_be_read_as_opt(argv[na]) ? na : 0;

      if (strcmp(argv[na], "--bundle-dir") == 0) {
        if (!bundle_dir_set(opt, x_cmd, na)) {
          return -1;
        }
        na++;
        continue;
      }
      if (hts_rule_would_be_read_as_opt(argv[na])) { // option
        const cmdl_at at = {opt, &com, argv, &na};

        com = argv[na] + 1;
        while(*com) {
          switch (*com) {
          case ' ':
          case 9:
          case '-':
          case '\0':
            break;
            //
          case 'h':
            help(argv[0], 0);
            return 0;           // déja fait normalement
            //
          case 'g':            // récupérer un (ou plusieurs) fichiers isolés
            opt->wizard = HTS_WIZARD_AUTO;
            opt->cache = HTS_CACHE_NONE; // ni de cache
            opt->makeindex = HTS_FALSE;  // no index either
            httrack_logmode = 1;        // erreurs à l'écran
            opt->savename_type = 1003;  // mettre dans le répertoire courant
            opt->depth = 0;     // ne pas explorer la page
            opt->accept_cookie = HTS_FALSE; // no cookies
            opt->robots = HTS_ROBOTS_NEVER; // pas de robots
            break;
          case 'w':
            opt->wizard = HTS_WIZARD_AUTO;
            opt->travel = HTS_TRAVEL_SAME_ADDRESS;
            opt->seeker = HTS_SEEKER_DOWN;
            break;
          case 'W':
            opt->wizard = HTS_WIZARD_ASK; // Wizard-Help (pose des questions)
            opt->travel = HTS_TRAVEL_SAME_ADDRESS;
            opt->seeker = HTS_SEEKER_DOWN;
            break;
          case 'r':            // n'est plus le recurse get bestial mais wizard itou!
            if (hts_isdigit((unsigned char) *(com + 1))) {
              // One short of INT_MAX, as the seed is queued at depth + 1.
              if (!glued_int(&at, &opt->depth, INT_MAX - 1))
                return -1;
            } else
              opt->depth = 3;
            break;
            //
            // note: les tests opt->depth sont pour éviter de faire
            // un miroir du web (:-O) accidentelement ;-)
          case 'a':            /*if (opt->depth==9999) opt->depth=3; */
            opt->travel =
                HTS_TRAVEL_SAME_ADDRESS + (opt->travel & HTS_TRAVEL_TEST_ALL);
            break;
          case 'd':            /*if (opt->depth==9999) opt->depth=3; */
            opt->travel =
                HTS_TRAVEL_SAME_DOMAIN + (opt->travel & HTS_TRAVEL_TEST_ALL);
            break;
          case 'l':            /*if (opt->depth==9999) opt->depth=3; */
            opt->travel =
                HTS_TRAVEL_SAME_TLD + (opt->travel & HTS_TRAVEL_TEST_ALL);
            break;
          case 'e':            /*if (opt->depth==9999) opt->depth=3; */
            opt->travel =
                HTS_TRAVEL_EVERYWHERE + (opt->travel & HTS_TRAVEL_TEST_ALL);
            break;
          case 't':
            opt->travel |= HTS_TRAVEL_TEST_ALL;
            break;
          case 'n':
            opt->nearlink = HTS_TRUE;
            break;
          case 'x':
            opt->external = HTS_TRUE;
            break;
            //
          case 'U':
            opt->seeker = HTS_SEEKER_UP;
            break;
          case 'D':
            opt->seeker = HTS_SEEKER_DOWN;
            break;
          case 'S':
            opt->seeker = 0;
            break;
          case 'B':
            opt->seeker = HTS_SEEKER_DOWN | HTS_SEEKER_UP;
            break;
            //
          case 'Y':
            opt->mirror_first_page = HTS_TRUE;
            break;
            //
          case 'q':
          case 'i':
            opt->quiet = HTS_TRUE;
            break;
            //
          case 'Q':
            httrack_logmode = 0;
            opt->debug = LOG_NOTICE;
            break;
          case 'v':
            httrack_logmode = 1;
            break;
          case 'f':
            httrack_logmode = 2;
            if (*(com + 1) == '2')
              httrack_logmode = 3;
            while (hts_isdigit((unsigned char) *(com + 1)))
              com++;
            break;
          case 'K':
            opt->urlmode = HTS_URLMODE_ABSOLUTE;
            if (hts_isdigit((unsigned char) *(com + 1))) {
              readGluedEnum(&at, opt->urlmode, HTS_URLMODE_TRANSPARENT_PROXY);
              if (opt->urlmode == HTS_URLMODE_ABSOLUTE) { // in fact K0 ==> K2
                // and K ==> K0
                opt->urlmode = HTS_URLMODE_RELATIVE;
              }
            }
            break;
          case 'c':
            if (hts_isdigit((unsigned char) *(com + 1))) {
              if (!glued_int(&at, &opt->maxsoc, INT_MAX))
                return -1;
              opt->maxsoc = hts_max_int(opt->maxsoc, 1); // At least one socket.
            } else
              opt->maxsoc = 4;

            break;
            //
          case 'p':
            if (!glued_int(&at, &opt->getmode, INT_MAX))
              return -1;
            break;
            //        
          case 'G':
            if (!glued_llint(&at, &opt->fragment, INT64_MAX))
              return -1;
            break;
          case 'M':
            if (!glued_llint(&at, &opt->maxsite, INT64_MAX))
              return -1;
            break;
          case 'm':
            // -m,10000 variant
            if (*(com + 1) != ',') {
              if (!glued_llint(&at, &opt->maxfile_nonhtml, INT64_MAX))
                return -1;
            }
            if (*(com + 1) == ',' && hts_isdigit((unsigned char) *(com + 2))) {
              com++;
              if (!glued_llint(&at, &opt->maxfile_html, INT64_MAX))
                return -1;
            } else
              opt->maxfile_html = -1;
            break;
            //
          case 'T':
            if (!glued_int(&at, &opt->timeout, INT_MAX))
              return -1;
            break;
          case 'J':
            if (!glued_int(&at, &opt->rateout, INT_MAX))
              return -1;
            break;
          case 'R':
            if (!glued_int(&at, &opt->retry, INT_MAX))
              return -1;
            break;
          case 'E':
            if (!glued_int(&at, &opt->maxtime, INT_MAX))
              return -1;
            break;
          case 'H':
            if (!glued_int(&at, &opt->hostcontrol, INT_MAX))
              return -1;
            break;
          case 'A':
            if (!glued_int(&at, &opt->maxrate, INT_MAX))
              return -1;
            break;

          case 'j':
            opt->parsejava = HTSPARSE_DEFAULT;
            if (!glued_int(&at, &opt->parsejava, INT_MAX))
              return -1;
            break;
            //
          case 'I':
            opt->makeindex = glued_onoff(&com);
            break;
            //
          case 'X':
            opt->delete_old = glued_onoff(&com);
            break;
            //
          case 'y': // ignored: ^Z always suspends
            (void) glued_onoff(&com);
            break;
            //
          case 'b':
            if (!glued_int(&at, &opt->accept_cookie, HTS_TRUE))
              return -1;
            break;
            //
          case 'N':
            if (cmdl_lone_n(argv[na])) {
              if (!cmdl_take_value(opt, x_cmd, &na,
                                   "Option N needs a number, or needs to be "
                                   "followed by a blank space, and a string",
                                   "-N4")) {
                return -1;
              } else {
                if (!cmdl_value_fits(opt, "-N", argv[na]))
                  return -1;
                StringCopy(opt->savename_userdef, argv[na]);
                if (StringLength(opt->savename_userdef) > 0)
                  opt->savename_type = -1;      // userdef!
                else
                  opt->savename_type = 0;       // -N "" : par défaut
              }
            } else {
              /* A glued run is a preset, never userdef, because sscanf("%d")
                 past INT_MAX differs between LP64 and ILP32. */
              const char *digits = com + 1;
              int ndigits;

              for (ndigits = 0; hts_isdigit((unsigned char) *(com + 1));
                   ndigits++)
                com++;
              if (ndigits > 0)
                opt->savename_type =
                    optalias_digits_fit(hts_span_at(digits, ndigits))
                        ? atoi(digits)
                        : 0;
            }
            break;
          case 'L': {
            /* L1 is the starred default, and what a bare -L selects; a run
               too long to convert lands there too. */
            const char *const digits = com + 1;
            int ndigits, level = 1;

            for (ndigits = 0; hts_isdigit((unsigned char) *(com + 1));
                 ndigits++)
              com++;
            if (ndigits > 0 &&
                optalias_digits_fit(hts_span_at(digits, ndigits)))
              level = atoi(digits);
            switch (level) {
            case 0: // 8-3 (ISO9660 L1)
              opt->savename_83 = HTS_SAVENAME_83_DOS;
              break;
            case 1:
              opt->savename_83 = HTS_SAVENAME_83_LONG;
              break;
            default: // 2 == ISO9660 (ISO9660 L2)
              opt->savename_83 = HTS_SAVENAME_83_ISO9660;
              break;
            }
          } break;
          case 's':
            if (hts_isdigit((unsigned char) *(com + 1))) {
              readGluedEnum(&at, opt->robots, HTS_ROBOTS_ALWAYS_STRICT);
            } else
              opt->robots = HTS_ROBOTS_SOMETIMES;
            break;
          case 'o':
            if (!glued_int(&at, &opt->errpage, HTS_TRUE))
              return -1;
            break;
          case 'u':
            if (!glued_int(&at, &opt->check_type, 2))
              return -1;
            break;
            //
          case 'C':
            if (hts_isdigit((unsigned char) *(com + 1))) {
              readGluedEnum(&at, opt->cache, HTS_CACHE_TEST_UPDATE);
            } else
              opt->cache = HTS_CACHE_PRIORITY;
            break;
          case 'k':
            opt->all_in_cache = 1;
            break;
            //
          case 'z':
            if (opt->debug > LOG_INFO) {
              opt->debug = LOG_DEBUG;  /* -Zz */
            } else {
              opt->debug = LOG_INFO;
            }
            break;              // petit debug
          case 'Z':
            if (opt->debug >= LOG_DEBUG) {
              opt->debug = LOG_TRACE;  /* -Zz */
            } else {
              opt->debug = LOG_DEBUG;
            }
            break;              // GROS debug
            //
          case '&':
          case '%':{           // deuxième jeu d'options
              com++;
              switch (*com) {
              case 'M':
                opt->mimehtml = glued_onoff(&com);
                if (opt->mimehtml && opt->single_file) {
                  cmdl_panic(
                      opt,
                      "-%M and --single-file are two ways to make one "
                      "self-contained file, so pick one: MIME (-%M) carries "
                      "text parts without the base64 tax and stores a shared "
                      "asset once; single-file HTML opens anywhere by "
                      "double-click.");
                  return -1;
                }
                break;
              case 'k':
                opt->nokeepalive = !glued_onoff(&com);
                break;
              case 'x':
                opt->passprivacy = glued_onoff(&com);
                break;          // No passwords in html files
              case 'q':
                opt->includequery = glued_onoff(&com);
                break;          // No passwords in html files
              case 'Q':
                opt->browser_headers = glued_onoff(&com);
                break;
              case 'I':
                opt->kindex = HTS_KINDEX_TEXT;
                if (hts_isdigit((unsigned char) *(com + 1))) {
                  readGluedEnum(&at, opt->kindex, HTS_KINDEX_HTML);
                }
                break;          // Keyword Index
              case 'c': {
                /* GUIs pass this field as typed, so a bad one only warns */
                const char *const val = com + 1;
                double v;
                const size_t span = optrate_read(val, &v);

                if (v < 0) {
                  fprintf(stderr,
                          "* Warning: connection-per-second rate \"%s\" "
                          "ignored\n",
                          val);
                } else if (v > 0 && v < 1e-6) {
                  fprintf(stderr,
                          "* Warning: connection-per-second rate \"%.*s\" "
                          "raised to 0.000001\n",
                          (int) span, val);
                  opt->maxconn = 1e-6f;
                } else {
                  opt->maxconn = (float) v;
                }
                com += span;
              } break;
              case 'e':
                if (!glued_int(&at, &opt->extdepth, INT_MAX))
                  return -1;
                break;
              case 'B':
                opt->tolerant = glued_onoff(&com);
                break;          // HTTP/1.0 notamment
              case 'h':
                opt->http10 = glued_onoff(&com);
                break;          // HTTP/1.0
              case 'z':
                opt->nocompression = glued_onoff(&com);
                break;          // pas de compression
              case 'f':
                opt->ftp_proxy = glued_onoff(&com);
                break;          // proxy http pour ftp
              case 'P':
                opt->parseall = glued_onoff(&com);
                break;          // tout parser
              case 'n':
                opt->norecatch = glued_onoff(&com);
                break;          // ne pas reprendre fichiers effacés localement
              case 's':
                opt->sizehack = glued_onoff(&com);
                break;          // hack sur content-length
              case 'u':
                opt->urlhack = glued_onoff(&com);
                break;          // url hack
              case 'j':         // --keep-www-prefix: keep www.X != X
                opt->no_www_dedup = glued_onoff(&com);
                break;
              case 'o': // --keep-double-slashes: keep //
                opt->no_slash_dedup = glued_onoff(&com);
                break;
              case 'y': // --keep-query-order: keep ?b&a order
                opt->no_query_dedup = glued_onoff(&com);
                break;
              case 'v':
                opt->verbosedisplay = HTS_VERBOSE_FULL;
                if (hts_isdigit((unsigned char) *(com + 1))) {
                  readGluedEnum(&at, opt->verbosedisplay, HTS_VERBOSE_FULL);
                }
                break;
              case 'i':
                opt->dir_topindex = glued_onoff(&com);
                break;
              case 'N':
                opt->savename_delayed = HTS_SAVENAME_DELAYED_HARD;
                if (hts_isdigit((unsigned char) *(com + 1))) {
                  readGluedEnum(&at, opt->savename_delayed,
                                HTS_SAVENAME_DELAYED_HARD);
                }
                break;
              case 'D':
                opt->delayed_cached = glued_onoff(&com);
                break;          // url hack
              case 'T':
                opt->convert_utf8 = glued_onoff(&com);
                break;          // convert to utf-8
              case '!':
                opt->bypass_limits = glued_onoff(&com);
                break;
              case 'w':        // disable specific plugin
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %w needs to be followed by a "
                                     "blank space, and a module name",
                                     "-%w httrack-plugin")) {
                  return -1;
                } else {
                  StringCat(opt->mod_blacklist, argv[na]);
                  StringCat(opt->mod_blacklist, "\n");
                }
                break;

                // preserve: no footer, original links
              case 'p':
                StringClear(opt->footer);
                opt->urlmode = HTS_URLMODE_KEEP_ORIGINAL;
                break;
              case 'L':        // URL list
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %L needs to be followed by a "
                                     "blank space, and a text filename",
                                     "-%L \"mylist.txt\"")) {
                  return -1;
                } else {
                  if (!cmdl_value_fits(opt, "-%L", argv[na]))
                    return -1;
                  StringCopy(opt->filelist, argv[na]);
                }
                break;
              case 'b':        // bind
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %b needs to be followed by a "
                                     "blank space, and a local hostname",
                                     "-%b \"ip4.localhost\"")) {
                  return -1;
                } else {
                  if (!cmdl_value_fits(opt, "-%b", argv[na]))
                    return -1;
                  StringCopy(opt->proxy.bindhost, argv[na]);
                }
                break;
              case 'S':        // Scan Rules list
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %S needs to be followed by a "
                                     "blank space, and a text filename",
                                     "-%S \"myfilterlist.txt\"")) {
                  return -1;
                } else {
                  LLint fz;

                  fz = fsize_utf8(argv[na]);
                  if (fz < 0) {
                    cmdl_panic(opt, "File url list could not be opened");
                    return -1;
                  } else {
                    FILE *fp = FOPEN(argv[na], "rb");

                    if (fp != NULL) {
                      size_t cl = strlen(*url);
                      const size_t fzs = llint_to_size_t(fz);
                      const size_t capa = llint_grow_size_t(cl, fz, 8192);

                      if (capa == (size_t) -1) {
                        fclose(fp);
                        cmdl_panic(opt, "File url list too large");
                        return -1;
                      }
                      if (!ensure_url_capacity(opt, url, &url_sz, capa)) {
                        fclose(fp);
                        return -1;
                      }
                      if (cl > 0) {     /* don't stick! (3.43) */
                        (*url)[cl] = ' ';
                        cl++;
                      }
                      if (!hts_fread_exact(*url + cl, (size_t) fzs, fp)) {
                        fclose(fp);
                        cmdl_panic(opt, "File url list could not be read");
                        return -1;
                      }
                      fclose(fp);
                      (*url)[cl + fzs] = '\0';
                    }
                  }
                }
                break;
              case 'A':        // assume
                if (!cmdl_take_value(
                        opt, x_cmd, &na,
                        "Option %A needs to be followed by a blank space, and "
                        "a filesystemtype=mimetype/mimesubtype parameters",
                        "-%A php3=text/html,asp=text/html")) {
                  return -1;
                } else {
                  // --assume standard
                  if (strcmp(argv[na], "standard") == 0) {
                    StringCopy(opt->mimedefs, "\n");
                    StringCat(opt->mimedefs, HTS_ASSUME_STANDARD);
                    StringCat(opt->mimedefs, "\n");
                  } else {
                    char *a;

                    for(a = argv[na]; *a != '\0'; a++) {
                      if (*a == ';') {  /* next one */
                        StringAddchar(opt->mimedefs, '\n');
                      } else if (*a == ',' || *a == '\n' || *a == '\r'
                                 || *a == '\t') {
                        StringAddchar(opt->mimedefs, ' ');
                      } else {
                        StringAddchar(opt->mimedefs, *a);
                      }
                    }
                    StringAddchar(opt->mimedefs, '\n');
                  }
                }
                break;
                //
              case 'l': // Accept-language
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %l needs to be followed by a "
                                     "blank space, and an ISO language code",
                                     "-%l \"en\"")) {
                  return -1;
                } else {
                  if (!cmdl_value_fits(opt, "-%l", argv[na]))
                    return -1;
                  StringCopy(opt->lang_iso, argv[na]);
                  opt->lang_given = HTS_TRUE;
                }
                break;
                //
              case 'a':  // Accept
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %a needs to be followed by a "
                                     "blank space, and a list of formats",
                                     "-%a \"text/html,*/*;q=0.1\"")) {
                  return -1;
                } else {
                  const int kind = hts_accept_kind_of(argv[na]);

                  if (!cmdl_value_fits(opt, "-%a", argv[na]))
                    return -1;
                  if (kind < 0) {
                    StringCopy(opt->accept, argv[na]);
                    opt->accept_given = HTS_TRUE;
                  } else {
                    if (StringNotEmpty(opt->accept_kinds))
                      StringCat(opt->accept_kinds, "\n");
                    StringCat(opt->accept_kinds, argv[na]);
                  }
                }
                break;
                //
              case 'X':  // HTTP header line
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %X needs to be followed by a "
                                     "blank space, and a raw HTTP header line",
                                     "-%X \"X-Magic: 42\"")) {
                  return -1;
                } else {
                  if (argv[na][0] == '\0') {
                    cmdl_panic(opt, "Empty string given");
                    return -1;
                  }
                  {
                    const char *const why = http_custom_header_warning(
                        StringBuff(opt->headers), argv[na]);

                    // redact a login header as the -%H log does
                    if (why != NULL) {
                      char shown[HTS_URLMAXSIZE * 2];

                      /* one write, so a merged stdout cannot split it */
                      fprintf(stderr, "warning: -%%X %s: %s\n", why,
                              hts_header_shown(opt, argv[na], HTS_BUF(shown)));
                    }
                  }
                  /* A refused line goes in, so the request drops its folds. */
                  if (StringNotEmpty(opt->headers) ||
                      (argv[na][0] != ' ' && argv[na][0] != '\t')) {
                    StringCat(opt->headers, argv[na]);
                    StringCat(opt->headers, "\r\n"); /* separator */
                  }
                }
                break;
                //
              case 'F':        // footer id
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %F needs to be followed by a "
                                     "blank space, and a footer string",
                                     "-%F \"<!-- Mirrored from {addr}{path} by "
                                     "HTTrack Website Copier/"
                                     "{version} " HTTRACK_AFF_AUTHORS
                                     ", {date} -->\"")) {
                  return -1;
                } else {
                  if (!cmdl_value_fits(opt, "-%F", argv[na]))
                    return -1;
                  StringCopy(opt->footer, argv[na]);
                }
                break;
              case 'H':        // debug headers
                _DEBUG_HEAD = 1;
                break;
              case 'O':
                printf
                  ("Warning option -%%O is no longer supported\n");
                break;
              case 'U':        // setuid ; removed because insane
                cmdl_panic(opt, "Option %U is no longer supported");
                return -1;
                break;

              case 'W':        // Wrapper callback
                // --wrapper check-link=obj.so:check_link
                if (!cmdl_take_value(
                        opt, x_cmd, &na,
                        "Option %W needs to be followed by a blank space, and "
                        "a <callback-name>=<myfile.so>:<function-name> field",
                        "-%W check-link=checklink.so:check")) {
                  return -1;
                } else {
                  char *pos;

                  for(pos = argv[na];
                      *pos != '\0' && *pos != '=' && *pos != ',' && *pos != ':';
                      pos++) ;
                  /* httrack --wrapper callback[,foo] */
                  if (*pos == 0 || *pos == ',' || *pos == ':') {
                    int ret;
                    char *moduleName;

                    moduleName = hts_span_dup(hts_span_between(argv[na], pos));
                    if (moduleName == NULL) {
                      cmdl_panic(opt, "option %%W : out of memory");
                      return -1;
                    }
                    if (*pos != '\0')
                      *pos = ','; /* force the separator to ',' */
                    ret = plug_wrapper(opt, moduleName, argv[na]);
                    freet(moduleName);
                    if (ret == 0) {
                      char BIGSTK tmp[1024 * 2];

                      slprintfbuff_clip(tmp, sizeof(tmp),
                                        "option %%W : unable to plug the "
                                        "module %s (returncode != 1)",
                                        argv[na]);
                      cmdl_panic(opt, tmp);
                      return -1;
                    } else if (ret == -1) {
                      char BIGSTK tmp[1024 * 2];
                      char errbuf[HTS_STRERROR_SIZE];
                      const int last_errno = errno;

                      slprintfbuff_clip(
                          tmp, sizeof(tmp),
                          "option %%W : unable to load the module %s: %s "
                          "(check the library path ?)",
                          argv[na], hts_strerror(last_errno, HTS_BUF(errbuf)));
                      cmdl_panic(opt, tmp);
                      return -1;
                    }
                  }
                  /* Old style */
                  /* httrack --wrapper save-name=callback:process,string */
                  else if (*pos == '=') {
                    fprintf(stderr,
                            "Syntax error in option %%W : the old (<3.41) API is no more supported!\n");
                    cmdl_panic(opt, "Syntax error in option %W : the old "
                                    "(<3.41) API is no more supported!");
                    printf("Example: -%%W check-link=checklink.so:check\n");
                    return -1;
                  } else {
                    cmdl_panic(
                        opt,
                        "Syntax error in option %W : this function needs to be "
                        "followed by a blank space, and a module name");
                    printf("Example: -%%W check-link=checklink.so:check\n");
                    return -1;
                  }
                }
                break;

              case 'R':        // Referer
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %R needs to be followed by a "
                                     "blank space, and a referer URL",
                                     "-%R \"http://www.example.com/\"")) {
                  return -1;
                } else {
                  if (!cmdl_value_fits(opt, "-%R", argv[na]))
                    return -1;
                  StringCopy(opt->referer, argv[na]);
                }
                break;
              case 'E':        // From Email address
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option %E needs to be followed by a "
                                     "blank space, and an email",
                                     "-%E \"postmaster@example.com\"")) {
                  return -1;
                } else {
                  if (!cmdl_value_fits(opt, "-%E", argv[na]))
                    return -1;
                  StringCopy(opt->from, argv[na]);
                }
                break;

              case 'g': // strip-query: accumulate "[pattern=]keys" entries
                if (!cmdl_take_value(
                        opt, x_cmd, &na,
                        "Option strip-query needs a blank space and "
                        "[host/pattern=]key1,key2,...",
                        "--strip-query "
                        "\"www.example.com/*=utm_source,sid\"")) {
                  return -1;
                } else {
                  if (StringNotEmpty(opt->strip_query))
                    StringCat(opt->strip_query, "\n");
                  StringCat(opt->strip_query, argv[na]);
                }
                break;

              case 'C': // host-alias: accumulate "alias[,alias...]=host" rules
                if (!cmdl_take_value(
                        opt, x_cmd, &na,
                        "Option host-alias needs a blank space and "
                        "alias[,alias...]=canonical-host",
                        "--host-alias "
                        "\"www2.example.com,m.example.com=example.com\""
                        "\nExample: "
                        "--host-alias "
                        "\"legacy.example.com=https://example.com\"")) {
                  return -1;
                } else {
                  if (!hts_host_alias_rule_ok(argv[na])) {
                    cmdl_panic(opt, "Invalid host-alias rule: expected "
                                    "alias[,alias...]=canonical-host");
                    printf("Rejected: ");
                    print_rule_nologin(argv[na]);
                    printf("Each side names a host, optionally behind its "
                           "scheme; a path is not part of an address\n");
                    return -1;
                  }
                  if (StringNotEmpty(opt->host_alias))
                    StringCat(opt->host_alias, "\n");
                  StringCat(opt->host_alias, argv[na]);
                }
                break;
              case 'K': // cookies-file: the Netscape jar, rewritten at the end
                if (!cmdl_take_value(
                        opt, x_cmd, &na,
                        "Option cookies-file needs a blank space and "
                        "a cookies.txt path",
                        "--cookies-file \"/home/me/cookies.txt\"")) {
                  return -1;
                } else {
                  if (strlen(argv[na]) >= 1024) {
                    cmdl_panic(opt, "Cookie file path too long");
                    return -1;
                  }
                  StringCopy(opt->cookies_file, argv[na]);
                }
                break;
              case 'd': // --changes: report what this crawl changed
                opt->changes = glued_onoff(&com);
                break;
              case 'r': // warc / warc-file: write an ISO-28500 WARC archive
                if (*(com + 1) == 'f') { // --warc-file NAME: explicit basename
                  com++;
                  if (!cmdl_take_value(opt, x_cmd, &na,
                                       "Option warc-file needs a blank space "
                                       "and a WARC name",
                                       NULL))
                    return -1;
                  if (strlen(argv[na]) >= 1024) {
                    cmdl_panic(opt, "WARC file name too long");
                    return -1;
                  }
                  StringCopy(opt->warc_file, argv[na]);
                } else if (*(com + 1) == 's') { // --warc-max-size N: rotation
                  com++;
                  if (!cmdl_take_value(
                          opt, x_cmd, &na,
                          "Option warc-max-size needs a blank space and a size",
                          NULL))
                    return -1;
                  if (hts_is_quoted(hts_span_of(argv[na]))) {
                    cmdl_panic_value(opt, "Option warc-max-size needs a size",
                                     argv[na]);
                    return -1;
                  }
                  if (!cmdl_warc_size(argv[na], &opt->warc_max_size)) {
                    cmdl_panic(
                        opt,
                        "Option warc-max-size needs a non-negative number");
                    return -1;
                  }
                } else if (*(com + 1) == 'c') { // --warc-cdx: sorted CDXJ index
                  com++;
                  opt->warc_cdx = HTS_TRUE;
                } else if (*(com + 1) == 'z') { // --wacz: WACZ package
                  com++;
                  opt->warc_wacz = HTS_TRUE;
                  opt->warc_cdx = HTS_TRUE; // WACZ embeds the CDXJ index
                  if (!StringNotEmpty(opt->warc_file))
                    StringCopy(opt->warc_file, WARC_AUTONAME);
                } else { // --warc: auto-named archive under the output dir
                  StringCopy(opt->warc_file, WARC_AUTONAME);
                }
                break;
              case 'Z': // single-file: inline each page's assets as data: URIs
                if (*(com + 1) == 's') { // --single-file-max-size N
                  com++;
                  if (!cmdl_take_value(
                          opt, x_cmd, &na,
                          "Option single-file-max-size needs a blank "
                          "space and a size",
                          NULL))
                    return -1;
                  /* a typo must not enable single-file on the default cap */
                  if (!cmdl_single_size(argv[na], &opt->single_file_max_size)) {
                    cmdl_panic_value(
                        opt,
                        "Option single-file-max-size needs a positive size",
                        argv[na]);
                    return -1;
                  }
                  opt->single_file = HTS_TRUE;
                } else {
                  opt->single_file = glued_onoff(&com);
                }
                if (opt->single_file && opt->manifest) {
                  cmdl_panic(opt, MANIFEST_SINGLE_FILE_CONFLICT);
                  return -1;
                }
                if (opt->single_file && opt->mimehtml) {
                  cmdl_panic(
                      opt,
                      "-%M and --single-file are two ways to make one "
                      "self-contained file, so pick one: MIME (-%M) carries "
                      "text parts without the base64 tax and stores a shared "
                      "asset once; single-file HTML opens anywhere by "
                      "double-click.");
                  return -1;
                }
                break;
              case 'm': // sitemap / sitemap-url: seed the crawl from sitemaps
                if (*(com + 1) == 'u') { // --sitemap-url URL: explicit sitemap
                  com++;
                  if (!cmdl_take_value(
                          opt, x_cmd, &na,
                          "Option sitemap-url needs a blank space and a URL",
                          NULL))
                    return -1;
                  if (strlen(argv[na]) >= HTS_URLMAXSIZE) {
                    cmdl_panic(opt, "Sitemap URL too long");
                    return -1;
                  }
                  StringCopy(opt->sitemap_url, argv[na]);
                } else { // --sitemap: robots.txt probe, then /sitemap.xml
                  opt->sitemap = HTS_TRUE;
                }
                break;
              case 'Y': // why: explain the filter verdict for a URL, no crawl
                if (!cmdl_take_value(
                        opt, x_cmd, &na,
                        "Option why needs a blank space and a URL",
                        "--why \"http://www.example.com/file.zip\"")) {
                  return -1;
                } else {
                  if (strlen(argv[na]) >= HTS_URLMAXSIZE) {
                    cmdl_panic(opt, "why URL too long");
                    return -1;
                  }
                  StringCopy(opt->why_url, argv[na]);
                }
                break;
              case 'J': // --max-retry-after: cap on an obeyed Retry-After
              {
                char *end;
                LLint secs;

                /* strtoll reports overflow, which sscanf("%d") would clip. */
                errno = 0;
                secs = strtoll(com + 1, &end, 10);
                if (end == com + 1 || errno == ERANGE || secs < 0) {
                  cmdl_panic_value(opt,
                                   "Invalid --max-retry-after (expected a "
                                   "non-negative delay in seconds)",
                                   com + 1);
                  return -1;
                }
                /* Clip rather than abort, as back_set_retry_after does for the
                   server's own value. */
                if (secs > HTS_MAX_RETRY_AFTER_LIMIT) {
                  opt->max_retry_after = HTS_MAX_RETRY_AFTER_LIMIT;
                  /* Report what was stored, so a test can see the clip. */
                  hts_log_print(opt, LOG_NOTICE,
                                "--max-retry-after " LLintP
                                "s is above the limit, using %ds",
                                secs, opt->max_retry_after);
                } else {
                  opt->max_retry_after = (int) secs;
                }
                while (hts_isdigit((unsigned char) *(com + 1)))
                  com++;
              } break;
              case 'G': // pause: randomized inter-file delay MIN[:MAX] seconds
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option pause needs a blank space and a "
                                     "delay in seconds (MIN[:MAX])",
                                     "--pause 5:10")) {
                  return -1;
                } else {
                  double pmin = 0, pmax = 0;

                  if (!cmdl_pause_range(argv[na], &pmin, &pmax)) {
                    cmdl_panic_value(opt,
                                     "Invalid --pause range (expected "
                                     "MIN[:MAX] seconds, 0<=MIN<=MAX<=86400)",
                                     argv[na]);
                    return -1;
                  }
                  opt->pause_min_ms = (int) (pmin * 1000.0);
                  opt->pause_max_ms = (int) (pmax * 1000.0);
                }
                break;
              case 't':        /* do not change type (ending) of filenames according to the MIME type */
                opt->no_type_change = glued_onoff(&com);
                break;

              default:{
                cmdl_bad_option(opt, argv[na], "%", com);
                return -1;
                }
                break;

              }
            }
            break;
            //
          case '@':{           // troisième jeu d'options
              com++;
              switch (*com) {
              case 'i':
#if HTS_INET6==0
                /* Or -@i2's 2 is read as an option and refused (#615). */
                while (hts_isdigit((unsigned char) *(com + 1)))
                  com++;
                printf
                  ("Warning, option @i has no effect (v6 routines not compiled)\n");
#else
                {
                  int res = 0;

                  if (!glued_int(&at, &res, INT_MAX))
                    return -1;
                  switch (res) {
                  case 1:
                  case 4:
                    IPV6_resolver = 1;
                    break;
                  case 2:
                  case 6:
                    IPV6_resolver = 2;
                    break;
                  case 0:
                    IPV6_resolver = 0;
                    break;
                  default: {
                    char s[64];

                    snprintf(s, sizeof(s), "Unknown value for -@i: %d", res);
                    cmdl_panic(opt, s);
                    return -1;
                  } break;
                  }
                }
#endif
                break;

              case 'M': // --manifest: one JSON line per fetched file
                opt->manifest = glued_onoff(&com);
                if (opt->manifest && opt->single_file) {
                  cmdl_panic(opt, MANIFEST_SINGLE_FILE_CONFLICT);
                  return -1;
                }
                break;

              case 'E': // --events: one JSON line per refused URL
                opt->events = glued_onoff(&com);
                break;

              case 'P':
                opt->stats_patterns = glued_onoff(&com);
                break;

              case 'U': // --clean-urls
                opt->clean_urls = HTS_TRUE;
                break;

              case 'X': // --exit-outcome: a non-zero status per outcome
                opt->exit_outcome = glued_onoff(&com);
                break;

              case 'm': { // --mptcp: Multipath TCP where the system has it
                int on = 1;

                if (!glued_int(&at, &on, INT_MAX))
                  return -1;
                if (on != 0 && on != 1) {
                  char s[64];

                  snprintf(s, sizeof(s), "Unknown value for -@m: %d", on);
                  cmdl_panic(opt, s);
                  return -1;
                }
                opt->mptcp = on != 0 ? HTS_TRUE : HTS_FALSE;
                if (on != 0 && !hts_mptcp_available())
                  printf("Warning, option @m has no effect "
                         "(no Multipath TCP on this system)\n");
              } break;

              case 'c': { // --check-cert: verify https certificates
                int on = 1;

                if (!glued_int(&at, &on, INT_MAX))
                  return -1;
                if (on != 0 && on != 1) {
                  char s[64];

                  snprintf(s, sizeof(s), "Unknown value for -@c: %d", on);
                  cmdl_panic(opt, s);
                  return -1;
                }
                opt->check_cert = on != 0 ? HTS_TRUE : HTS_FALSE;
#if !HTS_USEOPENSSL
                if (on != 0)
                  printf("Warning, option @c has no effect "
                         "(no https support compiled)\n");
#endif
              } break;

              case 'C': // --control: the command file
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option control needs a blank space and "
                                     "a file name",
                                     "--control agent.jsonl"))
                  return -1;
                StringCopy(opt->control_file, argv[na]);
                /* the replies go there, unless the name is empty */
                if (StringNotEmpty(opt->control_file))
                  opt->events = HTS_TRUE;
                break;

              case 'H': // --control-hosts: the hosts commands may reach
                if (!cmdl_take_value(
                        opt, x_cmd, &na,
                        "Option control-hosts needs a blank space "
                        "and a list of hosts",
                        "--control-hosts example.com,cdn.example.com"))
                  return -1;
                {
                  char why[256], msg[300];

                  if (!hts_control_hosts_ok(argv[na], HTS_BUF(why))) {
                    snprintf(msg, sizeof(msg), "Invalid --control-hosts: %s",
                             why);
                    cmdl_panic_value(opt, msg, argv[na]);
                    return -1;
                  }
                }
                StringCopy(opt->control_hosts, argv[na]);
                break;

              case 'I': // --control-idle: seconds a paused crawl waits
                if (!hts_isdigit((unsigned char) *(com + 1)))
                  opt->control_idle = HTS_CONTROL_IDLE_DEFAULT;
                else if (!glued_int(&at, &opt->control_idle, INT_MAX))
                  return -1;
                break;

              case 'r': // --sandbox-read: accumulate folders
                if (!cmdl_take_value(opt, x_cmd, &na,
                                     "Option sandbox-read needs a blank space "
                                     "and a folder",
                                     "--sandbox-read /mnt/lib"))
                  return -1;
                if (StringNotEmpty(opt->sandbox_read))
                  StringCat(opt->sandbox_read, "\n");
                StringCat(opt->sandbox_read, argv[na]);
                break;

              case 's': { // --sandbox: confine the crawl to its folders
                int on = 1;

                if (!glued_int(&at, &on, INT_MAX))
                  return -1;
                if (on != 0 && on != 1) {
                  char s[64];

                  snprintf(s, sizeof(s), "Unknown value for -@s: %d", on);
                  cmdl_panic(opt, s);
                  return -1;
                }
                opt->sandbox =
                    on != 0 ? HTS_SANDBOX_MODE_STRICT : HTS_SANDBOX_MODE_OFF;
              } break;

              default:{
                cmdl_bad_option(opt, argv[na], "@", com);
                return -1;
              } break;
              }
            }
            break;

            //
          case '#':{           // non documenté
              com++;
              switch (*com) {
#ifdef HTS_CRASH_TEST
              case 'c':
                /* The -#c pre-pass above already read this exact form and may
                   have armed a worker. Other forms never reached it. */
                if (com == argv[na] + 2 && (com[1] == '\0' || com[1] == '=')) {
                  while (com[1] != '\0')
                    com++;
                }
                break;
#endif
              case 'C':        // list cache files : httrack -#C '*spid*.gif' will attempt to find the matching file
                {
                  int hasFilter = 0;
                  int found = 0;
                  char *filter = NULL;
                  cache_back cache;
                  coucal cache_hashtable = coucal_new(0);
                  int sendb = 0;

                  if (!glued_int(&at, &sendb, INT_MAX))
                    return -1;
                  if (!((na + 1 >= argc) || (argv[na + 1][0] == '-' &&
                                             !optparam_dash_ok(x_cmd, na)))) {
                    na++;
                    hasFilter = 1;
                    filter = argv[na];
                  }

                  memset(&cache, 0, sizeof(cache_back));
                  cache.type = 1;       // cache?
                  cache.log = stdout;   // log?
                  cache.errlog = stderr;        // err log?
                  cache.ptr_ant = cache.ptr_last = 0;   // pointeur pour anticiper
                  cache.hashtable = (void *) cache_hashtable;   /* copy backcache hash */
                  cache.ro = 1; /* read only */
                  if (cache.hashtable) {
                    /* CACHE_ENTRYNAME_SIZE bounds a stored entry name; the
                       "http://" a schemeless one gets back needs the slack */
                    char BIGSTK url[CACHE_ENTRYNAME_SIZE + 8];

                    cache_init(&cache, opt);    /* load cache */
                    /* Walk cache.hashtable, where cache_init() indexed every
                       ZIP member by entry name minus any "http://". */
                    if (cache.zipInput != NULL) {
                      struct_coucal_enum e = coucal_enum_new(cache.hashtable);
                      coucal_item *item;

                      while ((item = coucal_enum_next(&e)) != NULL) {
                        const char *const key = (const char *) item->name;

                        /* a name read back from the cache can be anything, and
                           strlncatbuff aborts rather than truncates: bound each
                           append by what is left so an over-long one clips */
                        url[0] = '\0';
                        if (!link_has_authority(key))
                          strlncatbuff(url, "http://", sizeof(url),
                                       sizeof(url) - 1);
                        strlncatbuff(url, key, sizeof(url),
                                     sizeof(url) - 1 - strlen(url));
                        if (hasFilter &&
                            strjoker(url, filter, NULL, NULL) == NULL)
                          continue;
                        found++;
                        if (!hasFilter) {
                          fprintf(stdout, "%s\r\n", url);
                        } else {
                          cmdl_print_cache_entry(opt, &cache, url, sendb);
                        }
                      }
                    }
                  }
                  if (!found) {
                    fprintf(stderr, "No cache entry found%s%s%s\r\n",
                            (hasFilter) ? " for '" : "",
                            (hasFilter) ? filter : "", (hasFilter) ? "'" : "");
                  }
                  if (cache.zipInput != NULL)
                    unzClose(cache.zipInput);
                  coucal_delete(&cache_hashtable);
                  return 0;
                }
                break;
              case 'E':        // extract cache
                if (!hts_extract_meta(StringBuff(opt->path_log))) {
                  fprintf(stderr, "* error extracting meta-data\n");
                  return 1;
                }
                fprintf(stderr, "* successfully extracted meta-data\n");
                return 0;
                break;
              case 'X':
                fprintf(stderr, "warning: option has no effect\n");
                if (*(com + 1) == '0') {
                  com++;
                }
                break;
              case 'R':
                {
                  char *name;
                  const char *why;
                  unsigned long repaired = 0;
                  unsigned long repairedBytes = 0;

                  if (fexist_utf8(hts_logpath(opt, "hts-cache/new.zip"))) {
                    name = hts_logpath(opt, "hts-cache/new.zip");
                  } else if (fexist_utf8(
                                 hts_logpath(opt, "hts-cache/old.zip"))) {
                    name = hts_logpath(opt, "hts-cache/old.zip");
                  } else {
                    fprintf(stderr, "* error: no cache found in %s\n",
                            hts_logpath(opt, "hts-cache/new.zip"));
                    return 1;
                  }
                  fprintf(stderr, "Cache: trying to repair %s\n", name);
                  why = cache_repair(opt, name, &repaired, &repairedBytes);
                  if (why != NULL) {
                    fprintf(stderr, "Cache: %s\n", why);
                    return 1;
                  }
                  fprintf(
                      stderr,
                      "Cache: %d bytes successfully recovered in %d entries\n",
                      (int) repairedBytes, (int) repaired);
                }
                return 0;
                break;
              case '~':        /* internal lib test */
                cmdl_panic(opt, "Option #~ is disabled for security reasons");
                break;
              case 'f':
                opt->flush = HTS_TRUE;
                break;
              case 'h':
                printf("HTTrack version " HTTRACK_VERSION "%s\n",
                       hts_get_version_info(opt));
                return 0;
                break;
              case 'p':        /* opt->aff_progress=1; deprecated */
                break;
              case 'S':
                opt->shell = HTS_TRUE;
                break;          // stdin sur un shell
              case 'K':
                opt->keyboard = HTS_TRUE;
                break;          // vérifier stdin
                //
              case 'L':
                if (!glued_int(&at, &opt->maxlink, INT_MAX))
                  return -1;
                break;
              case 'F':
                if (!glued_int(&at, &opt->maxfilter, HTS_FILTERS_MAX))
                  return -1;
                break;
              case 'Z':
                opt->makestat = HTS_TRUE;
                break;
              case 'T':
                opt->maketrack = HTS_TRUE;
                break;
              case 'u':
                if (!glued_int(&at, &opt->waittime, INT_MAX))
                  return -1;
                break;

              case 'P':{       // catchurl
                help_catchurl(StringBuff(opt->path_log));
                return 0;
                }
                break;

              case '!':
                cmdl_panic(opt, "Option #! is disabled for security reasons");
                return -1;
                break;
              case 'd':
                opt->parsedebug = HTS_TRUE;
                break;

                /* autotest */
              case 't':        /* not yet implemented */
                fprintf(stderr, "** AUTOCHECK OK\n");
                return 0;
                break;

              default:
                printf("Internal option %c not recognized\n", *com);
                break;
              }
            }
            break;
          case 'O':            // output path
            while (hts_isdigit((unsigned char) com[1])) {
              com++;
            }
            na++; // skip, already handled
            break;
          case 'P':            // proxy
            if (!cmdl_take_value(
                    opt, x_cmd, &na,
                    "Option P needs to be followed by a blank space, and a "
                    "proxy proxy:port or user:id@proxy:port",
                    "-P proxy.example.com:8080")) {
              return -1;
            } else {
              char BIGSTK pname[HTS_URLMAXSIZE * 2];

              if (!cmdl_proxy_ok(argv[na])) {
                cmdl_panic_value(
                    opt, "Invalid proxy: blank in its host or port", argv[na]);
                return -1;
              }
              opt->proxy.active = 1;
              hts_parse_proxy(argv[na], HTS_BUF(pname), &opt->proxy.port);
              StringCopy(opt->proxy.name, pname);
            }
            break;
          case 'F':            // user-agent field
            if (!cmdl_take_value(opt, x_cmd, &na,
                                 "Option F needs to be followed by a blank "
                                 "space, and a user-agent name",
                                 "-F \"my_user_agent/1.0\"")) {
              return -1;
            } else {
              StringCopy(opt->user_agent, argv[na]);
              if (StringNotEmpty(opt->user_agent))
                opt->user_agent_send = 1;
              else
                opt->user_agent_send = 0;       // -F "" désactive l'option
            }
            break;
            //
          case 'V':            // execute command
            if (!cmdl_take_value(
                    opt, x_cmd, &na,
                    "Option V needs to be followed by a system-command string",
                    "-V \"tar uvf some.tar \\$0\"")) {
              return -1;
            } else {
              if (strlen(argv[na]) >= 2048) {
                cmdl_panic(opt, "System-command length too long");
                return -1;
              }
              StringCopy(opt->sys_com, argv[na]);
              if (StringNotEmpty(opt->sys_com))
                opt->sys_com_exec = HTS_TRUE;
              else
                opt->sys_com_exec = HTS_FALSE; // -V "" turns it off
            }
            break;
            //
          default:{
            cmdl_bad_option(opt, argv[na], "", com);
            return -1;
            }
            break;
          }                     // switch
          com++;
        }                       // while

      } else { // URL/filters
        char catbuff[CATBUFF_SIZE];
        const hts_boolean rule = argv[na][0] == '+' || argv[na][0] == '-';
        const size_t urlSize = strlen(argv[na]);
        /* an escaped space takes three bytes */
        const size_t capa = strlen(*url) + 3 * urlSize + 32;
        char *word;

        if (hts_is_quoted(hts_span_at(argv[na], urlSize))) {
          cmdl_panic_value(opt, "Argument refused", argv[na]);
          return -1;
        }
        /* a filter may hold a quote on purpose, but usually it is a leftover */
        if (rule && strchr(argv[na], '"') != NULL)
          fprintf(stderr, "* Warning: filter %s holds a quote, kept as is\n",
                  argv[na]);
        /* doit.log may replay a longer URL or filter than the command line
         * takes */
        if (!rule && urlSize >= HTS_URLMAXSIZE) {
          cmdl_panic(opt, "URL too long");
          return -1;
        }
        /* doit.log keeps argv, so the bundle suffix is cut from a copy */
        word = strdupt(argv[na]);
        if (word == NULL) {
          cmdl_panic(opt, "Error, not enough memory");
          return -1;
        }
        if (!rule) {
          const char *const why = hts_bundle_take(opt, word);

          if (why != NULL) {
            cmdl_panic_value(opt, why, argv[na]);
            freet(word);
            return -1;
          }
        }
        if (!ensure_url_capacity(opt, url, &url_sz, capa)) {
          freet(word);
          return -1;
        }
        if (strnotempty(*url))
          strlcatbuff(*url, " ", url_sz); // separator space
        /* a rule is decoded once, where the engine splits the rules */
        append_escape_spc_url(
            rule ? word
                 : unescape_http_unharm(catbuff, sizeof(catbuff), word, 1),
            hts_buf_at(*url, url_sz));
        freet(word);
      } // if argv=- etc.

    }                           // for
    if (prev_opt != 0)
      x_cmd->span[prev_opt] = na - prev_opt;
  }
  // a typed login reads up to the last '@' before the first '/'
  if (!hts_escape_start_logins(url, &url_sz)) {
    cmdl_panic(opt, "Not enough memory");
    return -1;
  }
  if (opt->clean_urls) {
    char other[16];
    const char *const why = clean_urls_conflict(opt, HTS_BUF(other));

    if (why != NULL) {
      hts_buf_printf_clip(HTS_BUF(opt->state._hts_errmsg),
                          "--clean-urls cannot be used with %s, because %s",
                          other, why);
      return -1;
    }
    /* an update names each page from its own reply, as -%D0 does */
    opt->delayed_cached = HTS_FALSE;
  }
  {
    const hts_tristate stored = stored_clean_urls(opt);

    clean_urls_switched =
        stored != HTS_DEFAULT && (stored == HTS_TRUE) != opt->clean_urls;
  }

  if (hts_running_as_root()) {
    printf("WARNING! You are running this program as root!\n");
    printf("It might be a good idea to run as a different user\n");
  }

  io_flush;

  /* Refuse before writing anything: the reconcile below changes the cache.
     The command file is created or emptied once the sandbox plan accepts the
     run, and before the sandbox applies. */
  if (!control_file_usable(opt))
    return -1;
  hts_sandbox_policy sandbox;
  char BIGSTK sandbox_msg[HTS_URLMAXSIZE * 2];
  sandbox_plan plan;

  hts_sandbox_init(&sandbox);
  plan = engine_sandbox_plan(opt, &sandbox, HTS_BUF(sandbox_msg));
  if (plan == SANDBOX_REFUSED) {
    hts_sandbox_free(&sandbox);
    hts_buf_printf_clip(HTS_BUF(opt->state._hts_errmsg),
                        "cannot confine the crawl: %s", sandbox_msg);
    return -1;
  }
  if (!control_file_status_ok(opt, hts_control_prepare(opt))) {
    hts_sandbox_free(&sandbox);
    return -1;
  }
  /* a run refused from here on leaves no record, not the previous one */
  hts_run_remove(opt);

  // If both cache generations exist, keep the most complete one
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  {
    /* Sized to the concat-buffer capacity so it can always hold the lock-file
       path produced by fconcat(), even with a long log path (issue #183). */
    char n_lock[OPT_GET_BUFF_SIZE(opt)];

    char n_lock_staged[OPT_GET_BUFF_SIZE(opt)];

    // on peut pas avoir un affichage ET un fichier log
    // ca sera pour la version 2
    if (httrack_logmode == 1) {
      opt->log = stdout;
      opt->errlog = stderr;
    } else if (httrack_logmode >= 2) {
      // deux fichiers log
      // path_log holds UTF-8 bytes (argv is UTF-8): the ANSI file calls would
      // read them as the codepage and drop the logs into a mangled twin (#630).
      structcheck_utf8(StringBuff(opt->path_log));
      unlink_if_exists(opt, StringBuff(opt->path_log), "hts-log.txt");
      unlink_if_exists(opt, StringBuff(opt->path_log), "hts-err.txt");

      /* Check FS directory structure created */
      structcheck_utf8(StringBuff(opt->path_log));

      /* owner-only: the log echoes the command line and URLs with passwords */
      opt->log = hts_fopen_private(hts_logpath(opt, "hts-log.txt"), "w");
      if (httrack_logmode == 2)
        opt->errlog = hts_fopen_private(hts_logpath(opt, "hts-err.txt"), "w");
      else
        opt->errlog = opt->log;
      if (opt->log == NULL) {
        /* path_log is not argv-gated: ~ expansion admits 2047 bytes */
        char s[HTS_CDLMAXSIZE + 256];

        snprintf(s, sizeof(s), "Unable to create log file %s",
                 hts_logpath(opt, "hts-log.txt"));
        cmdl_panic(opt, s);
        hts_sandbox_free(&sandbox);
        return -1;
      } else if (opt->errlog == NULL) {
        char s[HTS_CDLMAXSIZE + 256];

        snprintf(s, sizeof(s), "Unable to create log file %s",
                 hts_logpath(opt, "hts-err.txt"));
        cmdl_panic(opt, s);
        hts_sandbox_free(&sandbox);
        return -1;
      }

    } else {
      opt->log = NULL;
      opt->errlog = NULL;
    }

    // -%H may run before path_log exists, so create it first.
    if (_DEBUG_HEAD) {
      structcheck_utf8(StringBuff(opt->path_log));
      /* owner-only: it records request headers, Authorization included */
      ioinfo = hts_fopen_private(hts_logpath(opt, "hts-ioinfo.txt"), "wb");
      if (ioinfo == NULL)
        hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                      "unable to create header debug file %s",
                      hts_logpath(opt, "hts-ioinfo.txt"));
    }

    // un petit lock-file pour indiquer un miroir en cours, ainsi qu'un éventuel fichier log
    {
      char t[256];
      char *masked_url;
      const char *shown_url;

      time_local_rfc822(HTS_BUF(t)); // stamps the generated file below

      /* readme for information purpose */
      {
        FILE *fp = FOPEN(hts_logpath(opt, "hts-cache/readme.txt"), "wb");
        if (fp) {
          fprintf(fp, "What's in this folder?" LF);
          fprintf(fp, "" LF);
          fprintf(fp,
                  "This folder (hts-cache) has been generated by WinHTTrack "
                  HTTRACK_VERSION "%s" LF, hts_get_version_info(opt));
          fprintf(fp, "and is used for updating this website." LF);
          fprintf(fp,
                  "(The HTML website structure is stored here to allow fast updates)"
                  LF "" LF);
          fprintf(fp,
                  "DO NOT delete this folder unless you do not want to update the mirror in the future!!"
                  LF);
          fprintf(fp,
                  "(you can safely delete old.zip and old.lst files, however)"
                  LF);
          fprintf(fp, "" LF);
          fprintf(fp, HTS_LOG_SECURITY_WARNING);
          fclose(fp);
        }
      }

      strcpybuff(n_lock, hts_logpath(opt, "hts-in_progress.lock"));

      // vérifier existence de la structure (path_html/path_log are UTF-8, use
      // the UTF-8 mkdir path)
      structcheck_utf8(hts_optpath(opt, StringBuff(opt->path_html), "/"));
      structcheck_utf8(hts_logpath(opt, "/"));

      // reprise/update
      if (opt->cache) {
        FILE *fp;

#ifdef _WIN32
        hts_mkdir_utf8(hts_logpath(opt, "hts-cache"));
#else
        mkdir(hts_logpath(opt, "hts-cache"), HTS_PROTECT_FOLDER);
#endif
        /* owner-only: the command line may carry credentials */
        fp = hts_fopen_private(hts_logpath(opt, "hts-cache/doit.log"), "wb");
        if (fp) {
          String line = STRING_EMPTY;

          cmdl_doit_line(&line, x_cmd);
          if (StringLength(line) != 0)
            fwrite(StringBuff(line), 1, StringLength(line), fp);
          StringFree(line);
          fprintf(fp, LF);
          fprintf(fp, "File generated automatically on %s, do NOT edit" LF, t);
          fprintf(fp, LF);
          fprintf(fp,
                  "To update a mirror, just launch httrack without any parameters"
                  LF);
          fprintf(fp, "The existing cache will be used (and modified)" LF);
          fprintf(fp,
                  "To have other options, retype all parameters and launch HTTrack"
                  LF);
          fprintf(fp,
                  "To continue an interrupted mirror, just launch httrack without any parameters"
                  LF);
          fprintf(fp, LF);
          fclose(fp);
          fp = NULL;
        }
      }
      // petit message dans le lock
      strcpybuff(n_lock_staged, hts_logpath(opt, "hts-in_progress.tmp"));
      /* Write the lock aside and move it on, so it is already dated back when
         scripts see it. A failed move falls back to writing it in place. */
      if (!write_progress_lock(opt, n_lock_staged, t, argc, argv) ||
          !hts_rename_over(opt, n_lock_staged, n_lock)) {
        UNLINK(n_lock_staged);
        if (!write_progress_lock(opt, n_lock, t, argc, argv) &&
            opt->log != NULL)
          hts_log_print(opt, LOG_WARNING,
                        "engine: could not create hts-in_progress.lock, so"
                        " this mirror cannot be stopped or paused by a file");
      }
      hts_secret_learn_options(opt, *url);
      masked_url = hts_mask_passwords(*url, HTS_MASK_LIST);
      shown_url = masked_url != NULL ? masked_url : "(out of memory)";
      // hts-log.txt
      if (opt->log) {
        int i, opt_at = 0;

        fprintf(opt->log,
                "HTTrack" HTTRACK_VERSION "%s launched on %s at %s" LF,
                hts_get_version_info(opt), t, shown_url);
        fprintf(opt->log, "(");
        for(i = 0; i < argc; i++) {
          const char *arg = argv[i]; // already UTF-8 on every platform
          // quoted if it holds a blank and no quote
          const hts_boolean quote =
              strchr(arg, ' ') != NULL && strchr(arg, '\"') == NULL;
          // a start URL, or a -P, -%mu, -%R or --why value, is one address
          hts_boolean addr;
          char *masked;

          if (x_cmd->span[i] != 0) {
            opt_at = x_cmd->span[i] > 1 ? i : 0;
            addr = HTS_FALSE;
          } else if (opt_at != 0 && i < opt_at + x_cmd->span[opt_at]) {
            addr = cmdl_shortopt_has(argv[opt_at], 'P') ||
                   cmdl_shortopt_named(argv[opt_at], "-%mu") ||
                   cmdl_shortopt_named(argv[opt_at], "-%R") ||
                   cmdl_shortopt_named(argv[opt_at], "-%Y");
          } else {
            opt_at = 0;
            addr = i != 0 && arg[0] != '+' && arg[0] != '-';
          }
          masked = addr ? hts_mask_passwords(arg, HTS_MASK_ADDR) : NULL;

          if (quote)
            fputc('"', opt->log);
          // a -%X login header gets the -%H log's redaction
          if (!addr || masked != NULL)
            fprintfio(opt->log, addr ? masked : arg, "", opt);
          fputs(quote ? "\" " : " ", opt->log);
          freet(masked);
        }
        fprintf(opt->log, ")" LF);
        fprintf(opt->log, LF);
        fprintf(opt->log,
                "Information, Warnings and Errors reported for this mirror:"
                LF);
        fprintf(opt->log, HTS_LOG_SECURITY_WARNING);
        fprintf(opt->log, LF);
      }
      if (clean_urls_switched) {
        const char *const before = opt->clean_urls ? "off" : "on";

        hts_log_print(opt, LOG_WARNING,
                      "--clean-urls was %s in the last run, so every page is "
                      "renamed and the purge deletes the old names",
                      before);
      }
      if (opt->clean_urls && opt->urlmode == HTS_URLMODE_KEEP_ORIGINAL)
        hts_log_print(opt, LOG_WARNING,
                      "--clean-urls with -K4 or -%%p keeps the original links, "
                      "so only the page layout changes");

      if (httrack_logmode) {
        printf("Mirror launched on %s by HTTrack Website Copier/"
               HTTRACK_VERSION "%s " HTTRACK_AFF_AUTHORS "" LF, t,
               hts_get_version_info(opt));
        if (opt->wizard == HTS_WIZARD_NONE) {
          printf("mirroring %s with %d levels, %d "
                 "sockets,t=%d,s=%d,logm=%d,lnk=%d,mdg=%d\n",
                 shown_url, opt->depth, opt->maxsoc, opt->travel, opt->seeker,
                 httrack_logmode, opt->urlmode, opt->getmode);
        } else { // the magic wizard
          printf("mirroring %s with the wizard help..\n", shown_url);
        }
      }
      freet(masked_url);
    }

    io_flush;

    /* Enforce limits to avoid bandwidth abuse. The bypass_limits should only be used by administrators and experts. */
    if (!opt->bypass_limits) {
      hts_security_capped capped;

      /* the engine thread logs at once, so drop what copy_htsopt queued */
      hts_mutexlock(&opt->state.lock);
      opt->caps_pending = 0;
      capped = hts_security_caps_apply(opt);
      hts_mutexrelease(&opt->state.lock);
      hts_security_caps_log(opt, capped);
    } else {
      hts_log_print(opt, LOG_WARNING,
                    "* security warning: !!! BYPASSING SECURITY LIMITS - MONITOR THIS SESSION WITH EXTREME CARE !!!");
    }

    /* --host-alias rules pointing in a circle have no canonical host */
    {
      char BIGSTK looping[HTS_URLMAXSIZE * 2];

      if (hts_host_alias_looping(hts_host_alias_rules(opt),
                                 hts_host_alias_collapse_www(opt),
                                 HTS_BUF(looping)) != NULL) {
        hts_log_print(opt, LOG_WARNING,
                      "* host-alias rules for '%s' point in a circle: those "
                      "hosts are left alone, point them all at one host",
                      looping);
      }
    }

    /* httpmirror()'s own verdict on whether the mirror ran to the end; the
       cache reconcile below is the only reader outside the mirror block. */
    hts_boolean completed = HTS_FALSE;

    /* Info for wrappers */
    hts_log_print(opt, LOG_DEBUG, "engine: init");

    /* Init external */
    RUN_CALLBACK_NOARG(opt, init);

    // détourner SIGHUP etc.

    // Lancement du miroir
    // ------------------------------------------------------------
    hts_mutexlock(&opt->state.lock);
    opt->state._hts_in_mirror = 1;
    hts_mutexrelease(&opt->state.lock);
    const hts_boolean may_crawl =
        engine_sandbox_apply(opt, plan, &sandbox, HTS_BUF(sandbox_msg));

    hts_sandbox_free(&sandbox);
    {
      const int mirrored = may_crawl ? httpmirror(*url, opt, &completed) : 0;

      if (mirrored == 0) {
        printf("Error during operation (see log file), site has not been "
               "successfully mirrored\n");
        exit_code = HTS_EXIT_MIRROR_ABORTED;
      } else if (opt->shell) {
        /* Inert: TRANSFER DONE goes to the scratch buffer, never to stdout. */
        HTT_REQUEST_START;
        ht_print(opt, "TRANSFER DONE" LF);
        HTT_REQUEST_END
      } else if (completed) {
        printf("Done.\n");
      } else {
        /* The engine's verdict, so every kind of abort reads alike. */
        printf("Mirror not completed (see log file)\n");
      }
      /* -v and -g put the log on stdout, where a reprint would double it */
      if (!opt->shell && opt->log != stdout) {
        char BIGSTK note[256];

        if (hts_upper_links_note(opt, HTS_BUF(note)))
          printf("%s\n", note);
      }
    }
    hts_mutexlock(&opt->state.lock);
    opt->state._hts_in_mirror = 0;
    hts_live_login_drop_locked(opt);
    hts_mutexrelease(&opt->state.lock);
    /* Log a cap queued after the last tick, while the log is still open. */
    hts_security_caps_flush(opt);
    // ------------------------------------------------------------

    //
    // Build top index, unless the sandbox refused the crawl
    if (opt->dir_topindex && may_crawl) {
      char BIGSTK rpath[1024 * 2];
      char *a;

      strcpybuff(rpath, StringBuff(opt->path_html));
      hts_striplastchar(rpath, '/');
      a = strrchr(rpath, '/');
      if (a) {
        *a = '\0';
        hts_buildtopindex(opt, rpath, StringBuff(opt->path_bin));
        hts_log_print(opt, LOG_INFO, "Top index rebuilt (done)");
      }
    }

    /* hts-run.json decides, unless a worker faulted after it was written */
    if (hts_load_acquire_int(&opt->state.exit_xh) == -1 ||
        hts_worker_faulted()) {
      exit_code = HTS_EXIT_MIRROR_ABORTED;
      mirror_exit_message(opt, exit_code);
    } else if (exit_code == 0) {
      exit_code = hts_run_exit_status((hts_run_outcome) opt->run_outcome,
                                      (hts_run_reason) opt->run_reason,
                                      opt->exit_outcome);
      mirror_exit_message(opt, exit_code);
    }

    /* Not after a fault: that mirror is not resumable. */
    if (hts_load_acquire_int(&opt->state.exit_xh) == 1 &&
        !hts_worker_faulted()) {
      if (opt->log) {
        fprintf(opt->log,
                "* * MIRROR ABORTED! * *\nThe mirror stopped before the end. "
                "Start it again with --continue to resume it.\nThe cache is "
                "kept: nothing has to be restored or deleted by hand.\n");
      }
    }

    /* Reconcile before the lock goes at the end of this block, as the startup
       arm needs it. A cap or a ^C leaves exit_xh at 0, so test `completed`.
       A crawl the sandbox refused never ran, so its cache stays as it was. */
    if (!completed && may_crawl)
      hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);

    /* Erase the hts-cache/ref temporary directory unless a ^C or a cap cut a
       transfer mid-body (#1595). */
    if (hts_load_acquire_int(&opt->state.exit_xh) == 0 &&
        !opt->abort_left_partial && may_crawl) {
      purge_ref_dir(opt);
    }

    /* Info for wrappers */
    hts_log_print(opt, LOG_DEBUG, "engine: free");

    /* UnInit */
    RUN_CALLBACK_NOARG(opt, uninit);

    if (httrack_logmode != 1) {
      if (opt->errlog == opt->log)
        opt->errlog = NULL;
      if (opt->log) {
        fclose(opt->log);
        opt->log = NULL;
      }
      if (opt->errlog) {
        fclose(opt->errlog);
        opt->errlog = NULL;
      }
    }
    // Débuggage des en têtes
    if (_DEBUG_HEAD) {
      if (ioinfo) {
        fclose(ioinfo);
        ioinfo = NULL;
      }
    }
    // supprimer lock
    UNLINK(n_lock);
  }

  printf("Thanks for using HTTrack!\n");
  io_flush;
  return exit_code;
}

// main() subroutines

/* See htscoremain.h. */
int check_path(String *s, char *defaultname) {
  int i;
  int return_value = 0;

  // Replace name: ~/mywebsites/# -> /home/foo/mywebsites/#
  expand_home(s);
  for(i = 0; i < (int) StringLength(*s); i++)   // conversion \ -> /
    if (StringSub(*s, i) == '\\')
      StringSubRW(*s, i) = '/';

  // remove ending /
  if (StringNotEmpty(*s) && StringRight(*s, 1) == '/')
    StringPopRight(*s);

  // Replace name: /home/foo/mywebsites/# -> /home/foo/mywebsites/wonderfulsite
  if (StringNotEmpty(*s)) {
    if (StringRight(*s, 1) == '#') {
      if (strnotempty((defaultname ? defaultname : ""))) {
        // others may read the folder name, so it carries no login or post data
        const char *const start = login_start(defaultname);
        char *a =
            strchr(defaultname + (typed_login_end(defaultname) - defaultname),
                   '#'); // we never know..
        /* name it after the URL as the engine reads it, entities decoded */
        char BIGSTK name[HTS_URLMAXSIZE * 2];
        const char *end, *slash, *host;

        if (a)
          *a = '\0';
        if (hts_unescapeEntities(start, HTS_BUF(name)) == 0) {
          end = strstr(name, POSTTOK);
          if (end == NULL)
            end = name + strlen(name);
        } else { /* fail closed: no name rather than a raw one */
          name[0] = '\0';
          end = name;
        }
        slash = strchr(name, '/');
        host = strrchr_limit(name, '@',
                             slash != NULL && slash < end ? slash : end);
        if (host == NULL)
          host = name;
        StringPopRight(*s);
        StringMemcat(*s, defaultname, start - defaultname);
        StringMemcat(*s, host, end - host);
      } else {
        StringClear(*s);        // Clear path (no name/default url given)
      }
      return_value = 1;         // expanded
    }
  }
  // ending /
  if (StringNotEmpty(*s) && StringRight(*s, 1) != '/')  // ajouter slash à la fin
    StringCat(*s, "/");

  return return_value;
}

/* Append the token at i, with its parameters, quoted as doit.log holds it. */
static void cmdl_quote_unit(String *out, const cmdl_argv *cmd, int i) {
  const int span = cmd->span[i] > 1 ? cmd->span[i] : 1;
  const int end = span < cmd->argc - i ? i + span : cmd->argc;

  for (; i < end; i++) {
    if (StringLength(*out) != 0)
      StringAddchar(*out, ' ');
    /* argv[] is final, so a leading quote is data */
    hts_quote_arg(out, cmd->argv[i]);
  }
}

/* Is name an option that only the run it was typed for may use? */
static hts_boolean cmdl_run_only(const char *name) {
  return strcmp(name, "-@C") == 0 || strcmp(name, "-@I") == 0 ||
         strcmp(name, "-@H") == 0;
}

/* Append the cluster of short options at i without its run-only ones, and mark
   the arguments those take in drop. */
static void cmdl_doit_cluster(String *out, const cmdl_argv *cmd, int i,
                              hts_boolean *drop) {
  const char *const word = cmd->argv[i];
  String kept = STRING_EMPTY;
  hts_boolean after_run_only = HTS_FALSE;
  char name[8];
  size_t at = 1;
  int next = i + 1;
  int value;

  StringAddchar(kept, '-');
  for (;;) {
    const size_t from = at;

    if (!cmdl_cluster_step(word, &at, HTS_BUF(name), cmd->argc, cmd->argv,
                           cmd->param, &next, &value))
      break;
    /* a glued number belongs to the option before it */
    if (after_run_only && hts_isdigit((unsigned char) name[1]))
      continue;
    after_run_only = cmdl_run_only(name);
    if (!after_run_only)
      StringMemcat(kept, word + from, at - from);
    else if (value >= 0 && value < cmd->argc)
      drop[value] = HTS_TRUE;
  }
  if (StringLength(kept) > 1) {
    if (StringLength(*out) != 0)
      StringAddchar(*out, ' ');
    hts_quote_arg(out, StringBuff(kept));
  }
  StringFree(kept);
}

/* Append the unit at i as cmdl_quote_unit() does, without the --control
   options, which a later --continue must not replay unattended. */
static void cmdl_doit_unit(String *out, const cmdl_argv *cmd, int i) {
  const char *const word = cmd->argv[i];
  const int end = i + (cmd->span[i] > 1 ? cmd->span[i] : 1);
  hts_boolean *drop;
  int k;

  if (cmd->span[i] == 0 || word[0] != '-' || word[1] == '-' ||
      end > cmd->argc) {
    cmdl_quote_unit(out, cmd, i);
    return;
  }
  drop = (hts_boolean *) calloct((size_t) cmd->argc, sizeof(hts_boolean));
  if (drop == NULL) {
    cmdl_quote_unit(out, cmd, i);
    return;
  }
  cmdl_doit_cluster(out, cmd, i, drop);
  for (k = i + 1; k < end; k++) {
    if (drop[k])
      continue;
    if (StringLength(*out) != 0)
      StringAddchar(*out, ' ');
    hts_quote_arg(out, cmd->argv[k]);
  }
  freet(drop);
}

/* Append cmd's arguments as doit.log's line, leaving out an option an
   identical later one repeats, so each resume's -iC2 does not pile up. */
static void cmdl_doit_line(String *line, const cmdl_argv *cmd) {
  hts_boolean *drop =
      (hts_boolean *) calloct((size_t) cmd->argc, sizeof(hts_boolean));
  coucal seen = drop != NULL ? coucal_new(0) : NULL;
  String unit = STRING_EMPTY;
  int i;

  for (i = cmd->argc - 1; seen != NULL && i > 0; i--) {
    if (cmd->span[i] == 0)
      continue;
    StringClear(unit);
    cmdl_quote_unit(&unit, cmd, i);
    if (coucal_exists(seen, StringBuff(unit)))
      drop[i] = HTS_TRUE;
    else
      coucal_write(seen, StringBuff(unit), 0);
  }
  for (i = 1; i < cmd->argc; i++) {
    if (seen == NULL || !drop[i])
      cmdl_doit_unit(line, cmd, i);
    if (cmd->span[i] > 1)
      i += cmd->span[i] - 1;
  }
  StringFree(unit);
  if (seen != NULL)
    coucal_delete(&seen);
  freet(drop);
}

/* Does the short-option cluster s carry c from the main option set (-i, -iC2,
   -%Mi)? The i of -%i belongs to another set. */
static hts_boolean cmdl_shortopt_has(const char *s, char c) {
  const char opt[3] = {'-', c, '\0'};

  return cmdl_shortopt_named(s, opt);
}

/* Does the short option cluster s hold the option opt, such as "-%mu"? */
static hts_boolean cmdl_shortopt_named(const char *s, const char *opt) {
  char name[8];
  size_t at = 1;

  if (s[0] != '-' || s[1] == '-')
    return HTS_FALSE;
  while (optcluster_next(s, &at, HTS_BUF(name)))
    if (strcmp(name, opt) == 0)
      return HTS_TRUE;
  return HTS_FALSE;
}

HTSEXT_API char **hts_split_command(const char *argv0, const char *cmdline,
                                    int *argc) {
  char *copy;
  char **v;
  char **block = NULL;
  int nv = 0;

  *argc = 0;
  if (argv0 == NULL || cmdline == NULL)
    return NULL;
  copy = strdupt(cmdline);
  if (copy == NULL)
    return NULL;
  v = hts_split_args(copy, &nv,
                     HTS_SPLIT_FOLD_WS | HTS_SPLIT_STRIP_QUOTES |
                         HTS_SPLIT_DROP_EMPTY);
  /* One slot for argv0 and one for the NULL. */
  if (v != NULL && nv < INT_MAX &&
      (size_t) nv < SIZE_MAX / sizeof(char *) - 2) {
    const size_t vec = ((size_t) nv + 2) * sizeof(char *);
    const size_t len0 = strlen(argv0) + 1;
    const size_t lenc = strlen(cmdline) + 1;

    if (len0 < SIZE_MAX - vec && lenc < SIZE_MAX - vec - len0)
      block = malloct(vec + len0 + lenc);
    if (block != NULL) {
      char *const s0 = (char *) block + vec;
      char *const sc = s0 + len0;
      int i;

      // The split never grows copy, so lenc bytes are enough.
      memcpy(s0, argv0, len0);
      memcpy(sc, copy, lenc);
      block[0] = s0;
      for (i = 0; i < nv; i++)
        block[i + 1] = sc + (v[i] - copy);
      block[nv + 1] = NULL;
      *argc = nv + 1;
    }
  }
  freet(v);
  freet(copy);
  return block;
}

HTSEXT_API char *hts_quote_command_arg(const char *arg) {
  String out = STRING_EMPTY;
  char *copy;

  if (arg == NULL)
    return NULL;
  hts_quote_arg(&out, arg);
  copy = strdupt(StringBuff(out));
  StringFree(out);
  return copy;
}

HTSEXT_API hts_boolean hts_rule_would_be_read_as_opt(const char *arg) {
  if (arg == NULL || arg[0] != '-')
    return HTS_FALSE;
  // A dot means a host (-www.a.com), but any '%' keeps -%c0.5 an option.
  if (strchr(arg, '.') != NULL && strchr(arg, '%') == NULL)
    return HTS_FALSE;
  return strchr(arg, '/') == NULL && strchr(arg, '*') == NULL;
}
