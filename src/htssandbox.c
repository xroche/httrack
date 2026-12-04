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
/* File: htssandbox.c subroutines:                              */
/*       confine the process to the paths a crawl needs         */
/* ------------------------------------------------------------ */

/* O_PATH */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "htssandbox.h"
#include "htssafe.h"
#include "htslib.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* The Android app runs the engine on a thread of its own process, which its
   own sandbox already confines. */
#if defined(__linux__) && !defined(__ANDROID__) &&                             \
    defined(HAVE_LINUX_LANDLOCK_H)
#include <linux/landlock.h>
#include <sys/syscall.h>
#ifdef __NR_landlock_create_ruleset
#define HTS_SANDBOX_LANDLOCK
#endif
#elif defined(__OpenBSD__)
#define HTS_SANDBOX_PLEDGE
#endif

#ifdef HTS_SANDBOX_LANDLOCK
#include <fcntl.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef HTS_SANDBOX_PLEDGE
#include <limits.h>
#include <unistd.h>
#endif

void hts_sandbox_init(hts_sandbox_policy *p) { memset(p, 0, sizeof(*p)); }

void hts_sandbox_free(hts_sandbox_policy *p) {
  size_t i;

  for (i = 0; i < TypedArraySize(p->rules); i++)
    freet(TypedArrayAt(p->rules, i).path);
  TypedArrayFree(p->rules);
}

hts_boolean hts_sandbox_allow(hts_sandbox_policy *p, const char *path,
                              hts_sandbox_access access) {
  hts_sandbox_rule rule;
  size_t i;

  if (path == NULL || path[0] == '\0')
    return HTS_FALSE;
  for (i = 0; i < TypedArraySize(p->rules); i++) {
    if (strcmp(TypedArrayAt(p->rules, i).path, path) == 0) {
      TypedArrayAt(p->rules, i).access |= (unsigned int) access;
      return HTS_TRUE;
    }
  }
  rule.path = strdupt(path);
  rule.access = (unsigned int) access;
  if (rule.path == NULL)
    return HTS_FALSE;
  if (!TypedArrayPush(p->rules, rule)) {
    freet(rule.path);
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

hts_boolean hts_sandbox_allow_system(hts_sandbox_policy *p,
                                     hts_boolean run_programs) {
  /* Folders a distribution keeps its programs and libraries in. */
  static const char *const code[] = {"/usr",
                                     "/lib",
                                     "/lib32",
                                     "/lib64",
                                     "/libx32",
                                     "/bin",
                                     "/sbin",
                                     "/opt",
                                     "/nix/store",
                                     "/gnu/store",
                                     "/home/linuxbrew/.linuxbrew"};
  /* A file rule follows its symbolic link, so /etc/resolv.conf also grants
     the resolver's file under /run. */
  static const char *const data[] = {"/etc",
                                     "/etc/resolv.conf",
                                     "/etc/hosts",
                                     "/var/lib/ca-certificates",
                                     "/proc/sys/net/mptcp",
                                     "/dev/urandom"};
  static const char *const cert_vars[] = {"SSL_CERT_FILE", "SSL_CERT_DIR"};
  const char *tmpdir = getenv("TMPDIR");
  size_t i;

  for (i = 0; i < sizeof(code) / sizeof(code[0]); i++) {
    if (!hts_sandbox_allow(p, code[i],
                           run_programs ? HTS_SANDBOX_EXEC : HTS_SANDBOX_READ))
      return HTS_FALSE;
  }
  for (i = 0; i < sizeof(data) / sizeof(data[0]); i++) {
    if (!hts_sandbox_allow(p, data[i], HTS_SANDBOX_READ))
      return HTS_FALSE;
  }
  for (i = 0; i < sizeof(cert_vars) / sizeof(cert_vars[0]); i++) {
    const char *const v = getenv(cert_vars[i]);

    if (v != NULL && v[0] != '\0' && !hts_sandbox_allow(p, v, HTS_SANDBOX_READ))
      return HTS_FALSE;
  }
  /* tmpfile() uses /tmp whatever TMPDIR says. */
  if (!hts_sandbox_allow(p, "/tmp", HTS_SANDBOX_WRITE) ||
      !hts_sandbox_allow(p, "/dev/null", HTS_SANDBOX_WRITE))
    return HTS_FALSE;
  if (tmpdir != NULL && tmpdir[0] != '\0' &&
      !hts_sandbox_allow(p, tmpdir, HTS_SANDBOX_WRITE))
    return HTS_FALSE;
  return HTS_TRUE;
}

#if defined(HTS_SANDBOX_LANDLOCK) || defined(HTS_SANDBOX_PLEDGE)
/* Does err say the path is missing or unreachable, so the policy skips it? */
static hts_boolean errno_is_absent(int err) {
  return err == ENOENT || err == ENOTDIR || err == EACCES || err == ELOOP;
}
#endif

#ifdef HTS_SANDBOX_LANDLOCK

/* Rights a newer kernel defines, by their fixed ABI values. */
#ifndef LANDLOCK_ACCESS_FS_REFER
#define LANDLOCK_ACCESS_FS_REFER (1ULL << 13)
#endif
#ifndef LANDLOCK_ACCESS_FS_TRUNCATE
#define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 14)
#endif
#ifndef LANDLOCK_ACCESS_FS_IOCTL_DEV
#define LANDLOCK_ACCESS_FS_IOCTL_DEV (1ULL << 15)
#endif

#define LL_READ (LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR)
#define LL_WRITE                                                               \
  (LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR |             \
   LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_DIR |              \
   LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SYM |                 \
   LANDLOCK_ACCESS_FS_REFER | LANDLOCK_ACCESS_FS_TRUNCATE)
/* The only rights a rule on a file, not a folder, may carry. */
#define LL_FILE                                                                \
  (LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE |                \
   LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_TRUNCATE |                \
   LANDLOCK_ACCESS_FS_IOCTL_DEV)
/* Every right of ABI 1. Device files, sockets and pipes stay denied. */
#define LL_ABI1                                                                \
  (LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE |                \
   LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR |                \
   LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE |            \
   LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR |                \
   LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK |                \
   LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK |              \
   LANDLOCK_ACCESS_FS_MAKE_SYM)

/* The rights the running kernel can enforce, or 0 without Landlock. */
static uint64_t landlock_handled(int *abi_out) {
  const long abi = syscall(__NR_landlock_create_ruleset, NULL, (size_t) 0,
                           (uint32_t) LANDLOCK_CREATE_RULESET_VERSION);
  uint64_t fs = LL_ABI1;

  *abi_out = abi > 0 ? (int) abi : 0;
  if (abi < 1)
    return 0;
  if (abi >= 2)
    fs |= LANDLOCK_ACCESS_FS_REFER;
  if (abi >= 3)
    fs |= LANDLOCK_ACCESS_FS_TRUNCATE;
  if (abi >= 5)
    fs |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
  return fs;
}

static uint64_t landlock_rights(unsigned int access) {
  uint64_t r = 0;

  if ((access & HTS_SANDBOX_READ) != 0)
    r |= LL_READ;
  if ((access & HTS_SANDBOX_WRITE) == HTS_SANDBOX_WRITE)
    r |= LL_WRITE;
  if ((access & HTS_SANDBOX_EXEC) == HTS_SANDBOX_EXEC)
    r |= LANDLOCK_ACCESS_FS_EXECUTE;
  return r;
}

/* Adds one rule to the ruleset. HTS_FALSE leaves why in err. */
static hts_boolean landlock_add(int ruleset, uint64_t handled,
                                const hts_sandbox_rule *rule, hts_buf err) {
  struct landlock_path_beneath_attr pb;
  struct stat st;
  char errbuf[HTS_STRERROR_SIZE];
  long rc;
  const int fd = open(rule->path, O_PATH | O_CLOEXEC);

  if (fd < 0) {
    if (errno_is_absent(errno))
      return HTS_TRUE;
    hts_buf_printf_clip(err, "cannot open %s: %s", rule->path,
                        hts_strerror(errno, HTS_BUF(errbuf)));
    return HTS_FALSE;
  }
  memset(&pb, 0, sizeof(pb));
  pb.parent_fd = fd;
  pb.allowed_access = landlock_rights(rule->access) & handled;
  if (fstat(fd, &st) == 0 && !S_ISDIR(st.st_mode))
    pb.allowed_access &= LL_FILE;
  rc = pb.allowed_access == 0 ? 0
                              : syscall(__NR_landlock_add_rule, ruleset,
                                        LANDLOCK_RULE_PATH_BENEATH, &pb, 0);
  if (rc != 0) {
    hts_buf_printf_clip(err, "cannot allow %s: %s", rule->path,
                        hts_strerror(errno, HTS_BUF(errbuf)));
  }
  close(fd);
  return rc == 0 ? HTS_TRUE : HTS_FALSE;
}

static hts_sandbox_result sandbox_apply_os(const hts_sandbox_policy *p,
                                           hts_buf err) {
  struct landlock_ruleset_attr attr;
  char errbuf[HTS_STRERROR_SIZE];
  int abi;
  int ruleset;
  size_t i;
  const uint64_t handled = landlock_handled(&abi);

  /* ENOSYS or EOPNOTSUPP: built without Landlock, or off at boot. */
  if (handled == 0)
    return HTS_SANDBOX_UNSUPPORTED;
  memset(&attr, 0, sizeof(attr));
  attr.handled_access_fs = handled;
#ifdef LANDLOCK_SCOPE_SIGNAL
  if (abi >= 6)
    attr.scoped = LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET | LANDLOCK_SCOPE_SIGNAL;
#endif
  ruleset = (int) syscall(__NR_landlock_create_ruleset, &attr, sizeof(attr),
                          (uint32_t) 0);
  if (ruleset < 0) {
    hts_buf_printf_clip(err, "cannot create the Landlock ruleset: %s",
                        hts_strerror(errno, HTS_BUF(errbuf)));
    return HTS_SANDBOX_FAILED;
  }
  for (i = 0; i < TypedArraySize(p->rules); i++) {
    if (!landlock_add(ruleset, handled, &TypedArrayNth(p->rules, i), err)) {
      close(ruleset);
      return HTS_SANDBOX_FAILED;
    }
  }
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
      syscall(__NR_landlock_restrict_self, ruleset, (uint32_t) 0) != 0) {
    hts_buf_printf_clip(err, "cannot enforce the Landlock ruleset: %s",
                        hts_strerror(errno, HTS_BUF(errbuf)));
    close(ruleset);
    return HTS_SANDBOX_FAILED;
  }
  close(ruleset);
  return HTS_SANDBOX_APPLIED;
}

const char *hts_sandbox_backend(void) { return "landlock"; }

#elif defined(HTS_SANDBOX_PLEDGE)

/* Does p let the process start a program? */
static hts_boolean policy_runs_programs(const hts_sandbox_policy *p) {
  size_t i;

  for (i = 0; i < TypedArraySize(p->rules); i++) {
    if ((TypedArrayNth(p->rules, i).access & HTS_SANDBOX_EXEC) ==
        HTS_SANDBOX_EXEC)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Is path at or below dir, both canonical? */
static hts_boolean path_is_below(const char *path, const char *dir) {
  const size_t n = strlen(dir);

  if (strncmp(path, dir, n) != 0)
    return HTS_FALSE;
  return path[n] == '\0' || path[n] == '/' || (n > 0 && dir[n - 1] == '/')
             ? HTS_TRUE
             : HTS_FALSE;
}

/* The canonical form of a path, or the path itself when it is missing. */
static void canonical(const char *path, char dst[PATH_MAX]) {
  if (realpath(path, dst) == NULL)
    strclipbuff(dst, PATH_MAX, path);
}

static hts_sandbox_result sandbox_apply_os(const hts_sandbox_policy *p,
                                           hts_buf err) {
  const hts_boolean exec = policy_runs_programs(p);
  /* proc: without it, a fork() kills the process rather than failing. */
  const char *const promises =
      exec ? "stdio rpath wpath cpath fattr inet dns proc exec"
           : "stdio rpath wpath cpath fattr inet dns proc";
  char errbuf[HTS_STRERROR_SIZE];
  size_t i, j;

  for (i = 0; i < TypedArraySize(p->rules); i++) {
    const hts_sandbox_rule *const rule = &TypedArrayNth(p->rules, i);
    char self[PATH_MAX];
    char perms[8];
    unsigned int access = rule->access;

    /* unveil() lets the deepest path win, Landlock adds them up: add up the
       parents here so both read a policy the same way. */
    canonical(rule->path, self);
    for (j = 0; j < TypedArraySize(p->rules); j++) {
      char other[PATH_MAX];

      canonical(TypedArrayNth(p->rules, j).path, other);
      if (path_is_below(self, other))
        access |= TypedArrayNth(p->rules, j).access;
    }
    strcpybuff(perms, "r");
    if ((access & HTS_SANDBOX_WRITE) == HTS_SANDBOX_WRITE)
      strcatbuff(perms, "wc");
    if ((access & HTS_SANDBOX_EXEC) == HTS_SANDBOX_EXEC)
      strcatbuff(perms, "x");
    if (unveil(rule->path, perms) != 0 && !errno_is_absent(errno)) {
      hts_buf_printf_clip(err, "cannot unveil %s: %s", rule->path,
                          hts_strerror(errno, HTS_BUF(errbuf)));
      return HTS_SANDBOX_FAILED;
    }
  }
  if (unveil(NULL, NULL) != 0 ||
      pledge(promises, exec ? promises : NULL) != 0) {
    hts_buf_printf_clip(err, "cannot pledge: %s",
                        hts_strerror(errno, HTS_BUF(errbuf)));
    return HTS_SANDBOX_FAILED;
  }
  return HTS_SANDBOX_APPLIED;
}

const char *hts_sandbox_backend(void) { return "pledge"; }

#else

static hts_sandbox_result sandbox_apply_os(const hts_sandbox_policy *p,
                                           hts_buf err) {
  (void) p;
  (void) err;
  return HTS_SANDBOX_UNSUPPORTED;
}

const char *hts_sandbox_backend(void) { return NULL; }

#endif

hts_sandbox_result hts_sandbox_apply(const hts_sandbox_policy *p, hts_buf err) {
  hts_buf_cpy(err, "");
  return sandbox_apply_os(p, err);
}
