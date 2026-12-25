/* Presses Skip the way a front end would, at a moment the wrapper argument
 * picks:
 *   cache       at the first loop call, as the cache opens and no page parses
 *   phase       never: prints the phase each detected link sees
 *   parse       during the link test of the page's link "d"
 *   add2=BASE   after adding BASE/u1 and BASE/u2, in the first link test
 *   add3=BASE   after adding BASE/u1 to u3, in the first wait for a socket
 *   nest=BASE   in a parse's socket wait, has --control ($SKIPTEST_CTL) add
 *               BASE/u1, then presses in u1's type wait
 *   robots=ROOT pauses after the start page, has --control add ROOT/hops/
 *               tolocalmap and ROOT/skipadd/u2, and presses in the first one's
 *               wait for localhost's robots.txt
 *   wait=BASE   on the last turn of the main loop's socket wait for slow.gif,
 *               and adds BASE/u1
 *   waitc=BASE  in that wait's first turn, holds it with a pause, and has
 *               --control add BASE/u1
 *   hop         in a link test's wait for localhost's robots.txt
 *   refuse=BASE pauses the main loop's socket wait for slow.gif, has
 *               --control add BASE/u1 and BASE/u2, presses in u1's socket
 *               wait, and resumes once a --control rule refuses u1
 *   late=FIL    in the main loop's socket wait for the URL path FIL, and
 *               leaves the Skip to whatever reads it next */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "httrack-library.h"

/* hts_is_testing() values */
enum {
  PHASE_NONE = 0,
  PHASE_TESTING_LINKS = 1,
  PHASE_OPENING_CACHE = 3,
  PHASE_WAITING = 5
};

static char base[256];
static int print_links = 0, seen_d = 0, seen_n1 = 0;

static void press_skip(httrackp *opt) {
  printf("skiptest: Skip in phase %d\n", hts_is_testing(opt));
  hts_cancel_parsing(opt);
  (void) hts_is_parsing(opt, 0); /* asks the parse to poll, as a GUI does */
  fflush(stdout);
}

static void add_urls(httrackp *opt, int count) {
  static char u[3][300];
  static char *urls[4];
  int i;

  for (i = 0; i < count; i++) {
    snprintf(u[i], sizeof(u[i]), "%s/u%d", base, i + 1);
    urls[i] = u[i];
  }
  urls[count] = NULL;
  if (!hts_addurl(opt, urls))
    printf("skiptest: hts_addurl failed\n");
}

/* Appends one line to the --control file. */
static void control_send(const char *line) {
  const char *const ctl = getenv("SKIPTEST_CTL");
  FILE *const fp = ctl != NULL ? fopen(ctl, "a") : NULL;

  if (fp == NULL) {
    printf("skiptest: cannot open SKIPTEST_CTL\n");
    return;
  }
  fprintf(fp, "%s\n", line);
  fclose(fp);
}

static void control_resume(void) {
  control_send("{\"v\":1,\"id\":\"r\",\"cmd\":\"resume\"}");
}

/* Has --control add base followed by each path of the NULL-ended list. */
static void control_add(const char *const *paths) {
  char line[1024];
  int len;

  len = snprintf(line, sizeof(line),
                 "{\"v\":1,\"id\":\"a\",\"cmd\":\"add_url\",\"urls\":[");
  for (; *paths != NULL; paths++)
    len += snprintf(line + len, sizeof(line) - (size_t) len, "\"%s%s\"%s", base,
                    *paths, paths[1] != NULL ? "," : "]}");
  control_send(line);
}

/* Is this slot the wait for localhost's robots.txt? */
static int is_localhost_robots(const lien_back *back, int back_index) {
  return back_index >= 0 && back[back_index].status > 0 &&
         strcmp(back[back_index].url_fil, "/robots.txt") == 0 &&
         strncmp(back[back_index].url_adr, "localhost", 9) == 0;
}

/* Every loop callback takes these, and most read few of them. */
#define LOOP_ARGS                                                              \
  t_hts_callbackarg *carg, httrackp *opt, lien_back *back, int back_max,       \
      int back_index, int lien_tot, int lien_ntot, int stat_time,              \
      hts_stat_struct *stats
#define LOOP_ARGS_UNUSED                                                       \
  (void) carg;                                                                 \
  (void) opt;                                                                  \
  (void) back;                                                                 \
  (void) back_max;                                                             \
  (void) back_index;                                                           \
  (void) lien_tot;                                                             \
  (void) lien_ntot;                                                            \
  (void) stat_time;                                                            \
  (void) stats

static int loop_cache(LOOP_ARGS) {
  static int done = 0;

  LOOP_ARGS_UNUSED;
  if (!done && hts_is_testing(opt) == PHASE_OPENING_CACHE) {
    done = 1;
    press_skip(opt);
  }
  return 1;
}

static int loop_phase(LOOP_ARGS) {
  LOOP_ARGS_UNUSED;
  return 1;
}

static int loop_parse(LOOP_ARGS) {
  static int done = 0;

  LOOP_ARGS_UNUSED;
  if (!done && seen_d && hts_is_testing(opt) == PHASE_TESTING_LINKS) {
    done = 1;
    press_skip(opt);
  }
  return 1;
}

static int loop_add2(LOOP_ARGS) {
  static int added = 0, done = 0;
  const int phase = hts_is_testing(opt);

  LOOP_ARGS_UNUSED;
  if (!added && phase == PHASE_NONE) {
    added = 1;
    add_urls(opt, 2);
  } else if (added && !done && phase == PHASE_TESTING_LINKS) {
    done = 1;
    press_skip(opt);
  }
  return 1;
}

static int loop_add3(LOOP_ARGS) {
  static int added = 0, done = 0;
  const int phase = hts_is_testing(opt);

  LOOP_ARGS_UNUSED;
  /* after the start page's links, so their types are delayed */
  if (!added && phase == PHASE_NONE && lien_tot >= 2) {
    added = 1;
    add_urls(opt, 3);
  } else if (added && !done && phase == PHASE_WAITING) {
    done = 1;
    press_skip(opt);
  }
  return 1;
}

static int loop_nest(LOOP_ARGS) {
  static const char *const u1[] = {"/u1", NULL};
  static int resumed = 0, paused = 0, added = 0, done = 0;
  const int phase = hts_is_testing(opt);

  LOOP_ARGS_UNUSED;
  if (!resumed) { /* --control starts the crawl paused */
    resumed = 1;
    control_resume();
  }
  if (done)
    return 1;
  /* slot -1 is hts_wait_available_socket; the main loop's socket wait shows
     its current link */
  if (!paused) {
    if (seen_n1 && phase == PHASE_NONE && back_index >= 0 &&
        strstr(back[back_index].url_fil, "/skipadd/n") != NULL) {
      paused = 1;
      hts_setpause(opt, 1);
    }
  } else if (phase != PHASE_WAITING) {
    return 1;
  } else if (back_index < 0) {
    hts_setpause(opt, 0); /* let u1 start, or pause again before the add */
    if (!added)
      paused = 0;
  } else if (!added) {
    added = 1;
    control_add(u1);
  } else if (strstr(back[back_index].url_fil, "/skipadd/u1") != NULL) {
    done = 1;
    press_skip(opt);
  }
  return 1;
}

static int loop_robots(LOOP_ARGS) {
  static const char *const urls[] = {"/hops/tolocalmap", "/skipadd/u2", NULL};
  static int resumed = 0, added = 0, done = 0;
  const int phase = hts_is_testing(opt);

  LOOP_ARGS_UNUSED;
  if (!resumed) {
    resumed = 1;
    control_resume();
  }
  if (done)
    return 1;
  if (!added) {
    if (phase == PHASE_NONE && lien_tot >= 3) { /* the start page is parsed */
      added = 1;
      hts_setpause(opt, 1);
      control_add(urls);
    }
  } else if (phase == PHASE_WAITING && back_index < 0) {
    hts_setpause(opt, 0); /* the add waits for a socket */
  } else if (phase == PHASE_WAITING && is_localhost_robots(back, back_index)) {
    done = 1;
    press_skip(opt);
  }
  return 1;
}

static int loop_refuse(LOOP_ARGS) {
  static const char *const urls[] = {"/u1", "/u2", NULL};
  static int resumed = 0, added = 0, turns = -1;
  const int phase = hts_is_testing(opt);

  LOOP_ARGS_UNUSED;
  if (!resumed) {
    resumed = 1;
    control_resume();
  }
  if (!added) {
    /* the main loop's socket wait applies the add, outside any parse */
    if (phase == PHASE_WAITING && back_index >= 0 &&
        strcmp(back[back_index].url_fil, "/skipadd/slow.gif") == 0) {
      added = 1;
      hts_setpause(opt, 1);
      control_add(urls);
    }
  } else if (phase == PHASE_WAITING && back_index < 0) { /* u1 waits */
    if (turns < 0) {
      turns = 0;
      press_skip(opt);
      control_send("{\"v\":1,\"id\":\"f\",\"cmd\":\"setfilters\","
                   "\"rules\":[\"-*/skipadd/u1*\"]}");
    } else if (++turns == 3) { /* read on one turn, applied on the next */
      hts_setpause(opt, 0);
    }
  }
  return 1;
}

static int loop_wait(LOOP_ARGS) {
  static int done = 0;

  LOOP_ARGS_UNUSED;
  /* slow.gif is done, so this turn is the wait's last */
  if (!done && hts_is_testing(opt) == PHASE_WAITING && back_index >= 0 &&
      strcmp(back[back_index].url_fil, "/skipadd/slow.gif") == 0 &&
      back[back_index].status == 0) {
    done = 1;
    press_skip(opt);
    add_urls(opt, 1);
  }
  return 1;
}

static int loop_waitc(LOOP_ARGS) {
  static const char *const u1[] = {"/u1", NULL};
  static int resumed = 0, done = 0, tot_at_add = -1;
  const int phase = hts_is_testing(opt);

  LOOP_ARGS_UNUSED;
  if (!resumed) {
    resumed = 1;
    control_resume();
  }
  if (done)
    return 1;
  if (tot_at_add < 0) {
    if (phase == PHASE_WAITING && back_index >= 0 &&
        strcmp(back[back_index].url_fil, "/skipadd/slow.gif") == 0) {
      press_skip(opt);
      hts_setpause(opt, 1); /* holds this wait until the add is applied */
      tot_at_add = lien_tot;
      control_add(u1);
    }
  } else if (phase == PHASE_WAITING && back_index < 0) {
    hts_setpause(opt, 0); /* u1's test waits for a socket */
  } else if (phase == PHASE_WAITING) {
    if (lien_tot > tot_at_add) {
      done = 1;
      hts_setpause(opt, 0);
      printf("skiptest: u1 was added in the wait\n");
      fflush(stdout);
    }
  } else if (phase != PHASE_TESTING_LINKS) {
    done = 1;
    hts_setpause(opt, 0);
    printf("skiptest: the wait ended before the add\n");
    fflush(stdout);
  }
  return 1;
}

static int loop_hop(LOOP_ARGS) {
  static int done = 0;

  LOOP_ARGS_UNUSED;
  if (!done && hts_is_testing(opt) == PHASE_TESTING_LINKS &&
      is_localhost_robots(back, back_index)) {
    done = 1;
    press_skip(opt);
  }
  return 1;
}

static int loop_late(LOOP_ARGS) {
  static int done = 0;

  LOOP_ARGS_UNUSED;
  if (!done && hts_is_testing(opt) == PHASE_WAITING && back_index >= 0 &&
      strcmp(back[back_index].url_fil, base) == 0) {
    done = 1;
    press_skip(opt);
  }
  return 1;
}

static int link_detected(t_hts_callbackarg *carg, httrackp *opt, char *link) {
  (void) carg;
  if (print_links) {
    printf("skiptest: link %s in phase %d\n", link, hts_is_testing(opt));
    fflush(stdout);
  } else if (strcmp(link, "d") == 0) {
    seen_d = 1;
  } else if (strcmp(link, "n1") == 0) {
    seen_n1 = 1;
  }
  return 1;
}

/* Prototypes first: the tree builds with -Wmissing-prototypes as an error. */
EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv);

EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv) {
  /* a name ending in '=' takes the rest of the argument as base */
  static const struct {
    const char *name;
    t_hts_htmlcheck_loop loop;
  } modes[] = {{"cache", loop_cache},    {"phase", loop_phase},
               {"parse", loop_parse},    {"add2=", loop_add2},
               {"add3=", loop_add3},     {"nest=", loop_nest},
               {"robots=", loop_robots}, {"wait=", loop_wait},
               {"waitc=", loop_waitc},   {"hop", loop_hop},
               {"refuse=", loop_refuse}, {"late=", loop_late}};

  const char *const comma = argv != NULL ? strchr(argv, ',') : NULL;
  const char *const arg = comma != NULL ? comma + 1 : "";
  size_t i;

  for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
    const size_t len = strlen(modes[i].name);
    const int takes_base = modes[i].name[len - 1] == '=';

    if (takes_base ? strncmp(arg, modes[i].name, len) == 0
                   : strcmp(arg, modes[i].name) == 0) {
      if (takes_base)
        snprintf(base, sizeof(base), "%s", arg + len);
      print_links = modes[i].loop == loop_phase;
      CHAIN_FUNCTION(opt, loop, modes[i].loop, NULL);
      CHAIN_FUNCTION(opt, linkdetected, link_detected, NULL);
      return 1;
    }
  }
  fprintf(stderr, "skiptest: unknown argument \"%s\"\n", arg);
  return 0;
}
