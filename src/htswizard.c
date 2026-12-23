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
/* File: httrack.c subroutines:                                 */
/*       wizard system (accept/refuse links)                    */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htscore.h"
#include "htswizard.h"
#include "htscontrol.h"
#include "htschanges.h"
#include "htsevents.h"

HTS_STATIC_ASSERT(sizeof(HTS_WIZARD_FILTER_SUFFIX) <= HTS_FILTER_SUFFIX_MAX,
                  wizard_suffix_fits_filter_slot);

/* specific definitions */
#include "htsbase.h"
#include <limits.h>
/* END specific definitions */

/* "embedded" */
static const htspair_t hts_detect_embed[] = {{"img", "src"},
                                             {"link", "href"},

                                             /* embedded script hack */
                                             {"script", ".src"},

                                             /* style */
                                             {"style", "import"},

                                             {NULL, NULL}};

/* HTML5 media siblings of <img src>: same near-link treatment (#451) */
static const htspair_t hts_detect_embed_html5[] = {
    {"source", "src"}, {"source", "srcset"},   {"track", "src"},
    {"img", "srcset"}, {"img", "data-srcset"}, {"img", "data-src"},
    {NULL, NULL}};

/* Internal */
/* Logs a link that a travel rule accepts. */
static void travel_accepted(httrackp *opt, const char *adr, const char *fil,
                            const char *level) {
  hts_log_print(opt, LOG_DEBUG, "%s link authorized: %s%s", level,
                adr_nologin(opt, adr), fil);
}

static int hts_acceptlink_(httrackp *opt, int ptr, const char *adr,
                           const char *fil, const char *tag,
                           const char *attribute, hts_boolean in_css_file,
                           int *set_prio_to, int *upper_refused_out,
                           hts_refusal *why_out, hts_buf rule);

hts_boolean hts_upper_links_note(httrackp *opt, hts_buf dst) {
  if (dst.size == 0)
    return HTS_FALSE;
  dst.p[0] = '\0';
  if (!opt->upper_links_refused)
    return HTS_FALSE;
  /* no count: one refused URL named by ten pages is refused ten times */
  hts_buf_printf_clip(dst,
                      "Some links above the start directory were not mirrored. "
                      "Pass -B (--can-go-up-and-down) to mirror them.");
  return HTS_TRUE;
}

/*
httrackp opt	 bloc d'options
int ptr,int lien_tot,lien_url** liens
							 relatif aux liens
char* adr,char* fil
							 adresse/fichier à tester
char** filters,int filptr,int filter_max
							 relatif aux filtres
robots_wizard* robots
							 relatif aux robots
int* set_prio_to
							 callback obligatoire "capturer ce lien avec prio=N-1"
int* just_test_it
							 callback optionnel "ne faire que tester ce lien éventuellement"
retour:
0 accepté
1 refusé
-1 pas d'avis
*/

/* Is adr/fil refused by a -H ban, the rule host_ban() adds for a failing
   host? */
static hts_boolean host_banned(httrackp *opt, const char *adr,
                               const char *fil) {
  int rule = 0;

  return filters_match_url(*opt->filters.filters, *opt->filters.filptr, adr,
                           fil, &rule) == -1 &&
         hts_is_ban_rule(opt, (*opt->filters.filters)[rule]);
}

/* Should -t probe adr/fil, which page ptr links to and the crawl refused for
   why? Not over ftp, outside the --control envelope, against a known
   robots.txt rule or to a -H banned host. */
static hts_boolean may_probe(httrackp *opt, int ptr, const char *adr,
                             const char *fil, hts_refusal why) {
  if ((opt->travel & HTS_TRAVEL_TEST_ALL) == 0 ||
      hts_starts_with_ci(adr, "ftp://"))
    return HTS_FALSE;
  switch (why) {
  case HTS_REFUSAL_NOT_HTML:
  case HTS_REFUSAL_DEPTH:
  case HTS_REFUSAL_LOWER:
  case HTS_REFUSAL_UPPER:
  case HTS_REFUSAL_OTHER_HOST:
  case HTS_REFUSAL_OTHER_DOMAIN:
  case HTS_REFUSAL_OTHER_TLD:
  case HTS_REFUSAL_FILTER:
  case HTS_REFUSAL_NO_RULE:
  case HTS_REFUSAL_WIZARD:
  case HTS_REFUSAL_CALLBACK:
    break;
  case HTS_REFUSAL_NONE:
  case HTS_REFUSAL_TOO_LONG:
  case HTS_REFUSAL_ROBOTS:
  case HTS_REFUSAL_ENVELOPE:
  case HTS_REFUSAL_HOST_BANNED:
  /* never set by acceptlink: the fetch reports them */
  case HTS_REFUSAL_MIME:
  case HTS_REFUSAL_SIZE:
  case HTS_REFUSAL_PRIVATE_ADDRESS:
  case HTS_REFUSAL_COUNT:
    return HTS_FALSE;
  }
  return hts_control_envelope(opt, hts_control_origin(opt, ptr), adr, fil) ==
             HTS_ENVELOPE_IN &&
         !hts_robots_forbids(opt, adr, fil, HTS_FALSE, HTS_FALSE) &&
         !host_banned(opt, adr, fil);
}

static int acceptlink_report(httrackp *opt, int ptr, const char *adr,
                             const char *fil, const char *tag,
                             const char *attribute, hts_boolean in_css_file,
                             int *set_prio_to, int *just_test_it,
                             hts_boolean report) {
  int upper_refused = 0;
  hts_refusal why = HTS_REFUSAL_NONE;
  char BIGSTK rule[HTS_FILTER_SLOT_SIZE];
  int forbidden_url =
      hts_acceptlink_(opt, ptr, adr, fil, tag, attribute, in_css_file,
                      set_prio_to, &upper_refused, &why, HTS_BUF(rule));
  int prev_prio = set_prio_to ? *set_prio_to : 0;

  // -------------------- PHASE 6 --------------------
  {
    int test_url = RUN_CALLBACK3(opt, check_link, adr, fil, forbidden_url);

    if (test_url != -1) {
      if (test_url == 1 && forbidden_url != 1) {
        why = HTS_REFUSAL_CALLBACK;
        rule[0] = '\0';
      }
      forbidden_url = test_url;
      if (set_prio_to)
        *set_prio_to = prev_prio;
    }
  }

  /* Run last: no rule, mode or callback may widen the --control envelope. */
  if (forbidden_url != 1) {
    const hts_link_origin origin = hts_control_origin(opt, ptr);
    const hts_envelope env = hts_control_envelope(opt, origin, adr, fil);

    if (env != HTS_ENVELOPE_IN) {
      forbidden_url = 1;
      upper_refused = 0;
      why = env == HTS_ENVELOPE_ROBOTS ? HTS_REFUSAL_ROBOTS
                                       : HTS_REFUSAL_ENVELOPE;
      rule[0] = '\0';
      hts_log_print(opt, LOG_DEBUG, "(control) outside the envelope: %s%s",
                    adr_nologin(opt, adr), fil);
    } else if (origin == HTS_ORIGIN_START) {
      hts_control_start_host(opt, adr);
    }
  }

  /* flagged after the callback, the last thing that can take the link */
  if (upper_refused && forbidden_url == 1)
    opt->upper_links_refused = HTS_TRUE;
  if (forbidden_url == 1 && report)
    hts_link_refused(opt, ptr, adr, fil, why, rule);
  if (just_test_it != NULL) {
    *just_test_it = forbidden_url == 1 && may_probe(opt, ptr, adr, fil, why);
    if (*just_test_it)
      hts_log_print(opt, LOG_DEBUG, "Testing link %s%s", adr_nologin(opt, adr),
                    fil);
  }

  return forbidden_url;
}

int hts_acceptlink(httrackp *opt, int ptr, const char *adr, const char *fil,
                   const char *tag, const char *attribute,
                   hts_boolean in_css_file, int *set_prio_to,
                   int *just_test_it) {
  return acceptlink_report(opt, ptr, adr, fil, tag, attribute, in_css_file,
                           set_prio_to, just_test_it, HTS_TRUE);
}

int hts_acceptlink_quiet(httrackp *opt, int ptr, const char *adr,
                         const char *fil, const char *tag,
                         const char *attribute, hts_boolean in_css_file,
                         int *set_prio_to, int *just_test_it) {
  return acceptlink_report(opt, ptr, adr, fil, tag, attribute, in_css_file,
                           set_prio_to, just_test_it, HTS_FALSE);
}

hts_boolean hts_cmp_tag_token(const char *tag, const char *cmp) {
  int p;

  return (tag != NULL &&
          hts_strncasecmp(tag, cmp, (p = (int) strlen(cmp))) == 0 &&
          !hts_isalnum((unsigned char) tag[p]))
             ? HTS_TRUE
             : HTS_FALSE;
}

/* TRUE if (tag, attribute) matches an embedded-asset pair in the table */
static hts_boolean is_embed_pair(const htspair_t *table, const char *tag,
                                 const char *attribute) {
  int i;
  for (i = 0; table[i].tag != NULL; i++) {
    if (hts_cmp_tag_token(tag, table[i].tag) &&
        hts_cmp_tag_token(attribute, table[i].attr))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Return the engine's robots.txt verdict for (adr,fil). Under
   HTS_ROBOTS_SOMETIMES an explicit filter acceptance overrides the ban. */
hts_boolean hts_robots_forbids(httrackp *opt, const char *adr, const char *fil,
                               hts_boolean filters_decided,
                               hts_boolean filters_refused) {
  if (!opt->robots || opt->robotsptr == NULL)
    return HTS_FALSE;
  if (checkrobots((robots_wizard *) opt->robotsptr, adr, fil) != -1)
    return HTS_FALSE;
  if (filters_decided && !filters_refused &&
      opt->robots == HTS_ROBOTS_SOMETIMES)
    return HTS_FALSE;
  return HTS_TRUE;
}

/* A rule copies a link's '*' as this class, which matches that one byte. */
#define WIZARD_STAR "*(\\*)"

/* Appends s with each '*' as WIZARD_STAR, so a link adds no wildcard. */
static void wizard_cat_literal(htsbuff *f, hts_span s) {
  size_t i, from = 0;

  for (i = 0; i < s.len; i++) {
    if (s.p[i] == '*') {
      htsbuff_catn(f, s.p + from, i - from);
      htsbuff_cat(f, WIZARD_STAR);
      from = i + 1;
    }
  }
  htsbuff_catn(f, s.p + from, s.len - from);
}

static size_t wizard_stars(hts_span s) {
  size_t i, n = 0;

  for (i = 0; i < s.len; i++)
    n += s.p[i] == '*';
  return n;
}

/* Can a rule copying the host and fil hold its escaped '*' in cap bytes? */
static hts_boolean wizard_rule_fits(size_t cap, const char *adr, hts_span fil) {
  const char *const host = jump_identification_const(adr);
  const size_t stars = wizard_stars(hts_span_of(host)) + wizard_stars(fil);
  const size_t hostlen = strlen(host), fillen = fil.len;
  /* sign, '/', "*." and the longest suffix, NUL included */
  const size_t extra = 4 + HTS_FILTER_SUFFIX_MAX;
  const size_t grow = stars * (sizeof(WIZARD_STAR) - 2);

  if (stars == 0)
    return HTS_TRUE; /* a slot holds any link copied as it stands */
  return stars <= HTS_WIZARD_STARS_MAX && hostlen < cap &&
         fillen < cap - hostlen && extra < cap - hostlen - fillen &&
         grow < cap - hostlen - fillen - extra;
}

/* "<sign><host>", with any user:password@ stripped. */
static void wizard_cat_host(htsbuff *f, const char *sign, const char *adr) {
  htsbuff_cpy(f, sign);
  wizard_cat_literal(f, hts_span_of(jump_identification_const(adr)));
}

/* Reply parsing: see htswizard.h. */
int hts_wizard_parse_reply(const char *s) {
  LLint v;

  if (!strnotempty(s))
    return 0;
  if (hts_isdigit((unsigned char) *s))
    return hts_scan_llint(&s, 0, INT_MAX, &v) == HTS_SCAN_OK ? (int) v : -999;
  return *s == '*' ? -1 : -999;
}

/* "<sign><host>/" then fil. */
static void wizard_cat_path(htsbuff *f, const char *sign, const char *adr,
                            hts_span fil) {
  wizard_cat_host(f, sign, adr);
  if (fil.len == 0 || fil.p[0] != '/')
    htsbuff_cat(f, "/");
  wizard_cat_literal(f, fil);
}

void hts_wizard_prompt_url(hts_buf dst, const char *adr, const char *fil) {
  if (dst.p == NULL || dst.size == 0)
    return;
  /* clip, because a crawled adr and fil can outgrow any prompt buffer */
  (void) hts_buf_cpy_clip(dst, adr);
  if (*fil != '/')
    hts_buf_catn(dst, "/", dst.size - 1 - strlen(dst.p));
  hts_buf_catn(dst, fil, dst.size - 1 - strlen(dst.p));
}

HTSEXT_API hts_boolean hts_wizard_host_scope(const char *question, int k,
                                             char *dst, size_t dstsize) {
  const char *host, *port, *slash, *end, *scope;

  if (dst == NULL || dstsize == 0)
    return HTS_FALSE;
  dst[0] = '\0';
  if (question == NULL || k < 0)
    return HTS_FALSE;

  host = jump_identification_const(question);
  port = jump_toport_const(question);
  slash = strchr(host, '/');
  end = host + strlen(host);
  scope = host;
  if (slash != NULL && slash < end)
    end = slash;
  /* the port belongs to the filter, so keep it and only bound the label walk */
  if (port != NULL && port >= host)
    slash = port;
  else
    slash = end;
  /* drop the root label that ends a fully-qualified "foo.com." */
  if (slash > host && slash[-1] == '.')
    slash--;
  if (slash == host || *host == '[') /* no host, or an IPv6 literal */
    return HTS_FALSE;
  if (hts_host_is_ipv4(hts_span_between(host, slash)))
    return HTS_FALSE;

  /* widen by dropping one leading label per step, and never offer a bare TLD */
  for (; k > 0; k--) {
    const char *dot = memchr(scope, '.', (size_t) (slash - scope));

    if (dot == NULL)
      return HTS_FALSE;
    scope = dot + 1;
  }
  if (memchr(scope, '.', (size_t) (slash - scope)) == NULL)
    return HTS_FALSE;

  return hts_buf_put_span(hts_buf_at(dst, dstsize),
                          hts_span_between(scope, end));
}

hts_tristate hts_wizard_scope_answer(int n) {
  if (n >= HTS_WIZARD_SCOPE_EXCLUDE)
    return HTS_TRUE;
  if (n >= HTS_WIZARD_SCOPE_INCLUDE)
    return HTS_FALSE;
  return HTS_DEFAULT;
}

/* The domain a scope answer names, or HTS_FALSE for a host that has none. */
static hts_boolean wizard_answer_scope(const char *adr, int n, hts_buf dst) {
  const int k =
      n - (hts_wizard_scope_answer(n) == HTS_TRUE ? HTS_WIZARD_SCOPE_EXCLUDE
                                                  : HTS_WIZARD_SCOPE_INCLUDE);

  return hts_wizard_host_scope(adr, k, dst.p, dst.size);
}

/* Slot 0 gets the subdomain form, slot 1 the apex it does not match. */
static void wizard_cat_scope(htsbuff *f, const char *sign, const char *adr,
                             int n, int slot) {
  char scope[HTS_URLMAXSIZE];

  if (slot >= HTS_WIZARD_MAX_FILTERS)
    return;
  /* no domain lives below this host, so the host itself is the widest scope */
  if (!wizard_answer_scope(adr, n, HTS_BUF(scope))) {
    if (slot == 0) {
      wizard_cat_host(f, sign, adr);
      htsbuff_cat(f, "/*");
    }
    return;
  }
  htsbuff_cpy(f, sign);
  if (slot == 0)
    htsbuff_cat(f, "*.");
  wizard_cat_literal(f, hts_span_of(scope));
  htsbuff_cat(f, "/*");
}

/* Returns the part of fil that answer n copies into its rule. */
static hts_span wizard_copied_fil(int n, const char *fil, size_t dir,
                                  hts_boolean seeker_up) {
  const hts_span dirpart = hts_span_at(fil, fil[dir] == '/' ? dir + 1 : 0);

  if (hts_wizard_scope_answer(n) != HTS_DEFAULT)
    return hts_span_at(fil, 0);
  switch (n) {
  case HTS_WIZARD_IGNORE_LINK:
  case -999:
    return hts_span_of(fil);
  case HTS_WIZARD_IGNORE_DIR:
  case HTS_WIZARD_MIRROR_DIR_FILES:
    return dirpart;
  case HTS_WIZARD_MIRROR_LINK:
    return seeker_up ? hts_span_at(fil, 0) : dirpart;
  default: /* the host-wide answers copy no path */
    return hts_span_at(fil, 0);
  }
}

void hts_wizard_answer_filter(htsbuff *f, int slot, int n, const char *adr,
                              const char *fil, hts_boolean seeker_up) {
  size_t dir = hts_lastcharoffset(fil);

  while (fil[dir] != '/' && dir > 0)
    dir--;

  /* a clipped pattern would be a wider rule than the answer asked for */
  assertf(f->cap >= HTS_FILTER_SLOT_SIZE);
  htsbuff_cpy(f, "");
  if (!wizard_rule_fits(f->cap, adr, wizard_copied_fil(n, fil, dir, seeker_up)))
    return; /* a link this starry gets no rule, rather than a costly one */
  if (hts_wizard_scope_answer(n) != HTS_DEFAULT) {
    wizard_cat_scope(f, hts_wizard_scope_answer(n) == HTS_TRUE ? "-" : "+", adr,
                     n, slot);
    return;
  }
  if (slot != 0) /* every other answer emits a single filter */
    return;
  switch (n) {
  case HTS_WIZARD_IGNORE_LINK:
  case -999: /* an unreadable answer falls back to that same default */
    wizard_cat_path(f, "-", adr, hts_span_of(fil));
    break;

  case HTS_WIZARD_IGNORE_DIR:
    if (fil[dir] == '/') {
      /* stops before the last slash, so a doubled one collapses */
      wizard_cat_path(f, "-", adr, hts_span_at(fil, dir));
      if (f->buf[f->len - 1] != '/')
        htsbuff_cat(f, "/");
      htsbuff_cat(f, "*");
    }
    break;

  case HTS_WIZARD_IGNORE_HOST:
    wizard_cat_host(f, "-", adr);
    htsbuff_cat(f, "/*");
    break;

  case HTS_WIZARD_MIRROR_LINK: /* this directory and below, or the whole host */
    if (!seeker_up) {
      if (fil[dir] == '/') {
        wizard_cat_path(f, "+", adr, hts_span_at(fil, dir + 1));
        htsbuff_cat(f, "*");
      }
    } else {
      wizard_cat_host(f, "+", adr);
      htsbuff_cat(f, "/*");
    }
    break;

  case HTS_WIZARD_MIRROR_HOST:
    wizard_cat_host(f, "+", adr);
    htsbuff_cat(f, "/*");
    break;

  case HTS_WIZARD_MIRROR_DIR_FILES:
    if (fil[dir] == '/') {
      wizard_cat_path(f, "+", adr, hts_span_at(fil, dir + 1));
      htsbuff_cat(f, HTS_WIZARD_FILTER_SUFFIX);
    }
    break;

  default: /* the other answers add no filter */
    break;
  }
}

int hts_wizard_insert_filters(httrackp *opt, int n, const char *adr,
                              const char *fil, hts_boolean seeker_up) {
  char BIGSTK pattern[HTS_FILTER_SLOT_SIZE];
  htsbuff f = htsbuff_array(pattern);
  int slot, inserted = 0;

  /* grow first: a host-scope answer emits two filters */
  filters_make_room(opt, 2);
  /* a counter outliving its array (an opt reused for a second crawl) would
     index past the end */
  if (opt->wizard_filters > *opt->filters.filptr)
    opt->wizard_filters = *opt->filters.filptr;
  for (slot = 0; slot < HTS_WIZARD_MAX_FILTERS; slot++) {
    hts_wizard_answer_filter(&f, slot, n, adr, fil, seeker_up);
    if (f.len == 0)
      break;
    /* a refused rule must not advance the block, or the caller reads back the
       neighbour's filter as this answer's */
    if (filters_insert(opt, opt->wizard_filters, pattern)) {
      opt->wizard_filters++;
      inserted++;
    }
  }
  return inserted;
}

void hts_wizard_apply_verdict(httrackp *opt, int n, const char *adr,
                              const char *fil, int *forbidden_url,
                              int *set_prio_to) {
  switch (n) {
  case -1: /* skip this link and every question after it */
    *forbidden_url = 1;
    opt->wizard = HTS_WIZARD_AUTO;
    break;

  case HTS_WIZARD_IGNORE_LINK:
  case HTS_WIZARD_IGNORE_DIR:
  case HTS_WIZARD_IGNORE_HOST:
  case 3: /* the parent directory, which emits no filter yet */
    *forbidden_url = 1;
    break;

  /* wizard filters both allow and forbid, so an isolated link taken with no
     depth limit would mirror the whole site */
  case HTS_WIZARD_GET_PAGE:
    *set_prio_to = 0 + 1; /* recursion level 0 */
    break;

  case -999: /* the "!" answer, and anything the front end could not parse */
    *forbidden_url = 1;
    hts_log_print(opt, LOG_WARNING,
                  "(wizard) could not read your answer at %s%s: link refused, "
                  "and the refusal recorded",
                  adr_nologin(opt, adr), fil);
    break;

  case HTS_WIZARD_MIRROR_LINK: /* this directory and below, or the whole host */
  case HTS_WIZARD_MIRROR_HOST:
  case HTS_WIZARD_MIRROR_DIR_FILES:
  case 50: /* nothing to do */
    break;

  default: /* a scope answer forbids like HTS_WIZARD_IGNORE_HOST or allows like
              HTS_WIZARD_MIRROR_HOST; anything else is unknown */
    if (hts_wizard_scope_answer(n) == HTS_DEFAULT) {
      hts_log_print(opt, LOG_WARNING,
                    "(wizard) unknown answer %d at %s%s, keeping the computed "
                    "verdict",
                    n, adr_nologin(opt, adr), fil);
      break;
    }
    if (hts_wizard_scope_answer(n) == HTS_TRUE)
      *forbidden_url = 1;
    {
      char scope[HTS_URLMAXSIZE];

      if (!wizard_answer_scope(adr, n, HTS_BUF(scope)))
        hts_log_print(opt, LOG_WARNING,
                      "(wizard) %s has no domain above it, answer %d applied "
                      "to the whole host",
                      adr_nologin(opt, adr), n);
    }
    break;
  }

  /* the question is asked only while undecided; an answer that does not forbid
     authorizes the link */
  if (*forbidden_url == -1)
    *forbidden_url = 0;
}

/* Copy the host of adr into dst, without scheme, login, port or path. */
static hts_boolean travel_host(const char *adr, hts_buf dst) {
  const char *const host = jump_identification_const(adr);
  const char *const port = jump_toport_const(adr);
  size_t len = strcspn(host, "/");

  if (port != NULL && port >= host && (size_t) (port - host) < len)
    len = (size_t) (port - host);
  return hts_buf_put_span(dst, hts_span_at(host, len));
}

/* The last two labels of host with their leading dot, or NULL. */
static const char *travel_last_two_labels(const char *host) {
  size_t i = strlen(host);
  int dots = 0;

  while (i > 0)
    if (host[--i] == '.' && ++dots == 2)
      return host + i;
  return NULL;
}

/* The offset of the last '.' of host, or 0 when it has none past its first
   byte. */
static size_t travel_tld_offset(const char *host) {
  size_t i = hts_lastcharoffset(host);

  while (i > 0 && host[i] != '.')
    i--;
  return i;
}

int hts_travel_same_tld(const char *a, const char *b) {
  const size_t i = travel_tld_offset(a), j = travel_tld_offset(b);

  if (i == 0 || j == 0)
    return -1;
  return hts_streq_ci(a + i, b + j) ? 1 : 0;
}

int hts_travel_same_domain(const char *a, const char *b) {
  char ha[HTS_URLMAXSIZE], hb[HTS_URLMAXSIZE];
  char ra[HTS_URLMAXSIZE], rb[HTS_URLMAXSIZE];
  const char *la, *lb;

  if (!travel_host(a, HTS_BUF(ha)) || !travel_host(b, HTS_BUF(hb)) ||
      strlen(ha) >= COOKIE_MAX_DOMAIN || strlen(hb) >= COOKIE_MAX_DOMAIN)
    return 0; /* too long for the PSL lookup */
  if (hts_registrable_domain(ha, ra, sizeof(ra)) &&
      hts_registrable_domain(hb, rb, sizeof(rb)))
    return strcmp(ra, rb) == 0 ? 1 : 0;
  la = travel_last_two_labels(ha);
  lb = travel_last_two_labels(hb);
  if (la == NULL || lb == NULL)
    return -1;
  return hts_streq_ci(la, lb) ? 1 : 0;
}

/* Does "adr" + '/' + "fil" fit the HTS_URLMAXSIZE*2 pair (l, lfull) that
   hts_acceptlink_() and hts_testlinksize() build? Those buffers gate what
   url_savename_addstr may append (#1269), so an overrun refuses the link. */
static hts_boolean hts_wizard_url_fits(const char *adr, const char *fil) {
  const size_t size = HTS_URLMAXSIZE * 2;
  const size_t sep = (*fil != '/') ? 1 : 0;
  const size_t l = strlen(jump_identification_const(adr)) + sep;
  const size_t lfull =
      (link_has_authority(adr) ? 0 : strlen("http://")) + strlen(adr) + sep;
  const size_t head = (l > lfull) ? l : lfull;

  return head < size && strlen(fil) < size - head ? HTS_TRUE : HTS_FALSE;
}

/* LOG_ERROR once a mirror, then LOG_DEBUG: each mention retests a link. */
static int travel_error_level(httrackp *opt) {
  const unsigned int logged = HTS_LOGGED_RELATIVE_LINK;
  const int level = (opt->state.debug_state & logged) ? LOG_DEBUG : LOG_ERROR;

  opt->state.debug_state |= logged;
  return level;
}

static int hts_acceptlink_(httrackp *opt, int ptr, const char *adr,
                           const char *fil, const char *tag,
                           const char *attribute, hts_boolean in_css_file,
                           int *set_prio_to, int *upper_refused_out,
                           hts_refusal *why_out, hts_buf rule) {
  int forbidden_url = -1;
  int meme_adresse;
  /* the reason an ambiguous foreign link is refused under -%W */
  hts_refusal foreign_why = HTS_REFUSAL_OTHER_HOST;
  int embedded_triggered = 0;
  /* Each ruling clears it, since check_link may still refuse an accept. */
  int upper_refused = 0;

#define _FILTERS     (*opt->filters.filters)
#define _FILTERS_PTR (opt->filters.filptr)
#define _ROBOTS      ((robots_wizard*)opt->robotsptr)
  int may_set_prio_to = 0;

  *upper_refused_out = 0; /* every early return below leaves it cleared */
  *why_out = HTS_REFUSAL_NONE;
  rule.p[0] = '\0';

  // -------------------- PHASE 0 --------------------

  /* Infos */
  hts_log_print(opt, LOG_DEBUG, "wizard test begins: %s%s",
                adr_nologin(opt, adr), fil);

  /* Already exists? Then, we know that we knew that this link had to be known */
  if (adr[0] != '\0' && fil[0] != '\0' && opt->hash != NULL
      && hash_read(opt->hash, adr, fil, 1) >= 0) {
    return 0;                   /* Yokai */
  }
  // -------------------- PRELUDE OF PHASE 3-BIS --------------------

  /* Match built-in tags (<img src=..>) and every stylesheet url(), which
     names a font or image but has no tag (#139) */
  if (forbidden_url != 0 && opt->nearlink) {
    if (in_css_file ||
        (tag != NULL && attribute != NULL &&
         (is_embed_pair(hts_detect_embed, tag, attribute) ||
          is_embed_pair(hts_detect_embed_html5, tag, attribute)))) {
      embedded_triggered = 1;
    }
  }

  // -------------------- PHASE 1 --------------------

  /* Doit-on traiter les non html? */
  if ((opt->getmode & HTS_GETMODE_NONHTML) == 0) { // non on ne doit pas
    if (!ishtml(opt, fil)) {                       // non il ne faut pas
      forbidden_url = 1;        // interdire récupération du lien
      *why_out = HTS_REFUSAL_NOT_HTML;
      hts_log_print(opt, LOG_DEBUG, "non-html file ignored at %s : %s",
                    adr_nologin(opt, adr), fil);
    }
  }

  /* A --control add is a new root, so the depth of ptr does not limit it. */
  if (ptr > 0 && !hts_control_in_add(opt)) {
    if ((heap_at(opt, ptr)->depth <= 0) ||
        (heap_at(opt, ptr)->depth <= 1 && !embedded_triggered)) {
      forbidden_url = 1;        // interdire récupération du lien
      *why_out = HTS_REFUSAL_DEPTH;
      hts_log_print(opt, LOG_DEBUG,
                    "file from too far level ignored at %s : %s",
                    adr_nologin(opt, adr), fil);
    }
  }

  /* en cas d'échec en phase 1, retour immédiat! */
  if (forbidden_url == 1) {
    return forbidden_url;
  }
  // -------------------- PHASE 2 --------------------

  // ------------------------------------------------------
  // doit-on traiter ce lien?.. vérifier droits de déplacement
  /* --host-alias makes the declared names one address, so a link to another
     name of the same site travels under the same-address rules */
  meme_adresse =
      hts_streq_ci(adr, heap_adr(opt, ptr)) ||
      hts_host_same_alias(hts_host_alias_rules(opt), adr, heap_adr(opt, ptr),
                          hts_host_alias_collapse_www(opt));
  if (meme_adresse)
    hts_log_print(opt, LOG_DEBUG, "Compare addresses: %s=%s",
                  adr_nologin(opt, adr), adr_nologin(opt, heap_adr(opt, ptr)));
  else
    hts_log_print(opt, LOG_DEBUG, "Compare addresses: %s!=%s",
                  adr_nologin(opt, adr), adr_nologin(opt, heap_adr(opt, ptr)));
  if (meme_adresse) {           // même adresse 
    {                           // tester interdiction de descendre
      // MODIFIE : en cas de remontée puis de redescente, il se pouvait qu'on ne puisse pas atteindre certains fichiers
      // problème: si un fichier est virtuellement accessible via une page mais dont le lien est sur une autre *uniquement*..
      char BIGSTK tempo[HTS_URLMAXSIZE * 2];
      char BIGSTK tempo2[HTS_URLMAXSIZE * 2];
      const char *const primary_fil =
          heap_at(opt, heap_at(opt, ptr)->premier)->fil;

      tempo[0] = tempo2[0] = '\0';

      // up/down is measured from the primary link AND the previous one

      if (lienrelatif_ci(HTS_BUF(tempo), fil, primary_fil) == 0) {
        if (lienrelatif_ci(HTS_BUF(tempo2), fil, heap_at(opt, ptr)->fil) == 0) {
          hts_log_print(opt, LOG_DEBUG,
                        "build relative links to test: %s %s (with %s and %s)",
                        url_nologin(opt, tempo), url_nologin(opt, tempo2),
                        heap_at(opt, heap_at(opt, ptr)->premier)->fil,
                        heap_at(opt, ptr)->fil);

          // si vient de primary, ne pas tester lienrelatif avec (car host "différent")
          /*if (heap_at(opt, heap_at(opt, ptr)->premier) == 0) {   // vient de
             primary
             }
           */

          // (test même niveau (NOUVEAU à cause de certains problèmes de filtres non intégrés))
          // NEW
          if ((tempo[0] != '\0' && tempo[1] != '\0'
               && strchr(tempo + 1, '/') == 0)
              || (tempo2[0] != '\0' && tempo2[1] != '\0'
                  && strchr(tempo2 + 1, '/') == 0)
            ) {
            travel_accepted(opt, adr, fil, "same level");
            forbidden_url = upper_refused = 0;
          }
          // down
          if ((strncmp(tempo, "../", 3)) || (strncmp(tempo2, "../", 3))) {      // pas montée sinon ne nbous concerne pas
            int test1, test2;

            if (!strncmp(tempo, "../", 3))
              test1 = 0;
            else
              test1 = (strchr(tempo + ((*tempo == '/') ? 1 : 0), '/') != NULL);
            if (!strncmp(tempo2, "../", 3))
              test2 = 0;
            else
              test2 =
                (strchr(tempo2 + ((*tempo2 == '/') ? 1 : 0), '/') != NULL);
            if ((test1) && (test2)) {   // on ne peut que descendre
              if ((opt->seeker & HTS_SEEKER_DOWN) == 0) {
                forbidden_url = 1;
                *why_out = HTS_REFUSAL_LOWER;
                hts_log_print(opt, LOG_DEBUG, "lower link canceled: %s%s",
                              adr_nologin(opt, adr), fil);
              } else {                         // autorisé à priori - NEW
                travel_accepted(opt, adr, fil, "lower");
                forbidden_url = upper_refused = 0;
              }
            } else if ((test1) || (test2)) {    // on peut descendre pour accéder au lien
              if ((opt->seeker & HTS_SEEKER_DOWN) != 0) {
                travel_accepted(opt, adr, fil, "lower");
                forbidden_url = upper_refused = 0;
              }
            }
          }

          // up
          if ((!strncmp(tempo, "../", 3)) && (!strncmp(tempo2, "../", 3))) {    // impossible sans monter
            if ((opt->seeker & HTS_SEEKER_UP) == 0) {
              forbidden_url = 1;
              upper_refused = 1;
              *why_out = HTS_REFUSAL_UPPER;
              hts_log_print(opt, LOG_DEBUG, "upper link canceled: %s%s",
                            adr_nologin(opt, adr), fil);
            } else {                           // autorisé à monter - NEW
              travel_accepted(opt, adr, fil, "upper");
              forbidden_url = upper_refused = 0;
            }
          } else if ((!strncmp(tempo, "../", 3)) || (!strncmp(tempo2, "../", 3))) {     // Possible en montant
            if ((opt->seeker & HTS_SEEKER_UP) != 0) {
              travel_accepted(opt, adr, fil, "upper");
              forbidden_url = upper_refused = 0;
            } // sinon autorisé en descente
          }

        } else {
          hts_log_print(opt, travel_error_level(opt),
                        "Error building relative link %s and %s", fil,
                        heap_at(opt, ptr)->fil);
        }
      } else {
        hts_log_print(opt, travel_error_level(opt),
                      "Error building relative link %s and %s", fil,
                      heap_at(opt, heap_at(opt, ptr)->premier)->fil);
      }

    }                           // tester interdiction de descendre?

  } else {                      // adresse différente, sortir?

    // doit-on traiter ce lien?.. vérifier droits de sortie
    switch ((opt->travel & HTS_TRAVEL_SCOPE_MASK)) {
    case HTS_TRAVEL_SAME_ADDRESS:
      if (!opt->wizard) { // mode non wizard
        forbidden_url = 1;
        *why_out = HTS_REFUSAL_OTHER_HOST;
      }
      break;                    // interdicton de sortir au dela de l'adresse
    case HTS_TRAVEL_SAME_DOMAIN: {
      const int same = hts_travel_same_domain(adr, heap_adr(opt, ptr));

      if (same == 0) {
        foreign_why = HTS_REFUSAL_OTHER_DOMAIN;
        if (!opt->wizard) { // mode non wizard
          forbidden_url = 1;
          *why_out = HTS_REFUSAL_OTHER_DOMAIN;
          hts_log_print(opt, LOG_DEBUG, "foreign domain link canceled: %s%s",
                        adr_nologin(opt, adr), fil);
        }
      } else if (same > 0) {
        if (opt->wizard) { // mode wizard
          forbidden_url = upper_refused = 0;
          hts_log_print(opt, LOG_DEBUG, "same domain link authorized: %s%s",
                        adr_nologin(opt, adr), fil);
        }
      } else {
        forbidden_url = 1;
        *why_out = HTS_REFUSAL_OTHER_DOMAIN;
      }
    } break;
    case HTS_TRAVEL_SAME_TLD: {
      const int same = hts_travel_same_tld(adr, heap_adr(opt, ptr));

      if (same >= 0) {
        if (same == 0) {
          foreign_why = HTS_REFUSAL_OTHER_TLD;
          if (!opt->wizard) {                    // mode non wizard
            forbidden_url = 1; // pas même .xx
            *why_out = HTS_REFUSAL_OTHER_TLD;
            hts_log_print(opt, LOG_DEBUG,
                          "foreign location link canceled: %s%s",
                          adr_nologin(opt, adr), fil);
          }
        } else {
          if (opt->wizard) {   // mode wizard
            forbidden_url = upper_refused = 0; // same domain
            hts_log_print(opt, LOG_DEBUG, "same location link authorized: %s%s",
                          adr_nologin(opt, adr), fil);
          }
        }
      } else {
        forbidden_url = 1;
        *why_out = HTS_REFUSAL_OTHER_TLD;
      }
    } break;
    case HTS_TRAVEL_EVERYWHERE:
      if (opt->wizard) {        // mode wizard
        forbidden_url = upper_refused = 0;
        break;
      }
    } // switch

    // ANCIENNE POS -- récupérer les liens à côtés d'un lien (nearlink)

  }                             // fin test adresse identique/différente

  // -------------------- PHASE 3 --------------------

  // récupérer les liens à côtés d'un lien (nearlink) (nvelle pos)
  if (forbidden_url != 0 && opt->nearlink) {
    if (!ishtml(opt, fil)) {    // non html
      forbidden_url = upper_refused = 0; // authorize
      may_set_prio_to = 1 + 1;  // set prio to 1 (parse but skip urls) if near is the winner
      hts_log_print(opt, LOG_DEBUG, "near link authorized: %s%s",
                    adr_nologin(opt, adr), fil);
    }
  }
  // -------------------- PHASE 3-BIS --------------------

  /* Built-in known tags (<img src=..>, ..) */
  if (forbidden_url != 0 && embedded_triggered) {
    forbidden_url = upper_refused = 0; // authorize
    may_set_prio_to = 1 + 1;    // set prio to 1 (parse but skip urls) if near is the winner
    hts_log_print(opt, LOG_DEBUG, "near link authorized (friendly tag): %s%s",
                  adr_nologin(opt, adr), fil);
  }

  // -------------------- PHASE 4 --------------------

  // ------------------------------------------------------
  // Si wizard, il se peut qu'on autorise ou qu'on interdise 
  // un lien spécial avant même de tester sa position, sa hiérarchie etc.
  // peut court-circuiter le forbidden_url précédent
  if (opt->wizard && !hts_wizard_url_fits(adr, fil)) {
    /* the length, not the path: 2 KB of it is unreadable in a log */
    hts_log_print(opt, LOG_DEBUG,
                  "(wizard) link too long, forbidden: %s (%d bytes)",
                  adr_nologin(opt, adr), (int) strlen(fil));
    forbidden_url = 1; // URL forbidden
    upper_refused = 0;
    *why_out = HTS_REFUSAL_TOO_LONG;
  } else if (opt->wizard) { // le wizard entre en action..
    //
    int question = 1;           // poser une question                            
    int force_mirror = 0;       // pour mirror links
    int filters_answer = 0;     // décision prise par les filtres
    /* Don't enlarge: the abort gates url_savename_addstr's append (#1269). */
    char BIGSTK l[HTS_URLMAXSIZE * 2];
    char BIGSTK lfull[HTS_URLMAXSIZE * 2];
    htsbuff lb = htsbuff_array(l), fb = htsbuff_array(lfull);

    if (forbidden_url != -1)
      question = 0;             // pas de question, résolu

    hts_url_forms(&lb, &fb, adr, fil);

    // tester filters (URLs autorisées ou interdites explicitement)

    // si lien primaire on saute le joker, on est pas lémur
    if (ptr == 0) {             // lien primaire, autoriser
      question = 1;             // la question sera résolue automatiquement
      forbidden_url = upper_refused = 0;
      may_set_prio_to = 0;      // clear may-set flag
    } else {
      // eternal depth first
      // vérifier récursivité extérieure
      if (opt->extdepth > 0) {
        if (ptr > 0) {
          // well, this is kinda a hak
          // we don't want to mirror EVERYTHING, and we have to decide where to stop
          // there is no way yet to tag "external" links, and therefore links that are
          // "weak" (authorized depth < external depth) are just not considered for external
          // hack
          if (heap_at(opt, ptr)->depth > opt->extdepth) {
            // *set_prio_to = opt->extdepth + 1;
            *set_prio_to = 1 + (opt->extdepth);
            may_set_prio_to = 0;        // clear may-set flag
            forbidden_url = upper_refused = 0; // authorized
            question = 0;               // auto-resolved
            hts_log_print(opt, LOG_DEBUG,
                          "(wizard) forced to accept link (external depth): "
                          "link %s at %s%s",
                          l, adr_nologin(opt, heap_adr(opt, ptr)),
                          heap_fil(opt, ptr));
          }
        }
      }
      // filters
      {
        int jok;
        const char *mdepth = "";

        // filters, 0=sait pas 1=ok -1=interdit
        {
          int jokDepth = 0;

          jok = fa_strjoker_dual(HTS_JOKER_URL, _FILTERS, *_FILTERS_PTR, lfull,
                                 l, NULL, NULL, &jokDepth);
          mdepth = _FILTERS[jokDepth];
        }

        if (jok == 1) {         // autorisé
          filters_answer = 1;   // décision prise par les filtres
          question = 0;         // ne pas poser de question, autorisé
          forbidden_url = upper_refused = 0; // URL authorized
          may_set_prio_to = 0;  // clear may-set flag
          hts_log_print(
              opt, LOG_DEBUG,
              "(wizard) explicit authorized (%s) link: link %s at %s%s", mdepth,
              l, adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
        } else if (jok == -1) { // forbidden
          filters_answer = 1;   // décision prise par les filtres
          question = 0;         // ne pas poser de question:
          forbidden_url = 1;    // URL forbidden
          upper_refused = 0;
          *why_out = hts_is_ban_rule(opt, mdepth) ? HTS_REFUSAL_HOST_BANNED
                                                  : HTS_REFUSAL_FILTER;
          strlcpybuff(rule.p, mdepth, rule.size);
          hts_log_print(
              opt, LOG_DEBUG,
              "(wizard) explicit forbidden (%s) link: link %s at %s%s", mdepth,
              l, adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
        }                       // sinon on touche à rien
      }
    }

    // vérifier mode mirror links
    if (question) {
      if (opt->mirror_first_page) {     // mode mirror links
        if (heap_at(opt, ptr)->precedent == 0) { // parent=primary!
          forbidden_url = upper_refused = 0;   // authorized
          may_set_prio_to = 0;  // clear may-set flag
          question = 1;         // résolution auto
          force_mirror = HTS_WIZARD_MIRROR_LINK;
          hts_log_print(
              opt, LOG_DEBUG, "(wizard) explicit mirror link: link %s at %s%s",
              l, adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
        }
      }
    }
    // on doit poser la question.. peut on la poser?
    // (oui je sais quel preuve de délicatesse, merci merci)      
    if ((question) && (ptr > 0) && (!force_mirror)) {
      if (opt->wizard == HTS_WIZARD_AUTO) {
        question = 0;
        forbidden_url = 1;
        upper_refused = 0;
        *why_out = meme_adresse ? HTS_REFUSAL_NO_RULE : foreign_why;
        hts_log_print(opt, LOG_DEBUG,
                      "(wizard) ambiguous forbidden link: link %s at %s%s", l,
                      adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
      }
    }
    // vérifier robots.txt
    if (opt->robots && checkrobots(_ROBOTS, adr, fil) == -1) {
      if (!hts_robots_forbids(opt, adr, fil,
                              (!question && filters_answer) ? HTS_TRUE
                                                            : HTS_FALSE,
                              (forbidden_url == 1) ? HTS_TRUE : HTS_FALSE)) {
        if (!forbidden_url) {
          hts_log_print(
              opt, LOG_DEBUG,
              "Warning link followed against robots.txt: link %s at %s%s", l,
              adr_nologin(opt, adr), fil);
        }
      } else {
        forbidden_url = 1;
        upper_refused = 0;
        question = 0;
        *why_out = HTS_REFUSAL_ROBOTS;
        rule.p[0] = '\0';
        hts_log_print(opt, LOG_DEBUG,
                      "(robots.txt) forbidden link: link %s at %s%s", l,
                      adr_nologin(opt, adr), fil);
      }
    }

    if (!question) {
      if (!forbidden_url) {
        hts_log_print(opt, LOG_DEBUG,
                      "(wizard) shared foreign domain link: link %s at %s%s", l,
                      adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
      } else {
        hts_log_print(opt, LOG_DEBUG,
                      "(wizard) cancelled foreign domain link: link %s at %s%s",
                      l, adr_nologin(opt, heap_adr(opt, ptr)),
                      heap_fil(opt, ptr));
      }
    }

    /* en cas de question, ou lien primaire (enregistrer autorisations) */
    if (question || (ptr == 0)) {
      const char *s = NULL; /* the front end's raw reply, NULL if unasked */
      int n = 0;

      // si primaire (plus bas) alors ...
      if ((ptr != 0) && (force_mirror == 0)) {
        char BIGSTK tempo[HTS_URLMAXSIZE * 2];

        hts_wizard_prompt_url(HTS_BUF(tempo), adr, fil);
        s = RUN_CALLBACK1(opt, query3, tempo);
        n = hts_wizard_parse_reply(s);
        io_flush;
      } else {                  // lien primaire: autoriser répertoire entier       
        if (!force_mirror) {
          if ((opt->seeker & HTS_SEEKER_DOWN) == 0) {
            n = HTS_WIZARD_MIRROR_DIR_FILES;
          } else {
            n = HTS_WIZARD_MIRROR_LINK;
          }
        } else                  // forcer valeur (sub-wizard)
          n = force_mirror;
      }

      {
        const int before = forbidden_url;

        hts_wizard_apply_verdict(opt, n, adr, fil, &forbidden_url, set_prio_to);
        if (forbidden_url == 1 && before != 1)
          *why_out = HTS_REFUSAL_WIZARD;
      }
      {
        const int inserted = hts_wizard_insert_filters(
            opt, n, adr, fil,
            (opt->seeker & HTS_SEEKER_UP) != 0 ? HTS_TRUE : HTS_FALSE);

        /* the built-in query3 answers "" for nobody, so ask who replied */
        if (s != NULL && HAS_CALLBACK(opt, query3)) {
          char BIGSTK list[HTS_WIZARD_MAX_FILTERS * (HTS_FILTER_SLOT_SIZE + 1)];
          htsbuff added = htsbuff_array(list);
          int slot;

          /* read the slots back, so the log cannot drift from them */
          for (slot = opt->wizard_filters - inserted;
               slot < opt->wizard_filters; slot++) {
            if (added.len != 0)
              htsbuff_cat(&added, " ");
            htsbuff_cat(&added, _FILTERS[slot]);
          }
          hts_log_print(
              opt, LOG_NOTICE, "(wizard) answer '%s' (n=%d) for %s%s: %s%s%s",
              s, n, adr_nologin(opt, adr), fil,
              forbidden_url == 1   ? "forbidden"
              : forbidden_url == 0 ? "allowed"
                                   : "no verdict",
              added.len != 0 ? ", filters: " : "", htsbuff_str(&added));
        }
      }

    }                           // test du wizard sur l'url
  } // fin du test wizard..

  // -------------------- FINAL PHASE --------------------
  // Test if the "Near" test won
  if (may_set_prio_to && forbidden_url == 0) {
    *set_prio_to = may_set_prio_to;
  }

  *upper_refused_out = upper_refused;

  return forbidden_url;
#undef _FILTERS
#undef _FILTERS_PTR
#undef _ROBOTS
}

int hts_acceptmime(httrackp * opt, int ptr,
                   const char *adr, const char *fil, const char *mime) {
#define _FILTERS     (*opt->filters.filters)
#define _FILTERS_PTR (opt->filters.filptr)
#define _ROBOTS      ((robots_wizard*)opt->robotsptr)
  int forbidden_url = -1;
  const char *mdepth = "";
  int jokDepth = 0;
  int jok = 0;
  hts_refusal why = HTS_REFUSAL_MIME;

  /* Authorized ? */
  jok = fa_strjoker(HTS_JOKER_MIME, _FILTERS, *_FILTERS_PTR, mime, NULL, NULL,
                    &jokDepth);
  if (jok != 0) {
    mdepth = _FILTERS[jokDepth];
    if (jok == 1) {             // autorisé
      forbidden_url = 0;        // URL autorisée
      hts_log_print(opt, LOG_DEBUG,
                    "(wizard) explicit authorized (%s) link %s%s: mime '%s'",
                    mdepth, adr_nologin(opt, adr), fil, mime);
    } else if (jok == -1) {     // forbidden
      forbidden_url = 1;        // URL interdite
      hts_log_print(opt, LOG_DEBUG,
                    "(wizard) explicit forbidden (%s) link %s%s: mime '%s'",
                    mdepth, adr_nologin(opt, adr), fil, mime);
    }                           // sinon on touche à rien
  }
  /* userdef test */
  {
    int test_url =
      RUN_CALLBACK4(opt, check_mime, adr, fil, mime, forbidden_url);
    if (test_url != -1) {
      if (test_url == 1 && forbidden_url != 1)
        why = HTS_REFUSAL_CALLBACK;
      forbidden_url = test_url;
    }
  }
  /* No --control rule or callback may pass a lower rule's refusal. */
  {
    const int below = hts_control_rules_below(opt);

    if (forbidden_url != 1 && below > 0 &&
        fa_strjoker(HTS_JOKER_MIME, _FILTERS, below, mime, NULL, NULL,
                    &jokDepth) == -1) {
      forbidden_url = 1;
      mdepth = _FILTERS[jokDepth];
      why = HTS_REFUSAL_MIME;
    }
  }
  /* This skips hts_link_refused(), because a probe's page can be unknown. */
  if (forbidden_url == 1)
    hts_changes_refused(opt, adr, fil, hts_refusal_name(why));
  if (forbidden_url == 1 && (opt->events || opt->stats_patterns)) {
    int found_on = ptr;

    /* a transfer names the queued link's page; a type probe is not queued
       yet, and the parser reports it */
    if (ptr < 0) {
      const int link = hash_read(opt->hash, adr, fil, HASH_STRUCT_ADR_PATH);

      found_on = link >= 0 ? heap_at(opt, link)->precedent : -1;
      if (link >= 0 && found_on == link) /* a self-parented seed */
        found_on = 0;
    }
    /* the engine's own robots.txt fetch is not a crawl refusal */
    if (found_on >= 0 && strcmp(fil, "/robots.txt") != 0)
      hts_events_refused(opt, found_on, adr, fil, why,
                         why == HTS_REFUSAL_MIME ? mdepth : NULL);
  }
  return forbidden_url;
#undef _FILTERS
#undef _FILTERS_PTR
#undef _ROBOTS
}

hts_boolean hts_link_is_foreign_asset(httrackp *opt, int ptr) {
  int parent;
  const char *host;

  if (ptr <= 0)
    return HTS_FALSE;
  parent = heap_at(opt, ptr)->precedent;
  /* Seeds hang off the synthetic primary link 0: the user asked for those. */
  if (parent <= 0 || parent >= opt->lien_tot)
    return HTS_FALSE;
  if (ishtml(opt, heap_at(opt, ptr)->fil) != 0) /* hypertext, or no telling */
    return HTS_FALSE;
  /* adr carries the scheme and any user:pw@, so compare bare authorities. */
  host = jump_identification_const(heap_at(opt, ptr)->adr);
  /* an empty host matches no parent, not even an empty one */
  return *host == '\0' || !hts_streq_ci(host, jump_identification_const(
                                                  heap_at(opt, parent)->adr));
}

// tester taille
int hts_testlinksize(httrackp * opt, const char *adr, const char *fil, LLint size) {
  int jok = 0;

  if (!hts_wizard_url_fits(adr, fil))
    return -1; // interdit
  if (size >= 0) {
    /* Don't enlarge: the abort gates url_savename_addstr's append (#1269). */
    char BIGSTK l[HTS_URLMAXSIZE * 2];
    char BIGSTK lfull[HTS_URLMAXSIZE * 2];
    htsbuff lb = htsbuff_array(l), fb = htsbuff_array(lfull);
    LLint sz = size;
    int size_flag = 0;

    hts_url_forms(&lb, &fb, adr, fil);
    // filters: 0 = unknown, 1 = accepted, -1 = refused
    jok =
        fa_strjoker_dual(HTS_JOKER_URL, *opt->filters.filters,
                         *opt->filters.filptr, lfull, l, &sz, &size_flag, NULL);
    /* A --control rule cannot pass a size limit set below its layer. */
    if (jok != -1 || !size_flag) {
      const int below = hts_control_rules_below(opt);
      LLint below_sz = size;
      int below_flag = 0;

      if (below > 0 &&
          fa_strjoker_dual(HTS_JOKER_URL, *opt->filters.filters, below, lfull,
                           l, &below_sz, &below_flag, NULL) == -1) {
        jok = -1;
        sz = below_sz;
        size_flag = below_flag;
      }
    }
    if (jok == 1) {
      hts_log_print(opt, LOG_DEBUG,
                    "File confirmed (size test): %s%s (" LLintP ")",
                    adr_nologin(opt, adr), fil, (LLint) (size));
    } else if (jok == -1) {
      if (size_flag) { /* refused because of its size */
        hts_log_print(opt, LOG_DEBUG,
                      "File cancelled due to its size: %s%s (" LLintP
                      ", limit: " LLintP ")",
                      adr_nologin(opt, adr), fil, (LLint) (size), (LLint) (sz));
      } else {
        jok = 1;
      }
    }
  }
  return jok;
}
