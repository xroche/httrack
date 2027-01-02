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

Please visit our Website: http://www.httrack.com
*/

/* Fuzz the real htsparse() over a mocked engine: the minimal crawl state
   httpmirror() builds, then a page walked through the parser and discarded. The
   str/stre wiring below mirrors htsparse()'s call site in htscore.c; update it
   in lockstep if those structs gain a field the parser reads. */
#include "fuzz.h"

#include "httrack-library.h"
#include "htscore.h"
#include "htsback.h"
#include "htshash.h"
#include "htsrobots.h"
#include "htsparse.h"
#include "htsmodules.h"
#include "coucal.h"

/* The engine hands htsparse the page's declared charset; NULL turns conversion
   off (-%T0) and "" is the undeclared case the parser guesses iso-8859-1 for.
   Both, plus a real charset, reach different transforms, so the input picks. */
static const char *const charsets[] = {
    NULL,          "",     "iso-8859-1", "utf-8", "shift_jis", "windows-1252",
    "iso-2022-jp", "big5", "koi8-r",
};

/* The second byte picks the declared type and a file name to match, since
   compare_mime() guesses from the extension when the type is unknown. */
/* indexes pinned by generate-extra-seeds.py HP_*; append only */
static const struct {
  const char *mime;
  const char *file;
} modes[] = {
    {"text/html", "/index.html"},
    {"application/javascript", "/s.js"},
    {"text/css", "/s.css"},
    {"audio/x-pn-realaudio", "/p.ram"},
    {"audio/x-mpegurl", "/p.m3u"},
    {"application/x-authorware-map", "/m.aam"},
    {"text/xml", "/f.xml"},
    {"application/xml", "/f.rss"},
    {"image/svg+xml", "/i.svg"},
    {"application/xhtml+xml", "/index.xhtml"},
    {"application/octet-stream", "/s.js"}, /* extension guessing */
};

/* The third byte holds option bits. All bits clear give the old fixed setup. */
#define OPT_ROBOTS_MASK 0x03 /* opt->robots, 0 to 3 */
/* bits 2-4: urlmode, offset so 0 stays relative */
#define OPT_URLMODE_SHIFT 2
#define OPT_URLMODE_MASK 0x07
#define URLMODE_COUNT 6 /* hts_urlmode values in htsopt.h */
#define OPT_MIMEHTML 0x20
#define OPT_MAKEINDEX 0x40 /* makeindex fires only at the page's depth */
#define OPT_NO_JAVASCRIPT 0x80

/* What one parse found and wrote, for the no-link invariant. */
typedef struct fuzz_seen {
  int links; /* links the parser reported */
  char *out; /* the page it wrote, or NULL */
  size_t out_len;
} fuzz_seen;

static int fuzz_linkdetected(t_hts_callbackarg *carg, httrackp *opt,
                             char *link) {
  (void) opt;
  (void) link;
  ((fuzz_seen *) CALLBACKARG_USERDEF(carg))->links++;
  return 1;
}

static int fuzz_postprocess(t_hts_callbackarg *carg, httrackp *opt, char **html,
                            int *len, const char *adr, const char *fil) {
  fuzz_seen *const seen = (fuzz_seen *) CALLBACKARG_USERDEF(carg);

  (void) opt;
  (void) adr;
  (void) fil;
  freet(seen->out);
  seen->out = malloct((size_t) *len + 1);
  if (seen->out != NULL) {
    if (*len > 0) // an empty page may come back as NULL
      memcpy(seen->out, *html, (size_t) *len);
    seen->out_len = (size_t) *len;
  }
  return 0;
}

/* A page with no link is written back as it came, bar a '#' the parser may
   add and the NUL bytes it turns into nul_as. */
static void fuzz_check_copy(const uint8_t *in, size_t size,
                            const fuzz_seen *seen, char nul_as) {
  size_t i = 0, j = 0;

  for (; j < seen->out_len; j++) {
    if (i < size && seen->out[j] == (in[i] == '\0' ? nul_as : (char) in[i]))
      i++;
    else if (seen->out[j] != '#')
      abort();
  }
  if (i != size)
    abort();
}

/* Does the page hold the word codebase, in any case? */
static hts_boolean fuzz_has_codebase(hts_span s) {
  for (; s.len != 0; s = hts_span_skip(s, 1)) {
    if (hts_span_starts_with_ci(s, hts_span_of("codebase")))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* htsparse ignores str.addLink on the internal parse; stub it. */
static int fuzz_addlink(htsmoduleStruct *str, char *link) {
  (void) str;
  (void) link;
  return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static int inited = 0;
  static char empty_template[] = "";

  const char *charset;
  unsigned mode, bits;
  httrackp *opt;
  cache_back cache;
  hash_struct hash;
  robots_wizard robots;
  struct_back *sback;
  char **filters = NULL;
  int filptr = 0;

  htsblk r;
  htsmoduleStruct str;
  htsmoduleStructExtended stre;
  int ptr, error = 0;
  hts_errpage store_errpage = HTS_ERRPAGE_NONE;
  int makeindex_done = 0, makeindex_links = 0;
  FILE *makeindex_fp = NULL;
  char makeindex_firstlink[HTS_URLMAXSIZE * 2] = "";
  LLint stat_fragment = 0, makestat_total = 0;
  TStamp makestat_time = 0;
  int makestat_lnk = 0;
  int seed_failure = 0;
  char base[HTS_URLMAXSIZE * 2] = "";
  char codebase[HTS_URLMAXSIZE * 2] = "";
  char err_msg[1024] = "";
  fuzz_seen seen = {0};
  hts_boolean check_copy;

  if (size < 3)
    return 0;
  charset = charsets[data[0] % (sizeof(charsets) / sizeof(charsets[0]))];
  // the next bit of the first byte turns the footer off and the check on
  check_copy = (data[0] / (sizeof(charsets) / sizeof(charsets[0]))) & 1;
  mode = data[1] % (sizeof(modes) / sizeof(modes[0]));
  bits = data[2];
  data += 3, size -= 3;

  if (!inited) {
    hts_init();
    inited = 1;
  }

  opt = hts_create_opt();
  opt->log = opt->errlog = NULL;
  opt->robots = (int) (bits & OPT_ROBOTS_MASK);
  opt->urlmode = (HTS_URLMODE_RELATIVE +
                  ((bits >> OPT_URLMODE_SHIFT) & OPT_URLMODE_MASK)) %
                 URLMODE_COUNT;
  opt->mimehtml = (bits & OPT_MIMEHTML) != 0;
  if (bits & OPT_NO_JAVASCRIPT)
    opt->parsejava |= HTSPARSE_NO_JAVASCRIPT;
  if (check_copy) {
    StringClear(opt->footer);
    CHAIN_FUNCTION(opt, linkdetected, fuzz_linkdetected, &seen);
    CHAIN_FUNCTION(opt, postprocess, fuzz_postprocess, &seen);
  }

  memset(&cache, 0, sizeof(cache));
  cache.type = 0; /* no on-disk cache */
  cache.hashtable = coucal_new(0);
  cache.cached_tests = coucal_new(0);
  coucal_value_is_malloc(cache.cached_tests, 1);

  memset(&robots, 0, sizeof(robots)); /* list head: no host, no rules */
  opt->robotsptr = &robots;

  opt->maxfilter = hts_max_int(opt->maxfilter, 128);
  filters_init(&filters, opt->maxfilter, 0);
  opt->filters.filters = &filters;
  opt->filters.filptr = &filptr;

  opt->hash = &hash;
  hts_record_init(opt);
  hash_init(opt, &hash, opt->urlhack);
  hash.liens = (const lien_url *const *const *) &opt->liens;

  sback = back_new(opt, opt->maxsoc * 32 + 1024);

  /* ptr=1 selects full HTML parsing and the rewriter. */
  hts_record_link(opt, "example.com", "/", "/dev/null", "", "", NULL);
  hts_record_link(opt, "example.com", modes[mode].file, "/dev/null", "", "",
                  NULL);
  ptr = 1;
  if (bits & OPT_MAKEINDEX) {
    /* pre-opened index file, so output goes to /dev/null */
    opt->depth = heap_at(opt, ptr)->depth;
    makeindex_fp = fopen("/dev/null", "wb");
  }

  /* NUL-terminated in a size+1 alloc: htsparse one-past-reads onto the NUL. */
  hts_init_htsblk(&r);
  r.statuscode = 200;
  r.size = (LLint) size;
  r.adr = malloct(size + 1);
  if (size)
    memcpy(r.adr, data, size);
  r.adr[size] = '\0';
  strcpybuff(r.contenttype, modes[mode].mime);

  memset(&str, 0, sizeof(str));
  memset(&stre, 0, sizeof(stre));
  str.err_msg = err_msg;
  str.filename = heap_at(opt, ptr)->sav;
  str.mime = r.contenttype;
  str.url_host = heap_at(opt, ptr)->adr;
  str.url_file = heap_at(opt, ptr)->fil;
  str.size = (int) r.size;
  str.addLink = fuzz_addlink;
  str.opt = opt;
  str.sback = sback;
  str.cache = &cache;
  str.hashptr = &hash;
  str.numero_passe = 0;
  str.ptr_ = &ptr;
  str.page_charset_ = charset;

  stre.r_ = &r;
  stre.error_ = &error;
  stre.exit_xh_ = &opt->state.exit_xh;
  stre.store_errpage_ = &store_errpage;
  stre.base = base;
  stre.codebase = codebase;
  stre.filters_ = &filters;
  stre.filptr_ = &filptr;
  stre.robots_ = &robots;
  stre.hash_ = &hash;
  stre.makeindex_done_ = &makeindex_done;
  stre.makeindex_fp_ = &makeindex_fp;
  stre.makeindex_links_ = &makeindex_links;
  stre.makeindex_firstlink_ = makeindex_firstlink;
  stre.template_header_ = empty_template;
  stre.template_body_ = empty_template;
  stre.template_footer_ = empty_template;
  stre.stat_fragment_ = &stat_fragment;
  stre.makestat_time_ = &makestat_time;
  stre.makestat_fp = NULL;
  stre.makestat_total_ = &makestat_total;
  stre.makestat_lnk_ = &makestat_lnk;
  stre.maketrack_fp = NULL;
  stre.seed_failure_ = &seed_failure;

  (void) htsparse(&str, &stre);
  // the applet swap moves attributes with no link to show for it
  if (check_copy && seen.links == 0 && seen.out != NULL &&
      !fuzz_has_codebase(hts_span_at((const char *) data, size)))
    fuzz_check_copy(data, size, &seen,
                    is_link_list_mime(opt, r.contenttype, heap_fil(opt, ptr))
                        ? ' '
                        : '\x7f');
  freet(seen.out);

  if (makeindex_fp != NULL)
    fclose(makeindex_fp);
  freet(r.adr);
  back_delete_all(opt, &cache, sback);
  back_free(&sback);
  hash_free(&hash);
  coucal_delete(&cache.hashtable);
  coucal_delete(&cache.cached_tests);
  checkrobots_free(&robots);
  if (filters != NULL) {
    if (filters[0] != NULL)
      freet(filters[0]);
    freet(filters);
  }
  hts_record_free(opt);
  hts_free_opt(opt);
  return 0;
}
