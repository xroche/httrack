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
#include <sys/wait.h>
#endif

/* -#test=sandboxpolicy: how rules add up, without applying them. */
static int st_sandboxpolicy(httrackp *opt, int argc, char **argv) {
  hts_sandbox_policy p;
  size_t i;

  hts_sandbox_init(&p);
  printf("empty: %s\n",
         hts_sandbox_allow(&p, "", HTS_SANDBOX_READ) ? "taken" : "refused");
  if (!hts_sandbox_allow(&p, "/a", HTS_SANDBOX_READ) ||
      !hts_sandbox_allow(&p, "/b", HTS_SANDBOX_WRITE) ||
      !hts_sandbox_allow(&p, "/a", HTS_SANDBOX_EXEC) ||
      !hts_sandbox_allow(&p, "/b", HTS_SANDBOX_READ)) {
    hts_sandbox_free(&p);
    return 1;
  }
  for (i = 0; i < TypedArraySize(p.rules); i++) {
    const hts_sandbox_rule *const r = &TypedArrayAt(p.rules, i);

    printf("%s %u\n", r->path, r->access);
  }
  hts_sandbox_free(&p);
  return 0;
}

#ifndef _WIN32
/* Prints "ok" when a file can be created at dir/name, else "denied". */
static void probe_write(const char *label, const char *dir, const char *name) {
  char path[HTS_URLMAXSIZE * 2];
  int fd;

  if (!hts_path_join(HTS_BUF(path), dir, name)) {
    printf("%s: too long\n", label);
    return;
  }
  fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  printf("%s: %s\n", label, fd >= 0 ? "ok" : "denied");
  if (fd >= 0)
    close(fd);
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
#endif

/* -#test=sandbox <noexec|exec> <allowed> <other>: confine a child process to
   the system plus <allowed>, then probe what it can still do. <allowed>/sub
   gets a read-only rule, which must not take its write right away. */
static int st_sandbox(httrackp *opt, int argc, char **argv) {
#ifndef _WIN32
  hts_sandbox_policy p;
  char sub[HTS_URLMAXSIZE * 2];
  hts_boolean exec;
  int status = -1;
  pid_t pid;

  if (argc != 3 ||
      (strcmp(argv[0], "exec") != 0 && strcmp(argv[0], "noexec") != 0)) {
    fprintf(stderr, "sandbox: takes <noexec|exec> <allowed> <other>\n");
    return 1;
  }
  exec = strcmp(argv[0], "exec") == 0 ? HTS_TRUE : HTS_FALSE;
  if (!hts_path_join(HTS_BUF(sub), argv[1], "sub"))
    return 1;
  fflush(stdout);
  pid = fork();
  if (pid == 0) {
    char err[256];
    hts_sandbox_result r;

    hts_sandbox_init(&p);
    if (!hts_sandbox_allow_system(&p, exec) ||
        !hts_sandbox_allow(&p, argv[1], HTS_SANDBOX_WRITE) ||
        !hts_sandbox_allow(&p, sub, HTS_SANDBOX_READ))
      _exit(1);
    r = hts_sandbox_apply(&p, HTS_BUF(err));
    hts_sandbox_free(&p);
    switch (r) {
    case HTS_SANDBOX_UNSUPPORTED:
      printf("sandbox: unsupported\n");
      fflush(stdout);
      _exit(0);
    case HTS_SANDBOX_FAILED:
      printf("sandbox: failed: %s\n", err);
      fflush(stdout);
      _exit(1);
    case HTS_SANDBOX_APPLIED:
      break;
    }
    printf("sandbox: applied %s\n", hts_sandbox_backend());
    probe_write("write-allowed", argv[1], "probe");
    probe_write("write-nested", sub, "probe");
    probe_write("write-other", argv[2], "probe");
    probe_read("read-system", "/etc/hosts");
    probe_read("read-other", argv[2]);
    probe_exec();
    fflush(stdout);
    _exit(0);
  }
  if (pid < 0 || waitpid(pid, &status, 0) != pid)
    return 1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#else
  printf("sandbox: unsupported\n");
  return 0;
#endif
}

const struct selftest_entry selftests_sandbox[] = {
    {"sandboxpolicy", "", "how sandbox rules on one path add up",
     st_sandboxpolicy},
    {"sandbox", "<noexec|exec> <allowed> <other>",
     "confine a child process and probe what it can still do", st_sandbox},
    {NULL, NULL, NULL, NULL},
};
