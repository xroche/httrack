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
#include "htsthread.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <dirent.h>
#endif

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

#include <limits.h>

#if defined(HTS_SANDBOX_LANDLOCK) || defined(HTS_SANDBOX_PLEDGE)
#include <pwd.h>
#include <unistd.h>
#endif

#ifdef HTS_SANDBOX_LANDLOCK
#include <fcntl.h>
#include <stdint.h>
#include <sys/prctl.h>
#endif

/* A sanitized build reads /proc at exit and writes its own log. */
#if defined(__SANITIZE_ADDRESS__)
#define HTS_SANDBOX_SANITIZED
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) ||     \
    __has_feature(leak_sanitizer)
#define HTS_SANDBOX_SANITIZED
#endif
#endif

#ifdef HTS_SANDBOX_PLEDGE
#include <pthread.h>
#include <pthread_np.h>
#endif

void hts_sandbox_init(hts_sandbox_policy *p) { memset(p, 0, sizeof(*p)); }

void hts_sandbox_free(hts_sandbox_policy *p) {
  size_t i;

  for (i = 0; i < TypedArraySize(p->rules); i++)
    freet(TypedArrayAt(p->rules, i).path);
  TypedArrayFree(p->rules);
}

#ifndef _WIN32
/* Does err say the path is missing or unreachable, so the policy skips it? */
static hts_boolean errno_is_absent(int err) {
  return err == ENOENT || err == ENOTDIR || err == EACCES || err == ELOOP;
}

/* realpath() into real[HTS_PATH_MAX], or NULL with ENAMETOOLONG when it does
   not fit: without PATH_MAX, a libc may write past a fixed buffer. */
static char *real_path(const char *path, char *real) {
  char *resolved = realpath(path, NULL);
  size_t len;

  if (resolved == NULL)
    return NULL;
  len = strlen(resolved);
  if (len >= HTS_PATH_MAX) {
    freet(resolved);
    errno = ENAMETOOLONG;
    return NULL;
  }
  memcpy(real, resolved, len + 1);
  freet(resolved);
  return real;
}

hts_boolean hts_path_resolve_planned(const char *path, char *real) {
  char head[HTS_PATH_MAX];
  const char *rest;
  const size_t len = strlen(path);
  struct stat st;

  if (len >= sizeof(head))
    return HTS_FALSE;
  memcpy(head, path, len + 1);
  /* The longest prefix that exists goes through its links. */
  while (real_path(head[0] != '\0' ? head : ".", real) == NULL) {
    char *const slash = strrchr(head, '/');

    if (!errno_is_absent(errno) || head[0] == '\0')
      return HTS_FALSE;
    if (slash == NULL)
      head[0] = '\0';
    else if (slash == head)
      head[1] = '\0';
    else
      *slash = '\0';
  }
  /* The crawl creates the missing names as folders, so each goes below a
     folder. */
  for (rest = path + strlen(head); *rest != '\0';) {
    const size_t n = strcspn(rest, "/");
    const size_t used = strlen(real);

    if (stat(real, &st) == 0 && !S_ISDIR(st.st_mode))
      return HTS_FALSE;

    if (n == 2 && rest[0] == '.' && rest[1] == '.') {
      char *const slash = strrchr(real, '/');

      if (slash == real)
        slash[1] = '\0';
      else
        *slash = '\0';
    } else if (n > 0 && !(n == 1 && rest[0] == '.')) {
      const size_t sep = real[used - 1] == '/' ? 0 : 1;

      if (n >= HTS_PATH_MAX - used - sep)
        return HTS_FALSE;
      if (sep != 0)
        real[used] = '/';
      memcpy(real + used + sep, rest, n);
      real[used + sep + n] = '\0';
      /* A name the crawl did not create, such as a link, resolves again. */
      if (lstat(real, &st) == 0) {
        char again[HTS_PATH_MAX];

        if (real_path(real, again) == NULL)
          return HTS_FALSE;
        memcpy(real, again, strlen(again) + 1);
      }
    }
    rest += n;
    while (*rest == '/')
      rest++;
  }
  return HTS_TRUE;
}

void hts_folder_links(const char *folder, hts_link_fn fn, void *arg) {
  const char *const base = folder[0] != '\0' ? folder : ".";
  DIR *const dir = opendir(base);
  const struct dirent *e;

  if (dir == NULL)
    return;
  while ((e = readdir(dir)) != NULL) {
    char BIGSTK path[HTS_URLMAXSIZE * 2];
    struct stat st;

    if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 &&
        hts_path_join(HTS_BUF(path), base, e->d_name) &&
        lstat(path, &st) == 0 && S_ISLNK(st.st_mode))
      fn(arg, path, stat(path, &st) == 0 ? &st : NULL);
  }
  closedir(dir);
}

#endif

#if defined(HTS_SANDBOX_LANDLOCK) || defined(HTS_SANDBOX_PLEDGE)
/* Is path the same file as st? */
static hts_boolean same_file(const char *path, const struct stat *st) {
  struct stat other;

  return stat(path, &other) == 0 && other.st_dev == st->st_dev &&
                 other.st_ino == st->st_ino
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Is st the folder dir, which this walk truncates, or a folder above it
   other than the root? */
static hts_boolean holds_dir(char *dir, const struct stat *st) {
  char *slash;

  for (;;) {
    if (same_file(dir, st))
      return HTS_TRUE;
    if ((slash = strrchr(dir, '/')) == NULL || slash == dir)
      return HTS_FALSE;
    *slash = '\0';
  }
}

/* Is st the folder home, or a folder above it other than the root? Both the
   path as written and the one its links lead to count. */
static hts_boolean holds_home(const char *home, const struct stat *st) {
  char dir[HTS_PATH_MAX];
  const size_t len = home != NULL ? strlen(home) : 0;

  if (len == 0 || len >= sizeof(dir))
    return HTS_FALSE;
  memcpy(dir, home, len + 1);
  return holds_dir(dir, st) ||
                 (real_path(home, dir) != NULL && holds_dir(dir, st))
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Can path be resolved, as an open() at apply time needs? */
static hts_boolean path_resolves(const char *path) {
  char real[HTS_PATH_MAX];

  return hts_path_resolve_planned(path, real);
}

/* Is path the root folder, or a folder holding the home folder? A path that
   cannot be resolved counts as one. */
static hts_boolean holds_root_or_home(const char *path) {
  const struct passwd *const pw = getpwuid(getuid());
  char real[HTS_PATH_MAX];
  struct stat st;

  if (!hts_path_resolve_planned(path, real))
    return HTS_TRUE;
  if (stat(real, &st) != 0)
    return HTS_FALSE;
  return same_file("/", &st) || holds_home(getenv("HOME"), &st) ||
                 (pw != NULL && holds_home(pw->pw_dir, &st))
             ? HTS_TRUE
             : HTS_FALSE;
}
#else
static hts_boolean path_resolves(const char *path) {
  (void) path;
  return HTS_TRUE;
}

static hts_boolean holds_root_or_home(const char *path) {
  (void) path;
  return HTS_FALSE;
}
#endif

hts_boolean hts_sandbox_allow(hts_sandbox_policy *p, const char *path,
                              hts_sandbox_access access) {
  hts_sandbox_rule rule;
  size_t i;

  if (path == NULL || path[0] == '\0')
    return HTS_FALSE;
  if (!path_resolves(path) ||
      ((access & HTS_SANDBOX_WRITE) == HTS_SANDBOX_WRITE &&
       holds_root_or_home(path)))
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

#ifdef HTS_SANDBOX_SANITIZED
/* Grants what the sanitizer runtime needs: /proc, and the folder of each
   log_path its options name. */
static hts_boolean allow_sanitizer(hts_sandbox_policy *p) {
  static const char *const vars[] = {"ASAN_OPTIONS", "LSAN_OPTIONS",
                                     "MSAN_OPTIONS", "UBSAN_OPTIONS"};
  static const char key[] = "log_path=";
  size_t i;

  if (!hts_sandbox_allow(p, "/proc", HTS_SANDBOX_READ))
    return HTS_FALSE;
  for (i = 0; i < sizeof(vars) / sizeof(vars[0]); i++) {
    const char *at = getenv(vars[i]), *next;
    hts_span rest, path;
    char dir[HTS_URLMAXSIZE * 2];

    if (at == NULL || (at = strstr(at, key)) == NULL)
      continue;
    /* The runtime takes the last one. */
    while ((next = strstr(at + 1, key)) != NULL)
      at = next;
    rest = hts_span_of(at + sizeof(key) - 1);
    path = hts_span_take_until(&rest, ":");
    while (path.len > 0 && path.p[path.len - 1] != '/')
      path.len--;
    /* A log folder that is the root or holds home stays out. */
    if (path.len > 1 &&
        hts_buf_put_span(HTS_BUF(dir), hts_span_at(path.p, path.len - 1)))
      (void) !hts_sandbox_allow(p, dir, HTS_SANDBOX_WRITE);
  }
  return HTS_TRUE;
}
#endif

hts_boolean hts_sandbox_allow_system(hts_sandbox_policy *p,
                                     hts_boolean run_programs) {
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
  static const char *const data[] = {
      "/etc", "/etc/resolv.conf", "/var/lib/ca-certificates", "/dev/urandom"};
  static const char *const cert_vars[] = {"SSL_CERT_FILE", "SSL_CERT_DIR"};
  size_t i;

  /* tmpfile() uses /tmp whatever TMPDIR says. */
  if (!hts_sandbox_allow(p, "/tmp", HTS_SANDBOX_WRITE) ||
      !hts_sandbox_allow(p, "/dev/null", HTS_SANDBOX_WRITE))
    return HTS_FALSE;
#ifdef HTS_SANDBOX_SANITIZED
  if (!allow_sanitizer(p))
    return HTS_FALSE;
#endif
  if (!p->confine_reads && !p->confine_exec)
    return HTS_TRUE;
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

    /* The environment must not open the whole disk to reads. */
    if (v != NULL && v[0] != '\0' && !holds_root_or_home(v) &&
        !hts_sandbox_allow(p, v, HTS_SANDBOX_READ))
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

#ifdef HTS_SANDBOX_LANDLOCK

/* A newer kernel defines these rights, with fixed ABI values. */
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
/* The kernel accepts only these rights in a rule on a file. */
#define LL_FILE                                                                \
  (LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE |                \
   LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_TRUNCATE |                \
   LANDLOCK_ACCESS_FS_IOCTL_DEV)
/* These rights change the file system. Device files, sockets and pipes are
   never granted. */
#define LL_CHANGE                                                              \
  (LL_WRITE | LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_SOCK |    \
   LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK)

/* Returns the Landlock ABI of the running kernel, or 0 without Landlock. */
static int landlock_abi(void) {
  const long abi = syscall(__NR_landlock_create_ruleset, NULL, (size_t) 0,
                           (uint32_t) LANDLOCK_CREATE_RULESET_VERSION);

  return abi > 0 ? (int) abi : 0;
}

/* Returns the rights p confines, which are the only ones the kernel checks. */
static uint64_t landlock_handled(const hts_sandbox_policy *p, int abi) {
  uint64_t fs = LL_CHANGE;

  if (p->confine_reads) {
    fs |= LL_READ;
    if (abi >= 5)
      fs |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
  }
  if (p->confine_exec)
    fs |= LANDLOCK_ACCESS_FS_EXECUTE;
  return fs;
}

static uint64_t landlock_rights(unsigned int access) {
  uint64_t r = LL_READ;

  if ((access & HTS_SANDBOX_WRITE) == HTS_SANDBOX_WRITE)
    r |= LL_WRITE;
  if ((access & HTS_SANDBOX_EXEC) == HTS_SANDBOX_EXEC)
    r |= LANDLOCK_ACCESS_FS_EXECUTE;
  return r;
}

/* Adds one rule to the ruleset. HTS_FALSE leaves why in msg. */
static hts_boolean landlock_add(int ruleset, uint64_t handled,
                                const hts_sandbox_rule *rule, hts_buf msg) {
  struct landlock_path_beneath_attr pb;
  struct stat st;
  char errbuf[HTS_STRERROR_SIZE];
  long rc;
  const int fd = open(rule->path, O_PATH | O_CLOEXEC);

  if (fd < 0) {
    if (errno_is_absent(errno))
      return HTS_TRUE;
    hts_buf_printf_clip(msg, "cannot open %s: %s", rule->path,
                        hts_strerror(errno, HTS_BUF(errbuf)));
    return HTS_FALSE;
  }
  memset(&pb, 0, sizeof(pb));
  pb.parent_fd = fd;
  pb.allowed_access = landlock_rights(rule->access) & handled;
  if (fstat(fd, &st) == 0 && !S_ISDIR(st.st_mode))
    pb.allowed_access &= LL_FILE;
  /* A read rule means nothing when reads are not confined. */
  rc = pb.allowed_access == 0 ? 0
                              : syscall(__NR_landlock_add_rule, ruleset,
                                        LANDLOCK_RULE_PATH_BENEATH, &pb, 0);
  if (rc != 0) {
    hts_buf_printf_clip(msg, "cannot allow %s: %s", rule->path,
                        hts_strerror(errno, HTS_BUF(errbuf)));
  }
  close(fd);
  return rc == 0 ? HTS_TRUE : HTS_FALSE;
}

static hts_boolean sandbox_supported_os(hts_buf msg) {
  const int abi = landlock_abi();

  if (syscall(SYS_gettid) != getpid()) {
    hts_buf_cpy(msg, "the engine does not run on the main thread");
    return HTS_FALSE;
  }
  /* ABI 0 means no Landlock. Before ABI 3, Landlock cannot stop a truncate
     outside the rules. */
  if (abi < 3) {
    hts_buf_printf_clip(msg, "the kernel has Landlock ABI %d, and 3 is needed",
                        abi);
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Builds the ruleset of p without enforcing it. Returns its descriptor, or -1
   with why in msg. */
static int landlock_build(const hts_sandbox_policy *p, int abi, hts_buf msg) {
  struct landlock_ruleset_attr attr;
  char errbuf[HTS_STRERROR_SIZE];
  int ruleset;
  size_t i;
  const uint64_t handled = landlock_handled(p, abi);

  memset(&attr, 0, sizeof(attr));
  attr.handled_access_fs = handled;
#ifdef LANDLOCK_SCOPE_SIGNAL
  if (abi >= 6)
    attr.scoped = LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET | LANDLOCK_SCOPE_SIGNAL;
#endif
  ruleset = (int) syscall(__NR_landlock_create_ruleset, &attr, sizeof(attr),
                          (uint32_t) 0);
  if (ruleset < 0) {
    hts_buf_printf_clip(msg, "cannot create the Landlock ruleset: %s",
                        hts_strerror(errno, HTS_BUF(errbuf)));
    return -1;
  }
  for (i = 0; i < TypedArraySize(p->rules); i++) {
    if (!landlock_add(ruleset, handled, &TypedArrayNth(p->rules, i), msg)) {
      close(ruleset);
      return -1;
    }
  }
  return ruleset;
}

static hts_sandbox_result sandbox_apply_os(const hts_sandbox_policy *p,
                                           hts_buf msg) {
  char errbuf[HTS_STRERROR_SIZE];
  int ruleset;
  const int abi = landlock_abi();

  if (!sandbox_supported_os(msg))
    return HTS_SANDBOX_UNSUPPORTED;
  /* Nothing is enforced yet, so the process is unchanged. */
  if ((ruleset = landlock_build(p, abi, msg)) < 0)
    return HTS_SANDBOX_UNSUPPORTED;
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
      syscall(__NR_landlock_restrict_self, ruleset, (uint32_t) 0) != 0) {
    hts_buf_printf_clip(msg, "cannot enforce the Landlock ruleset: %s",
                        hts_strerror(errno, HTS_BUF(errbuf)));
    close(ruleset);
    return HTS_SANDBOX_FAILED;
  }
  close(ruleset);
  hts_buf_printf_clip(msg, "Landlock ABI %d", abi);
  return HTS_SANDBOX_APPLIED;
}

#elif defined(HTS_SANDBOX_PLEDGE)

/* Is path at or below dir, both canonical? */
static hts_boolean path_is_below(const char *path, const char *dir) {
  const size_t n = strlen(dir);

  if (strncmp(path, dir, n) != 0)
    return HTS_FALSE;
  return path[n] == '\0' || path[n] == '/' || (n > 0 && dir[n - 1] == '/')
             ? HTS_TRUE
             : HTS_FALSE;
}

static hts_boolean sandbox_supported_os(hts_buf msg) {
  if (pthread_main_np() != 1) {
    hts_buf_cpy(msg, "the engine does not run on the main thread");
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Frees the n canonical paths of real, then real itself. */
static void free_paths(char **real, size_t n) {
  size_t i;

  for (i = 0; i < n; i++)
    freet(real[i]);
  freet(real);
}

static hts_sandbox_result sandbox_apply_os(const hts_sandbox_policy *p,
                                           hts_buf msg) {
  const size_t n = TypedArraySize(p->rules);
  hts_boolean any_exec = HTS_FALSE;
  char errbuf[HTS_STRERROR_SIZE];
  char **real;
  size_t i, j;

  if (!sandbox_supported_os(msg))
    return HTS_SANDBOX_UNSUPPORTED;
  /* Resolved before the first unveil() hides them. A missing one stays NULL. */
  real = calloct(n + 1, sizeof(*real));
  if (real == NULL) {
    hts_buf_cpy(msg, "out of memory");
    return HTS_SANDBOX_FAILED;
  }
  for (i = 0; i < n; i++) {
    char buf[HTS_PATH_MAX];

    if (real_path(TypedArrayNth(p->rules, i).path, buf) != NULL &&
        (real[i] = strdupt(buf)) == NULL) {
      free_paths(real, n);
      hts_buf_cpy(msg, "out of memory");
      return HTS_SANDBOX_FAILED;
    }
  }
  for (i = 0; i < n; i++) {
    char perms[8];
    unsigned int access = TypedArrayNth(p->rules, i).access;

    if (real[i] == NULL)
      continue;
    /* unveil() lets the deepest path win but Landlock adds rules up, so add
       up the parents here. */
    for (j = 0; j < n; j++) {
      if (real[j] != NULL && path_is_below(real[i], real[j]))
        access |= TypedArrayNth(p->rules, j).access;
    }
    strcpybuff(perms, "r");
    if (!p->confine_exec)
      strcatbuff(perms, "x");
    if ((access & HTS_SANDBOX_WRITE) == HTS_SANDBOX_WRITE)
      strcatbuff(perms, "wc");
    if ((access & HTS_SANDBOX_EXEC) == HTS_SANDBOX_EXEC) {
      if (p->confine_exec)
        strcatbuff(perms, "x");
      any_exec = HTS_TRUE;
    }
    if (unveil(real[i], perms) != 0 && !errno_is_absent(errno)) {
      hts_buf_printf_clip(msg, "cannot unveil %s: %s", real[i],
                          hts_strerror(errno, HTS_BUF(errbuf)));
      free_paths(real, n);
      return HTS_SANDBOX_FAILED;
    }
  }
  free_paths(real, n);
  /* What p does not confine stays open everywhere. */
  if (!p->confine_reads || !p->confine_exec) {
    const char *const root = !p->confine_reads && !p->confine_exec ? "rx"
                             : !p->confine_reads                   ? "r"
                                                                   : "x";

    if (unveil("/", root) != 0) {
      hts_buf_printf_clip(msg, "cannot unveil /: %s",
                          hts_strerror(errno, HTS_BUF(errbuf)));
      return HTS_SANDBOX_FAILED;
    }
  }
  if (unveil(NULL, NULL) != 0) {
    hts_buf_printf_clip(msg, "cannot lock unveil: %s",
                        hts_strerror(errno, HTS_BUF(errbuf)));
    return HTS_SANDBOX_FAILED;
  }
  if (p->restrict_syscalls) {
    /* Without the proc promise, fork() kills the process. The progress
       display needs tty. A program started by -V loses every unveil. */
    const char *const promises =
        any_exec ? "stdio rpath wpath cpath fattr inet dns tty proc exec"
                 : "stdio rpath wpath cpath fattr inet dns tty proc";

    if (pledge(promises, NULL) != 0) {
      hts_buf_printf_clip(msg, "cannot pledge: %s",
                          hts_strerror(errno, HTS_BUF(errbuf)));
      return HTS_SANDBOX_FAILED;
    }
    hts_buf_cpy(msg, "unveil and pledge");
  } else {
    hts_buf_cpy(msg, "unveil");
  }
  return HTS_SANDBOX_APPLIED;
}

#else

static hts_boolean sandbox_supported_os(hts_buf msg) {
  hts_buf_cpy(msg, "this system has no sandbox httrack can use");
  return HTS_FALSE;
}

static hts_sandbox_result sandbox_apply_os(const hts_sandbox_policy *p,
                                           hts_buf msg) {
  (void) p;
  return sandbox_supported_os(msg) ? HTS_SANDBOX_APPLIED
                                   : HTS_SANDBOX_UNSUPPORTED;
}

#endif

hts_boolean hts_sandbox_supported(hts_buf msg) {
  hts_buf_cpy(msg, "");
  return sandbox_supported_os(msg);
}

/* Per thread, because Landlock confines only the thread that applied it. */
static HTS_THREAD_LOCAL char confined_by[64];

const char *hts_sandbox_confined_by(void) { return confined_by; }

hts_sandbox_result hts_sandbox_apply(const hts_sandbox_policy *p, hts_buf msg) {
  hts_sandbox_result r;
  size_t i;

  hts_buf_cpy(msg, "");
  /* A folder missing at grant time may exist now, and be the home folder. */
  for (i = 0; i < TypedArraySize(p->rules); i++) {
    const hts_sandbox_rule *const rule = &TypedArrayAt(p->rules, i);

    if ((rule->access & HTS_SANDBOX_WRITE) == HTS_SANDBOX_WRITE &&
        holds_root_or_home(rule->path)) {
      hts_buf_printf_clip(msg, "%s is the root or holds the home folder",
                          rule->path);
      return HTS_SANDBOX_UNSUPPORTED;
    }
  }
  r = sandbox_apply_os(p, msg);
  if (r == HTS_SANDBOX_APPLIED)
    strclipbuff(confined_by, sizeof(confined_by), msg.p);
  return r;
}

const char *hts_dirname_of(hts_buf dst, const char *path) {
  char catbuff[CATBUFF_SIZE];
  const char *slashed, *sep;
  size_t len;

  if (path == NULL)
    return NULL;
  slashed = fslash(HTS_BUF(catbuff), path);
  if ((sep = strrchr(slashed, '/')) == NULL)
    return NULL;
  len = (size_t) (sep - slashed) + 1;
  return hts_buf_put_span(dst, hts_span_at(slashed, len)) ? dst.p : NULL;
}

/* Call fn on the folder holding file, the current folder when it names none.
   HTS_FALSE when fn returns it or the folder does not fit. */
static hts_boolean write_folder_of(const char *file, hts_write_folder_fn fn,
                                   void *arg) {
  char BIGSTK dir[HTS_URLMAXSIZE * 2];

  if (hts_dirname_of(HTS_BUF(dir), file) == NULL) {
    if (strchr(file, '/') != NULL || strchr(file, '\\') != NULL)
      return HTS_FALSE;
    dir[0] = '\0';
  }
  return fn(arg, dir, HTS_FALSE);
}

hts_boolean hts_write_folders(const httrackp *opt, hts_write_folder_fn fn,
                              void *arg) {
  const char *const warc = StringBuff(opt->warc_file);
  char BIGSTK mirror[HTS_URLMAXSIZE * 2];

  if (!fn(arg, StringBuff(opt->path_html), HTS_TRUE) ||
      !fn(arg, StringBuff(opt->path_log), HTS_TRUE))
    return HTS_FALSE;
  /* the top index goes in the folder above the mirror path as written */
  if (opt->dir_topindex) {
    char *slash;

    if (!hts_buf_try_cpy(HTS_BUF(mirror), StringBuff(opt->path_html)))
      return HTS_FALSE;
    (void) hts_striplastchar(mirror, '/');
    if ((slash = strrchr(mirror, '/')) != NULL) {
      slash[1] = '\0';
      if (!fn(arg, mirror, HTS_FALSE))
        return HTS_FALSE;
    }
  }
  if (StringNotEmpty(opt->cookies_file) &&
      !write_folder_of(StringBuff(opt->cookies_file), fn, arg))
    return HTS_FALSE;
  /* a WARC name with no folder lands in the mirror */
  return (strchr(warc, '/') == NULL && strchr(warc, '\\') == NULL) ||
         write_folder_of(warc, fn, arg);
}
