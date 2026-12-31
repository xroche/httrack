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
  SHELL_CTX_DOUBLE, /* inside "..." */
  SHELL_CTX_OPAQUE  /* a region whose text the shell reads again, so quotes are
                       ordinary characters in it */
} shell_ctx_t;

/*
 * A command substitution -- $( ) or `` -- starts a fresh shell, so the quoting
 * outside it says nothing about the quoting inside: in
 *   printf "[%s]" "$(printf %s '$0')"
 * the $0 sits inside '...', not the "..." that encloses the substitution. The
 * scanner keeps a stack: opening one saves the quoting it interrupts and
 * restarts at PLAIN, closing it restores what was saved.
 */
typedef struct {
  shell_ctx_t ctx;   /* quoting the region interrupted */
  char closer;       /* ')', ']', '}', or '`' for a backquote */
  unsigned int open; /* openers not yet matched, including this one */
  hts_boolean word; /* a subscript opened in quotes, which ends with its word */
} shell_frame_t;

/* A template nested deeper than this is refused rather than mis-tracked. */
#define SHELL_CTX_MAX_DEPTH 16

/* The opener that matches a region's closer. */
static char usercommand_opener(char closer) {
  switch (closer) {
  case ')':
    return '(';
  case ']':
    return '[';
  case '}':
    return '{';
  }
  return '\0';
}

/* Open a region ending at "closer"; HTS_FALSE when the stack is full. */
static hts_boolean usercommand_push(shell_frame_t *stack, size_t *depth,
                                    shell_ctx_t ctx, char closer,
                                    unsigned int open) {
  if (*depth == SHELL_CTX_MAX_DEPTH)
    return HTS_FALSE;
  stack[*depth].ctx = ctx;
  stack[*depth].closer = closer;
  stack[*depth].open = open;
  stack[*depth].word = HTS_FALSE;
  (*depth)++;
  return HTS_TRUE;
}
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
    /* one word in or out of "...", so a misread quote cannot split the name */
    return "${1+\"$1\"}";
  case SHELL_CTX_SINGLE:
    /* close '...' around the parameter, which stays one word inside "..." too
     */
    return "'\"${1+\"$1\"}\"'";
  case SHELL_CTX_OPAQUE:
    /* bash evaluates an array subscript in arithmetic, so $1 holding
       x[$(cmd)] runs cmd even though it arrived as a parameter */
    return NULL;
  }
  return NULL;
}

/* Is the shell keyword "kw" at cmd[i], as a word of its own? */
static hts_boolean usercommand_keyword(const char *cmd, size_t i,
                                       const char *kw) {
  const size_t n = strlen(kw);

  return (i == 0 || strchr(" \t\n;&|(", cmd[i - 1]) != NULL) &&
         strncmp(cmd + i, kw, n) == 0 &&
         strchr(" \t\n;&|)", cmd[i + n]) != NULL;
}

/* Does the [ at cmd[i] open an array subscript, rather than a test or [[ ? */
static hts_boolean usercommand_subscript(const char *cmd, size_t i,
                                         shell_ctx_t ctx) {
  const char next = cmd[i + 1];

  if (i != 0 && strchr(" \t\n;&|", cmd[i - 1]) == NULL)
    return HTS_TRUE;
  /* each [k]=v of a=( [k]=v ) is a word, while [ and [[ end in a blank */
  return ctx == SHELL_CTX_PLAIN && strchr(" \t\n[", next) == NULL;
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
  static const char too_deep[] = "the template nests substitutions deeper than "
                                 "the scanner tracks";
  shell_frame_t stack[SHELL_CTX_MAX_DEPTH];
  size_t depth = 0;
  shell_ctx_t ctx = SHELL_CTX_PLAIN;
  hts_boolean escaped = HTS_FALSE;
  /* inside $'...', where a backslash escapes the closing quote */
  hts_boolean ansi = HTS_FALSE;
  hts_boolean after_dollar = HTS_FALSE;
  size_t pos = 0;
  size_t i;

  (void) file; /* the name travels as a parameter, not in the command text */
  if (dest.size == 0)
    return USERCOMMAND_EXPAND_TOOLONG;
  /* comments, heredocs and backslash-newline hide quotes from the scanner */
  if (strchr(cmd, '\n') != NULL && strstr(cmd, "$0") != NULL)
    return usercommand_refuse(why, "a template using $0 must fit on one line");
  dest.p[0] = '\0';
  for (i = 0; cmd[i] != '\0'; i++) {
    const char c = cmd[i];
    const hts_boolean opens_ansi = after_dollar;

    after_dollar = HTS_FALSE;

    if ((c == '$') && (cmd[i + 1] == '0')) {
      /* $0 is data only in a plain word, "..." and '...'. Elsewhere bash may
         re-expand or evaluate it, so every region the scanner opens refuses. */
      if (ansi)
        return usercommand_refuse(why, "$0 must not be inside $'...'");
      if (depth != 0)
        return usercommand_refuse(why, "$0 must be a plain word, or inside "
                                       "\"...\" or '...'; it is inside a "
                                       "substitution, an expansion, "
                                       "arithmetic, a subscript or [[ ]], "
                                       "where the shell reads it again");
      /* Drop a backslash an outer shell left, or it eats the parameter's first
         character. This keeps the documented -V "rm \$0" working. */
      if (escaped) {
        /* the flag is set only by a backslash this loop just emitted */
        assertf(pos > 0 && dest.p[pos - 1] == '\\');
        dest.p[--pos] = '\0';
      }
      {
        const char *const param = usercommand_param(ctx);

        if (param == NULL || !hts_buf_append(dest, &pos, hts_span_of(param)))
          return USERCOMMAND_EXPAND_TOOLONG;
      }
      /* the backslash applied to this $0 and is spent; leaving it set would
         suppress the next character's quote transition, and on the next $0
         would delete the closing quote just emitted */
      escaped = HTS_FALSE;
      i++;
      continue;
    }

    /* A backslash only suppresses the quote transition of the next character;
       it is still copied through verbatim. */
    if (!escaped && (ctx != SHELL_CTX_SINGLE || ansi) && c == '\\') {
      escaped = HTS_TRUE;
    } else {
      const hts_boolean in_word = depth != 0 && stack[depth - 1].word;

      if (in_word && !escaped && ctx == SHELL_CTX_PLAIN &&
          strchr(" \t\n;&|<>", c) != NULL) {
        /* the quoted word ended, so did any subscript in it */
        depth--;
      } else if (in_word && (c == '[' || c == ']')) {
        /* bash counts brackets after quote removal, whatever their quoting */
        if (c == '[')
          stack[depth - 1].open++;
        else if (cmd[i - 1] != '\\' && --stack[depth - 1].open == 0)
          depth--;
      } else if (!escaped && ctx != SHELL_CTX_SINGLE && c == '`') {
        /* A backquote closes the substitution it opened, or opens one. */
        if (depth != 0 && stack[depth - 1].closer == '`' &&
            ctx == SHELL_CTX_PLAIN) {
          ctx = stack[--depth].ctx;
        } else {
          if (!usercommand_push(stack, &depth, ctx, '`', 0))
            return usercommand_refuse(why, too_deep);
          ctx = SHELL_CTX_PLAIN;
        }
      } else if (!escaped && ctx != SHELL_CTX_SINGLE && c == '$' &&
                 (cmd[i + 1] == '(' || cmd[i + 1] == '[' ||
                  cmd[i + 1] == '{')) {
        /* $( ) and `...` start a fresh shell, so quoting is tracked inside
           them; $(( )), $[ ] and ${ } are read again as text by this one. */
        const char opened = cmd[i + 1];

        if (!usercommand_push(stack, &depth, ctx,
                              opened == '(' ? ')' : (opened == '[' ? ']' : '}'),
                              1))
          return usercommand_refuse(why, too_deep);
        ctx = (opened == '{' || (opened == '(' && cmd[i + 2] != '('))
                  ? SHELL_CTX_PLAIN
                  : SHELL_CTX_OPAQUE;
        /* copy the "$", then the bracket, which for arithmetic is the first of
           two and the second is counted below, so it takes both to close */
        if (!usercommand_append_char(dest, &pos, c))
          return USERCOMMAND_EXPAND_TOOLONG;
        i++;
        if (!usercommand_append_char(dest, &pos, cmd[i]))
          return USERCOMMAND_EXPAND_TOOLONG;
        continue;
      } else if (c == '[' && depth != 0 && ctx == SHELL_CTX_OPAQUE &&
                 stack[depth - 1].closer == ']') {
        /* a nested [ keeps a subscript open, escaped or not */
        stack[depth - 1].open++;
      } else if (c == '[' && (!escaped || ctx == SHELL_CTX_PLAIN) &&
                 usercommand_subscript(cmd, i, ctx)) {
        /* Bash evaluates a subscript (${a[$0]}, a[$0]=1) as arithmetic, and
           quote removal turns seen\[$0\] into one. Inside '...' the emitted
           parameter rejoins the word, so it is caught there too. */
        if (!usercommand_push(stack, &depth, ctx, ']', 1))
          return usercommand_refuse(why, too_deep);
        /* "\033[K" ends with its word, but a[1 + 2]=x spans blanks */
        if (ctx == SHELL_CTX_DOUBLE || ctx == SHELL_CTX_SINGLE)
          stack[depth - 1].word = HTS_TRUE;
        else
          ctx = SHELL_CTX_OPAQUE;
      } else if (!escaped && c == '[') {
        if (cmd[i + 1] == '[') {
          /* [[ ]] is not a subscript, but bash re-reads its operands: -eq
             evaluates arithmetic and =~ takes a regex. Its own region. */
          if (!usercommand_push(stack, &depth, ctx, ']', 2))
            return usercommand_refuse(why, too_deep);
          if (!usercommand_append_char(dest, &pos, c))
            return USERCOMMAND_EXPAND_TOOLONG;
          i++;
          if (!usercommand_append_char(dest, &pos, cmd[i]))
            return USERCOMMAND_EXPAND_TOOLONG;
          continue;
        }
      } else if (!escaped && ctx == SHELL_CTX_PLAIN && c == '(' &&
                 cmd[i + 1] == '(') {
        /* A bare (( )) is an arithmetic command, which covers "((n=$0))", the
           arithmetic for loop, and the "$( ((...)) )" that the lookahead
           above reads as an ordinary subshell. */
        if (!usercommand_push(stack, &depth, ctx, ')', 2))
          return usercommand_refuse(why, too_deep);
        ctx = SHELL_CTX_OPAQUE;
        if (!usercommand_append_char(dest, &pos, c))
          return USERCOMMAND_EXPAND_TOOLONG;
        i++;
        if (!usercommand_append_char(dest, &pos, cmd[i]))
          return USERCOMMAND_EXPAND_TOOLONG;
        continue;
      } else if (!escaped && ctx == SHELL_CTX_PLAIN && depth != 0 &&
                 stack[depth - 1].closer == ')' &&
                 usercommand_keyword(cmd, i, "case") &&
                 strstr(cmd, "$0") != NULL) {
        /* a pattern's ) closes nothing, and only bash knows which esac ends
           the case */
        return usercommand_refuse(why, "a template using $0 must not nest a "
                                       "case inside $( )");
      } else if (!escaped && depth != 0 && stack[depth - 1].closer != '`' &&
                 (ctx == SHELL_CTX_PLAIN || ctx == SHELL_CTX_OPAQUE) &&
                 (c == stack[depth - 1].closer ||
                  c == usercommand_opener(stack[depth - 1].closer))) {
        if (c == stack[depth - 1].closer) {
          if (--stack[depth - 1].open == 0)
            ctx = stack[--depth].ctx;
        } else {
          stack[depth - 1].open++;
        }
      } else if (!escaped) {
        switch (ctx) {
        case SHELL_CTX_PLAIN:
          if (c == '\'') {
            /* in "${x:-'...'}", bash quotes but bash --posix does not */
            if (depth != 0 && stack[depth - 1].closer == '}' &&
                stack[depth - 1].ctx == SHELL_CTX_DOUBLE &&
                strstr(cmd, "$0") != NULL)
              return usercommand_refuse(why, "a ' inside \"${...}\" is read "
                                             "differently by bash and sh");
            ctx = SHELL_CTX_SINGLE;
            ansi = opens_ansi;
          } else if (c == '\"')
            ctx = SHELL_CTX_DOUBLE;
          break;
        case SHELL_CTX_SINGLE:
          if (c == '\'') {
            ctx = SHELL_CTX_PLAIN;
            ansi = HTS_FALSE;
          }
          break;
        case SHELL_CTX_DOUBLE:
          if (c == '\"')
            ctx = SHELL_CTX_PLAIN;
          break;
        case SHELL_CTX_OPAQUE:
          /* a quote here is an ordinary character, so it opens nothing */
          break;
        }
      }
      /* $$ is a parameter, so its second $ opens no $'...' */
      after_dollar =
          !escaped && !opens_ansi && ctx == SHELL_CTX_PLAIN && c == '$';
      escaped = HTS_FALSE;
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
int usercommand_exe(httrackp *opt, const char *cmd, const char *file) {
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
