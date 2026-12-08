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
/* File: htssandbox_selftest.c subroutines:                     */
/*       self-tests for the process sandbox                     */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include "htssandbox.h"

#ifndef _WIN32
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifndef _WIN32
/* Prints "ok" when a file can be created at dir/name, then truncated, else
   "denied". */
static void probe_write(const char *label, const char *dir, const char *name) {
  char path[HTS_URLMAXSIZE * 2];
  int fd;

  if (!hts_path_join(HTS_BUF(path), dir, name)) {
    printf("%s: too long\n", label);
    return;
  }
  fd = open(path, O_WRONLY | O_CREAT, 0600);
  if (fd >= 0) {
    close(fd);
    fd = open(path, O_WRONLY | O_TRUNC);
  }
  printf("%s: %s\n", label, fd >= 0 ? "ok" : "denied");
  if (fd >= 0)
    close(fd);
}

/* Writes, truncates, renames dir/victim, which must exist, and makes then
   removes a folder beside it. Prints "ok" when all of it works, "denied"
   when none does, and "mixed" otherwise. */
static void probe_change(const char *label, const char *dir) {
  char victim[HTS_URLMAXSIZE * 2], moved[HTS_URLMAXSIZE * 2];
  char sub[HTS_URLMAXSIZE * 2];
  int fd, done = 0, tried = 0;

  if (!hts_path_join(HTS_BUF(victim), dir, "victim") ||
      !hts_path_join(HTS_BUF(moved), dir, "victim.moved") ||
      !hts_path_join(HTS_BUF(sub), dir, "made")) {
    printf("%s: too long\n", label);
    return;
  }
  fd = open(victim, O_WRONLY);
  tried++;
  if (fd >= 0) {
    done++;
    close(fd);
  }
  tried++;
  done += truncate(victim, 0) == 0;
  tried++;
  if (rename(victim, moved) == 0) {
    done++;
    (void) rename(moved, victim);
  }
  tried++;
  if (mkdir(sub, 0700) == 0) {
    done++;
    tried++;
    done += rmdir(sub) == 0;
  }
  printf("%s: %s\n", label,
         done == tried ? "ok"
         : done == 0   ? "denied"
                       : "mixed");
}

/* Prints "ok" when path can be opened for reading, else "denied". */
static void probe_read(const char *label, const char *path) {
  const int fd = open(path, O_RDONLY);

  printf("%s: %s\n", label, fd >= 0 ? "ok" : "denied");
  if (fd >= 0)
    close(fd);
}

/* Prints "ok" when /bin/sh runs and exits 0, else "denied". */
static void probe_exec(void) {
  char sh[] = "/bin/sh", dash_c[] = "-c", cmd[] = "exit 0";
  char *const argv[] = {sh, dash_c, cmd, NULL};
  int status = -1;
  pid_t pid;

  fflush(stdout);
  pid = fork();
  if (pid == 0) {
    execv(sh, argv);
    _exit(127);
  }
  if (pid < 0 || waitpid(pid, &status, 0) != pid) {
    printf("exec: no fork\n");
    return;
  }
  printf("exec: %s\n",
         WIFEXITED(status) && WEXITSTATUS(status) == 0 ? "ok" : "denied");
}

static void *read_confined_by(void *arg) {
  *(const char **) arg = hts_sandbox_confined_by();
  return NULL;
}

/* Prints whether this thread and another one see msg as the sandbox. */
static void probe_confined_by(const char *msg) {
  const char *other = "?";
  pthread_t t;

  printf("confined-by: %s\n",
         strcmp(hts_sandbox_confined_by(), msg) == 0 ? "same" : "other");
  if (pthread_create(&t, NULL, read_confined_by, &other) != 0 ||
      pthread_join(t, NULL) != 0)
    other = "?";
  printf("confined-by-thread: %s\n", *other == '\0' ? "none" : "some");
}
#endif

/* -#test=sandbox <writes|noexec|exec> <allowed> <other>: confine a child
   process to the system, <allowed> and a read-only <other>/ro, then probe what
   it can still do. "writes" confines only writes, as the default crawl does.
   <allowed>/sub also gets a read-only rule, and must stay writable. */
static int st_sandbox(httrackp *opt, int argc, char **argv) {
#ifndef _WIN32
  hts_sandbox_policy p;
  char sub[HTS_URLMAXSIZE * 2];
  char ro[HTS_URLMAXSIZE * 2];
  hts_boolean exec, writes_only;
  int status = -1;
  pid_t pid;

  if (argc != 3 ||
      (strcmp(argv[0], "exec") != 0 && strcmp(argv[0], "noexec") != 0 &&
       strcmp(argv[0], "writes") != 0)) {
    fprintf(stderr, "sandbox: takes <writes|noexec|exec> <allowed> <other>\n");
    return 1;
  }
  exec = strcmp(argv[0], "exec") == 0 ? HTS_TRUE : HTS_FALSE;
  writes_only = strcmp(argv[0], "writes") == 0 ? HTS_TRUE : HTS_FALSE;
  if (!hts_path_join(HTS_BUF(sub), argv[1], "sub") ||
      !hts_path_join(HTS_BUF(ro), argv[2], "ro"))
    return 1;
  fflush(stdout);
  pid = fork();
  if (pid == 0) {
    char msg[256];
    hts_sandbox_result r;

    hts_sandbox_init(&p);
    p.confine_reads = p.confine_exec = !writes_only;
    if (!hts_sandbox_allow_system(&p, exec) ||
        !hts_sandbox_allow(&p, argv[1], HTS_SANDBOX_WRITE) ||
        !hts_sandbox_allow(&p, argv[1], HTS_SANDBOX_READ) ||
        !hts_sandbox_allow(&p, sub, HTS_SANDBOX_READ) ||
        !hts_sandbox_allow(&p, ro, HTS_SANDBOX_READ))
      _exit(1);
    r = hts_sandbox_apply(&p, HTS_BUF(msg));
    hts_sandbox_free(&p);
    switch (r) {
    case HTS_SANDBOX_UNSUPPORTED:
      printf("sandbox: unsupported: %s\n", msg);
      fflush(stdout);
      _exit(0);
    case HTS_SANDBOX_FAILED:
      printf("sandbox: failed: %s\n", msg);
      fflush(stdout);
      _exit(1);
    case HTS_SANDBOX_APPLIED:
      break;
    }
    printf("sandbox: applied: %s\n", msg);
    probe_confined_by(msg);
    probe_write("write-allowed", argv[1], "probe");
    probe_write("write-nested", sub, "probe");
    probe_write("write-other", argv[2], "probe");
    probe_write("write-readonly", ro, "probe");
    probe_change("change-allowed", argv[1]);
    probe_change("change-other", argv[2]);
    probe_change("change-readonly", ro);
    probe_read("read-system", "/etc/hosts");
    probe_read("read-readonly", ro);
    probe_read("read-other", argv[2]);
    probe_exec();
    fflush(stdout);
    _exit(0);
  }
  if (pid < 0 || waitpid(pid, &status, 0) != pid)
    return 1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#else
  printf("sandbox: unsupported: no fork()\n");
  return 0;
#endif
}

const struct selftest_entry selftests_sandbox[] = {
    {"sandbox", "<writes|noexec|exec> <allowed> <other>",
     "confine a child process and probe what it can still do", st_sandbox},
    {NULL, NULL, NULL, NULL},
};
