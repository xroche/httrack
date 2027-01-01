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
/* File: -V user command runner                                 */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htscore.h"

/* after htscore.h, which is what pulls in config.h and so HAVE_PATHS_H */
#ifndef _WIN32
#include <sys/wait.h>
#ifdef HAVE_PATHS_H
#include <paths.h>
#endif
/* bionic has no /bin/sh, so take the system's own answer where it gives one. */
#ifndef _PATH_BSHELL
#define _PATH_BSHELL "/bin/sh"
#endif
#endif

#ifndef _WIN32
/* Shell quoting in force at the point of the template where "$0" appears. */
typedef enum {
  SHELL_CTX_PLAIN,  /* not inside quotes */
  SHELL_CTX_SINGLE, /* inside '...' */
  SHELL_CTX_DOUBLE  /* inside "..." */
} shell_ctx_t;
#endif

static hts_boolean usercommand_append_char(hts_buf dest, size_t *pos, char c) {
  return hts_buf_append(dest, pos, hts_span_at(&c, 1));
}

#ifndef _WIN32
/*
 * The spelling of the shell's first positional parameter that reads as one
 * literal word in "ctx", or NULL where no spelling does. The save name comes
 * from the crawled URL and htsname.c leaves ; ` $ & ' ( ) and spaces in it,
 * so the name is handed to the shell as $1 and never written into the command.
 */
static const char *usercommand_param(shell_ctx_t ctx) {
  switch (ctx) {
  case SHELL_CTX_PLAIN:
  case SHELL_CTX_DOUBLE:
    /* one word in or out of "..." */
    return "${1+\"$1\"}";
  case SHELL_CTX_SINGLE:
    /* close '...' around the parameter, which stays one word inside "..." too
     */
    return "'\"${1+\"$1\"}\"'";
  }
  return NULL;
}

/*
 * Why the construct at cmd[i] makes the shell read text again, or NULL.
 * "ctx" is where cmd[i] sits, PLAIN or DOUBLE. A template using $0 is held to
 * plain words, "..." and '...', which this scanner reads exactly as sh does.
 */
static const char *usercommand_reread(const char *cmd, size_t i,
                                      shell_ctx_t ctx) {
  static const char reread[] =
      "a template using $0 must not use `...`, $( ), ${ }, $[ ], (( )), "
      "[[ ]], <( ), >( ), $'...' or $\"...\", where the shell reads text "
      "again";
  const char c = cmd[i];
  const char next = cmd[i + 1];

  if (c == '`' || (c == '$' && strchr("([{", next) != NULL && next != '\0'))
    return reread;
  if (ctx == SHELL_CTX_PLAIN &&
      ((c == '$' && (next == '\'' || next == '\"')) ||
       (c == '(' && next == '(') || (c == '[' && next == '[') ||
       ((c == '<' || c == '>') && next == '(')))
    return reread;
  return NULL;
}
#endif

/* Name the cause of a refusal, so the user is told what to change. */
static int usercommand_refuse(const char **why, const char *reason) {
  if (why != NULL)
    *why = reason;
  return USERCOMMAND_EXPAND_REFUSED;
}

/* Why cmd.exe would not read "file" literally even between quotes, or NULL. */
static const char *usercommand_cmd_unsafe(const char *file) {
  size_t i;

  for (i = 0; file[i] != '\0'; i++) {
    switch (file[i]) {
    case '%':
      return "the file name holds a %, which cmd.exe expands even between "
             "quotes";
    case '!':
      /* expanded between quotes too when delayed expansion is on */
      return "the file name holds a !, which cmd.exe may expand even between "
             "quotes";
    case '\"':
      return "the file name holds a \", which would end its quotes";
    default:
      if ((unsigned char) file[i] < ' ')
        return "the file name holds a control character";
      break;
    }
  }
  return NULL;
}

/* Can a %VAR% or !VAR! of the template enclose the $0 at cmd[at]? */
static hts_boolean usercommand_cmd_spanned(const char *cmd, size_t at) {
  static const char marks[] = "%!";
  size_t k;

  for (k = 0; k < sizeof(marks) - 1; k++) {
    if (memchr(cmd, marks[k], at) != NULL &&
        strchr(cmd + at + 2, marks[k]) != NULL)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

int usercommand_expand_cmd(hts_buf dest, const char *cmd, const char *file,
                           const char **why) {
  /* These are the template quotes cmd /c strips, or (size_t) -1. */
  size_t drop_first = (size_t) -1, drop_last = (size_t) -1;
  hts_boolean quoted = HTS_FALSE;
  hts_boolean caret = HTS_FALSE;
  size_t pos = 0;
  size_t i;

  if (dest.size == 0)
    return USERCOMMAND_EXPAND_TOOLONG;
  dest.p[0] = '\0';
  if (strstr(cmd, "$0") == NULL) {
    return hts_buf_append(dest, &pos, hts_span_of(cmd))
               ? USERCOMMAND_EXPAND_OK
               : USERCOMMAND_EXPAND_TOOLONG;
  }
  {
    const char *const unsafe = usercommand_cmd_unsafe(file);

    if (unsafe != NULL)
      return usercommand_refuse(why, unsafe);
  }

  /* The template was written for cmd /c, which drops a leading quote and the
     line's last one. Drop them here, then wrap the line in a pair of our own,
     so that pair is always the one cmd /c strips. */
  i = strspn(cmd, " \t");
  if (cmd[i] == '\"') {
    drop_first = i;
    drop_last = (size_t) (strrchr(cmd, '\"') - cmd);
  }
  if (!usercommand_append_char(dest, &pos, '\"'))
    return USERCOMMAND_EXPAND_TOOLONG;
  for (i = 0; cmd[i] != '\0'; i++) {
    const char c = cmd[i];

    if (i == drop_first || i == drop_last)
      continue;
    if (c == '$' && cmd[i + 1] == '0') {
      /* the ^ would escape the quote opening the name */
      if (caret)
        return usercommand_refuse(why, "$0 must not follow a ^, which would "
                                       "escape the quote that opens it");
      if (usercommand_cmd_spanned(cmd, i))
        return usercommand_refuse(why, "$0 has a % or a ! on both sides, so "
                                       "cmd.exe could read the name as part "
                                       "of a variable; keep them on one side");
      /* delayed expansion drops the carets of a token holding a ! */
      if (strchr(file, '^') != NULL && strchr(cmd, '!') != NULL)
        return usercommand_refuse(why, "the file name holds a ^, which cmd.exe "
                                       "may drop in a template holding a !");
      if (!quoted && !usercommand_append_char(dest, &pos, '\"'))
        return USERCOMMAND_EXPAND_TOOLONG;
      if (!hts_buf_append(dest, &pos, hts_span_of(file)))
        return USERCOMMAND_EXPAND_TOOLONG;
      if (!quoted && !usercommand_append_char(dest, &pos, '\"'))
        return USERCOMMAND_EXPAND_TOOLONG;
      i++;
      continue;
    }
    /* Only " toggles quoting. Outside quotes ^ makes the next character
       literal, and inside them it is literal itself. */
    if (caret)
      caret = HTS_FALSE;
    else if (c == '\"')
      quoted = !quoted;
    else if (c == '^' && !quoted)
      caret = HTS_TRUE;
    if (!usercommand_append_char(dest, &pos, c))
      return USERCOMMAND_EXPAND_TOOLONG;
  }
  if (!usercommand_append_char(dest, &pos, '\"'))
    return USERCOMMAND_EXPAND_TOOLONG;
  return USERCOMMAND_EXPAND_OK;
}

/*
 * Rewrite the -V template "cmd" into "dest". On POSIX "$0" becomes the
 * shell's first positional parameter, which usercommand_exe() sets to the save
 * name. On Windows it becomes "file" quoted for cmd.exe. Returns
 * USERCOMMAND_EXPAND_OK, _TOOLONG, or _REFUSED with "*why" set. Except on OK,
 * "dest" holds a prefix that must not be run.
 */
int usercommand_expand(hts_buf dest, const char *cmd, const char *file,
                       const char **why) {
#ifdef _WIN32
  return usercommand_expand_cmd(dest, cmd, file, why);
#else
  static const char bracket[] = "$0 must not share a word with [ or ], which "
                                "bash may read as an array subscript";
  shell_ctx_t ctx = SHELL_CTX_PLAIN;
  hts_boolean escaped = HTS_FALSE;
  /* does the current shell word hold $0, and a [ or ] */
  hts_boolean word_param = HTS_FALSE;
  hts_boolean word_bracket = HTS_FALSE;
  /* did an unquoted $ just open a parameter, which a $0 would then extend */
  hts_boolean live_dollar = HTS_FALSE;
  /* is the current word the target of >& or <&, which bash expands again */
  hts_boolean dup_target = HTS_FALSE;
  hts_boolean word_empty = HTS_TRUE;
  hts_boolean after_redir = HTS_FALSE;
  const hts_boolean has_param = strstr(cmd, "$0") != NULL;
  size_t pos = 0;
  size_t i;

  (void) file; /* the name travels as a parameter, not in the command text */
  if (dest.size == 0)
    return USERCOMMAND_EXPAND_TOOLONG;
  dest.p[0] = '\0';
  /* a comment or a heredoc would hide a quote from the scanner */
  if (has_param && strchr(cmd, '\n') != NULL)
    return usercommand_refuse(why, "a template using $0 must fit on one line");
  for (i = 0; cmd[i] != '\0'; i++) {
    const char c = cmd[i];
    const hts_boolean was_escaped = escaped;
    const hts_boolean was_live = live_dollar;
    const hts_boolean was_redir = after_redir;

    if (c == '$' && cmd[i + 1] == '0') {
      if (live_dollar)
        return usercommand_refuse(why, "$0 must not follow a $, which would "
                                       "read it as another parameter");
      if (dup_target)
        return usercommand_refuse(why, "$0 must not be the target of >& or "
                                       "<&, which bash expands again");
      /* Drop a backslash an outer shell left, or it eats the parameter's first
         character. This keeps the documented -V "rm \$0" working. */
      if (escaped) {
        /* the flag is set only by a backslash this loop just emitted */
        assertf(pos > 0 && dest.p[pos - 1] == '\\');
        dest.p[--pos] = '\0';
      }
      if (!hts_buf_append(dest, &pos, hts_span_of(usercommand_param(ctx))))
        return USERCOMMAND_EXPAND_TOOLONG;
      escaped = HTS_FALSE;
      word_param = HTS_TRUE;
      word_empty = HTS_FALSE;
      if (word_bracket)
        return usercommand_refuse(why, bracket);
      i++;
      continue;
    }

    after_redir = HTS_FALSE;
    if (escaped) {
      escaped = HTS_FALSE;
      word_empty = HTS_FALSE;
    } else if (ctx == SHELL_CTX_SINGLE) {
      if (c == '\'')
        ctx = SHELL_CTX_PLAIN;
    } else if (c == '\\') {
      escaped = HTS_TRUE;
    } else {
      if (has_param) {
        const char *const reread = usercommand_reread(cmd, i, ctx);

        if (reread != NULL)
          return usercommand_refuse(why, reread);
        /* $1 holds the save name, so only the $0 we quote may read it */
        if (c == '$' && cmd[i + 1] != '\0' &&
            strchr("123456789*@", cmd[i + 1]) != NULL)
          return usercommand_refuse(why, "a template using $0 must not use "
                                         "$1 to $9, $* or $@, which hold "
                                         "the save name");
      }
      if (c == '\"')
        ctx = ctx == SHELL_CTX_DOUBLE ? SHELL_CTX_PLAIN : SHELL_CTX_DOUBLE;
      else if (ctx == SHELL_CTX_PLAIN && c == '\'')
        ctx = SHELL_CTX_SINGLE;
      else if (ctx == SHELL_CTX_PLAIN && strchr(" \t;&|<>()", c) != NULL) {
        /* the shell word ends; a blank before a word keeps its redirection */
        word_param = HTS_FALSE;
        word_bracket = HTS_FALSE;
        if (c != ' ' && c != '\t')
          dup_target = c == '&' && was_redir;
        else if (!word_empty)
          dup_target = HTS_FALSE;
        word_empty = HTS_TRUE;
        after_redir = c == '<' || c == '>';
      }
      if (strchr(" \t;&|<>()", c) == NULL || ctx != SHELL_CTX_PLAIN)
        word_empty = HTS_FALSE;
    }
    /* a backslash leaves the $ before it live, so "$\$0" is caught too */
    if (!(escaped && !was_escaped))
      live_dollar =
          c == '$' && !was_escaped && !was_live && ctx != SHELL_CTX_SINGLE;
    /* bash reads a subscript after quote removal, so any quoting counts */
    if (c == '[' || c == ']') {
      word_bracket = HTS_TRUE;
      if (word_param)
        return usercommand_refuse(why, bracket);
    }

    if (!usercommand_append_char(dest, &pos, c))
      return USERCOMMAND_EXPAND_TOOLONG;
  }

  return USERCOMMAND_EXPAND_OK;
#endif
}

#ifndef _WIN32
/* execv() does not write through its argv, but its prototype cannot say so. */
static char *usercommand_unconst(const char *s) {
  return (char *) (uintptr_t) s;
}

/*
 * Fill "argv" with the vector usercommand_exe() execs and return how many
 * entries precede its terminating NULL. "file" becomes the shell's $1, which
 * is what usercommand_expand() rewrote each "$0" of the template to.
 */
size_t usercommand_argv(char *argv[USERCOMMAND_ARGV_MAX], const char *command,
                        const char *file) {
  size_t n = 0;

  argv[n++] = usercommand_unconst("sh"); /* the shell's own argv[0] */
  argv[n++] = usercommand_unconst("-c");
  argv[n++] = usercommand_unconst(command);
  argv[n++] = usercommand_unconst("sh"); /* $0 within the command */
  argv[n++] = usercommand_unconst(file); /* $1 */
  argv[n] = NULL;
  return n;
}

/*
 * Run "command" with "sh -c", handing "file" to it as $1. Returns the shell's
 * exit status, or -1 when it could not be run. Not system(): that blocks
 * SIGINT and SIGQUIT in the calling thread and waits on any child, and
 * httrack runs this from its workers.
 */
static int usercommand_spawn(httrackp *opt, const char *command,
                             const char *file) {
  int status = 0;
  const pid_t pid = fork();

  if (pid == -1) {
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                  "User command not run, can not fork: %.64s", command);
    return -1;
  }
  if (pid == 0) {
    char *argv[USERCOMMAND_ARGV_MAX];

    (void) usercommand_argv(argv, command, file);
    execv(_PATH_BSHELL, argv);
    _exit(127);
  }
  while (waitpid(pid, &status, 0) == -1) {
    /* an embedder that set SIGCHLD to SIG_IGN reaped the child itself */
    if (errno != EINTR)
      return -1;
  }
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
}
#endif

/* Returns the shell's exit status, or -1 when the command was not run. */
static int usercommand_exe_name(httrackp *opt, const char *cmd,
                                const char *file) {
  char BIGSTK temp[8192];
  const char *why = "$0 cannot be quoted safely here";

  /* Truncating a shell command is how a "rm '$0'" becomes a "rm". */
  switch (usercommand_expand(HTS_BUF(temp), cmd, file, &why)) {
  case USERCOMMAND_EXPAND_OK:
    break;
  case USERCOMMAND_EXPAND_TOOLONG:
    /* on the console too: a silently skipped -V looks like a working one */
    printf("User command not run, expansion exceeds %d bytes: %.64s\n",
           (int) sizeof(temp), cmd);
    hts_log_print(opt, LOG_ERROR,
                  "User command not run, expansion exceeds %d bytes: %.64s",
                  (int) sizeof(temp), cmd);
    return -1;
  default:
    printf("User command not run, %s: %.64s\n", why, cmd);
    hts_log_print(opt, LOG_ERROR, "User command not run, %s: %.64s", why, cmd);
    return -1;
  }

#ifdef _WIN32
  /* cmd.exe looks up a bare program name in the current directory, which can
     be the mirror, before PATH; this variable existing turns that off. */
  if (_putenv_s("NoDefaultCurrentDirectoryInExePath", "1") != 0) {
    printf("User command not run, can not set "
           "NoDefaultCurrentDirectoryInExePath: %.64s\n",
           cmd);
    hts_log_print(opt, LOG_ERROR,
                  "User command not run, can not set "
                  "NoDefaultCurrentDirectoryInExePath: %.64s",
                  cmd);
    return -1;
  }
  return system(temp);
#else
  return usercommand_spawn(opt, temp, file);
#endif
}

int usercommand_exe(httrackp *opt, const char *cmd, const char *file) {
  const size_t len = strlen(file);
  char *dotted;
  int status;

  /* a name starting with -, + or @ would reach the command as an option */
  if (file[0] != '-' && file[0] != '+' && file[0] != '@')
    return usercommand_exe_name(opt, cmd, file);
  dotted = malloct(len + 3);
  if (dotted == NULL) {
    printf("User command not run, out of memory: %.64s\n", cmd);
    hts_log_print(opt, LOG_ERROR, "User command not run, out of memory: %.64s",
                  cmd);
    return -1;
  }
  dotted[0] = '.';
  dotted[1] = PATH_SEPARATOR;
  memcpy(dotted + 2, file, len + 1);
  status = usercommand_exe_name(opt, cmd, dotted);
  freet(dotted);
  return status;
}
