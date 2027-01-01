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
/* File: htsindex.c                                             */
/*       keyword indexing system (search index)                 */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsindex.h"
#include "htsglobal.h"
#include "htslib.h"
#include "htslines.h"
#include "htsio.h"
#include "htsarrays.h"

#include "htshash.h"
#include "coucal.h"

/* Keyword Indexer Parameters */

// Maximum length for a keyword
#define KEYW_LEN             50
/* sscanf width for the char[KEYW_LEN + 32] words below: a format width has to
   be a literal, so the static assertion next to it is what ties the two. */
#define KEYW_SCAN_WIDTH "81"
// Minimum length for a keyword - MUST NOT BE NULL!!!
#define KEYW_MIN_LEN         3
// What characters to accept? - MUST NOT BE EMPTY AND MUST NOT CONTAIN THE SPACE
// (32) CHARACTER!!!
#define KEYW_ACCEPT          "abcdefghijklmnopqrstuvwxyz0123456789-_."
// Letters U+00C0..U+00FF (UTF-8 C3 80..C3 BF) folded to ASCII, '*' if none
// ('*' is neither accepted nor a space, so such a word is dropped)
#define KEYW_LATIN1_FOLD                                                       \
  "aaaaaa*ceeeeiiii*nooooo*ouuuuy**"                                           \
  "aaaaaa*ceeeeiiii*nooooo*ouuuuy*y"
// These (accepted) characters will be ignored at beginning of a keyword
#define KEYW_IGNORE_BEG       "-_."
// These (accepted) characters will be stripped if at the end of a keyword
#define KEYW_STRIP_END       "-_."
// Words beginning with these (accepted) characters will be ignored
#define KEYW_NOT_BEG         "0123456789"
// Treat these characters as space characters - MUST NOT BE EMPTY!!!
#define KEYW_SPACE           " ',;:!?\"\x0d\x0a\x09\x0b\x0c"
// Common words (the,for..) detector
// If a word represents more than KEYW_USELESS1K (%1000) of total words, then ignore it
// 5 (0.5%)
#define KEYW_USELESS1K       5
// If a word is present in more than KEYW_USELESS1KPG (%1000) pages, then ignore it
// 800 (80%)
#define KEYW_USELESS1KPG     800
// This number will be reduced by index hit for sorting purpose
// leave it as it is here if you don't REALLY know what you are doing
// Yes, I may be the only person, maybe
#define KEYW_SORT_MAXCOUNT 999999999

/* End of Keyword Indexer Parameters */

/* A word of one page, as index_finish sorts and prints it. */
typedef struct index_line {
  char *key;        /* "word count" */
  const char *name; /* the page's saved name, owned by indexer.pages */
} index_line;

static int index_line_cmp(const void *_e1, const void *_e2);

/* The whole mirror's indexing state: only index_init resets it. */
static struct {
  int lines;              /* entries in tmp */
  int words;              /* every kept word, repeats included */
  FILE *tmp;              /* "word count page" lines, until index_finish */
  /* Each page's saved name, held once so a line costs its word, not the name */
  TypedArray(char *) pages;
} indexer = {0, 0, NULL, EMPTY_TYPED_ARRAY};

/* Release every page name, and the array that holds them. */
static void index_free_pages(void) {
  size_t i;

  for (i = 0; i < TypedArraySize(indexer.pages); i++)
    freet(TypedArrayNth(indexer.pages, i));
  TypedArrayFree(indexer.pages);
}

/* Store a copy of a page's saved name and set its number. Returns HTS_FALSE,
   with the names untouched, when memory runs out. */
static hts_boolean index_add_page(const char *name, size_t *page) {
  char *copy = strdupt(name);

  if (copy == NULL)
    return HTS_FALSE;
  if (!TypedArrayPush(indexer.pages, copy)) {
    freet(copy);
    return HTS_FALSE;
  }
  *page = TypedArraySize(indexer.pages) - 1;
  return HTS_TRUE;
}

/* 
  Init index 
*/
void index_init(const char *indexpath) {
  char catbuff[CATBUFF_SIZE];

  if (hts_path_join(HTS_BUF(catbuff), indexpath, "index.txt"))
    UNLINK(catbuff);
  if (hts_path_join(HTS_BUF(catbuff), indexpath, "sindex.html"))
    UNLINK(catbuff);
  indexer.lines = 0;
  indexer.words = 0;
  index_free_pages();
  if (indexer.tmp)
    fclose(indexer.tmp);
  indexer.tmp = tmpfile();
}

/* End of a word: drop or clean the pending keyword, store it, then clear it. */
static void index_store_word(coucal WordIndexHash, FILE *tmpfp, char *keyword) {
  int len = (int) strlen(keyword);

  /* Avoid these words */
  if (len > 0) {
    if (strchr(KEYW_NOT_BEG, keyword[0])) {
      keyword[(len = 0)] = '\0';
    }
  }

  /* Strip ending . and so */
  {
    int ok = 0;

    while ((len = (int) strlen(keyword)) && (!ok)) {
      if (strchr(KEYW_STRIP_END, keyword[len - 1])) { /* strip it */
        keyword[len - 1] = '\0';
      } else
        ok = 1;
    }
  }

  /* Store it ? */
  if (len >= KEYW_MIN_LEN) {
    indexer.words++;
    if (coucal_inc(WordIndexHash, keyword) == 1) { /* added new */
      fprintf(tmpfp, "%s\n", keyword);
    }
  }
  keyword[0] = '\0';
}

/* 
   Indexing system
   A little bit dirty, (quick'n dirty, in fact)
   But should be okay on most cases
   Tags and javascript handled (ignored)
*/
/* Note: utf-8 */
int index_keyword(hts_span html, const char *mime, const char *filename,
                  const char *indexpath) {
  char catbuff[CATBUFF_SIZE];
  int intag = 0, inscript = 0, incomment = 0;
  char keyword[KEYW_LEN + 32];
  size_t i = 0;

  coucal WordIndexHash = NULL;
  FILE *tmpfp = NULL;

  //

  // Check parameters
  if (!html.p || !html.len)
    return 0;
  if (!mime)
    return 0;
  if (!filename)
    return 0;

  // Check MIME type
  if (is_html_mime_type(mime)) {
    inscript = 0;
  }
  // FIXME - temporary fix for image/svg+xml (svg)
  // "IN XML" (html like, in fact :) )
  else if ((hts_streq_ci(mime, "image/svg+xml")) ||
           (hts_streq_ci(mime, "image/svg-xml"))) {
    inscript = 0;
  } else if (is_javascript_mime_type(mime) ||
             (hts_streq_ci(mime, "text/css"))) {
    inscript = 1;
  } else
    return 0;

  // Temporary file
  tmpfp = tmpfile();
  if (!tmpfp)
    return 0;

  // Create hash structure
  // Hash tables rulez da world!
  WordIndexHash = coucal_new(0);
  if (!WordIndexHash) {
    fclose(tmpfp);
    return 0;
  }

  // Start indexing this page
  keyword[0] = '\0';
  while (i < html.len) {
    const hts_span rest = hts_span_skip(html, i);

    /* a tag ends the pending word */
    if (html.p[i] == '<' && !inscript && !incomment && !intag)
      index_store_word(WordIndexHash, tmpfp, keyword);
    if (hts_span_starts_with_ci(rest, hts_span_of("<script"))) {
      inscript = 1;
    } else if (hts_span_starts_with_ci(rest, hts_span_of("<!--"))) {
      incomment = 1;
    } else if (hts_span_starts_with_ci(rest, hts_span_of("</script"))) {
      if (!incomment) {
        inscript = 0;
        intag = 1;
      }
    } else if (hts_span_starts_with(rest, hts_span_of("-->"))) {
      incomment = 0;
    } else if (html.p[i] == '<') {
      if (!inscript)
        intag = 1;
    } else if (html.p[i] == '>') {
      intag = 0;
    } else {
      // Okay, parse keywords
      if ((!inscript) && (!incomment) && (!intag)) {
        char cchar = html.p[i];
        int len = (int) strlen(keyword);

        // Replace (ignore case, and so on..)
        if (cchar >= 'A' && cchar <= 'Z') {
          cchar = (char) (cchar + ('a' - 'A'));
        } else if ((unsigned char) cchar == 0xC3 && i + 1 < html.len &&
                   ((unsigned char) html.p[i + 1] & 0xC0) == 0x80) {
          cchar = KEYW_LATIN1_FOLD[(unsigned char) html.p[i + 1] & 0x3F];
          i++; /* second byte of the UTF-8 pair */
        }

        if (strchr(KEYW_ACCEPT, cchar)) {
          /* Ignore some characters at beginning */
          if ((len > 0) || (!strchr(KEYW_IGNORE_BEG, cchar))) {
            keyword[len++] = cchar;
            keyword[len] = '\0';
          }
        } else if ((strchr(KEYW_SPACE, cchar)) || (!cchar)) {

          index_store_word(WordIndexHash, tmpfp, keyword);
          keyword[(len = 0)] = '\0';
        } else                  /* Invalid */
          keyword[(len = 0)] = '\0';

        if (len > KEYW_LEN) {
          keyword[(len = 0)] = '\0';
        }
      }
    }

    i++;
  }

  if (!inscript && !incomment && !intag)
    index_store_word(WordIndexHash, tmpfp, keyword);

  // Reset temp file
  fseek(tmpfp, 0, SEEK_SET);

  // Process indexing for this page
  {
    const char *const name = strncmp(fslash(HTS_BUF(catbuff), indexpath),
                                     filename, strlen(indexpath)) == 0
                                 ? filename + strlen(indexpath)
                                 : filename;
    size_t page = 0;

    /* a page whose name could not be stored is left out of the index */
    if (indexer.tmp && index_add_page(name, &page)) {
      while(!feof(tmpfp)) {
        char line[KEYW_LEN + 32];

        linput(tmpfp, HTS_BUF_N(line, KEYW_LEN + 2));
        if (strnotempty(line)) {
          intptr_t e = 0;

          if (coucal_read(WordIndexHash, line, &e)) {
            // Add entry for this file and word
            fprintf(indexer.tmp, "%s %d %lu\n", line,
                    (int) (KEYW_SORT_MAXCOUNT - e), (unsigned long) page);
            indexer.lines++;
          }
        }
      }
    }
  }

  // Delete temp file
  fclose(tmpfp);
  tmpfp = NULL;

  // Clear hash table
  coucal_delete(&WordIndexHash);
  return 1;
}

/* Close a word's block: its total, or "ignored" over it if it is too common. */
static void index_close_word(FILE *fp, hts_kindex mode, LLint total_hit,
                             LLint total_line, int index, long last_pos) {
  if (mode == HTS_KINDEX_TEXT)
    fprintf(fp, "\t=%lld\r\n", (long long) total_hit);
  if ((((total_hit * 1000) / indexer.words) >= KEYW_USELESS1K) ||
      (((total_line * 1000) / index) >= KEYW_USELESS1KPG)) {
    fseek(fp, last_pos, SEEK_SET);
    if (mode == HTS_KINDEX_TEXT)
      fprintf(fp, "\tignored (%d)\r\n",
              (int) ((total_hit * 1000) / indexer.words));
    else
      fprintf(fp, "(ignored) [%lld hits]<br>\r\n", (long long) total_hit);
  } else {
    if (mode == HTS_KINDEX_TEXT)
      fprintf(fp, "\t(%d)\r\n", (int) ((total_hit * 1000) / indexer.words));
  }
}

/* Write the HTML or text index of the sorted lines tab[0..index-1]. */
static void index_write(FILE *fp, hts_kindex mode, const index_line *tab,
                        int index) {
  char current_word[KEYW_LEN + 32];
  char word[KEYW_LEN + 32];
  int hit;
  int i;
  LLint total_hit = 0;
  LLint total_line = 0;
  long last_pos = 0;
  char word0 = '\0';

  HTS_STATIC_ASSERT(sizeof(word) == 82, keyw_scan_width_matches);
  current_word[0] = '\0';

  if (mode == HTS_KINDEX_HTML) {
    for (i = 0; i < index; i++) {
      if (word0 != tab[i].key[0]) {
        word0 = tab[i].key[0];
        fprintf(fp, " <a href=\"#%c\">%c</a>\r\n", word0, word0);
      }
    }
    word0 = '\0';
    fprintf(fp, "<br><br>\r\n");
    fprintf(fp, "<table width=\"100%%\" "
                "border=\"0\">\r\n<tr>\r\n<td>word</td>\r\n<td>location\r\n");
  }

  for (i = 0; i < index; i++) {
    const char *const a = tab[i].name;

    /* the width follows the buffer, not the smaller keyword cap */
    if (sscanf(tab[i].key, "%" KEYW_SCAN_WIDTH "s %d", word, &hit) != 2)
      continue;
    hit = KEYW_SORT_MAXCOUNT - hit;
    if (strcmp(word, current_word)) { /* New word */
      if (total_hit)
        index_close_word(fp, mode, total_hit, total_line, index, last_pos);
      if (mode == HTS_KINDEX_TEXT)
        fprintf(fp, "%s\r\n", word);
      else { // HTML
        fprintf(fp, "</td></tr>\r\n");
        if (word0 != word[0]) {
          word0 = word[0];
          fprintf(fp, "<th>%c</th>\r\n", word0);
          fprintf(fp, "<a name=\"%c\"></a>\r\n", word0);
        }
        fprintf(fp, "<tr>\r\n<td>%s</td>\r\n<td>\r\n", word);
      }
      fflush(fp);
      last_pos = ftell(fp);
      strcpybuff(current_word, word);
      total_hit = total_line = 0;
    }
    total_hit += hit;
    total_line++;
    if (mode == HTS_KINDEX_TEXT)
      fprintf(fp, "\t%d %s\r\n", hit, a);
    else { // HTML
      /* a saved name keeps '&', ';', '%' and '#', so "&colon;" would be ':' */
      char BIGSTK href[HTS_URLMAXSIZE * 2 * 3]; /* "%xx" */
      char BIGSTK text[HTS_URLMAXSIZE * 2 * 5]; /* "&amp;" */

      escape_uri_utf(a, HTS_SIZED(href));
      escape_for_html_print(a, HTS_SIZED(text));
      fprintf(fp, "<a href=\"%s\">%s</a> [%d hits]<br>\r\n", href, text, hit);
    }
  }
  if (total_hit)
    index_close_word(fp, mode, total_hit, total_line, index, last_pos);
  if (mode == HTS_KINDEX_HTML)
    fprintf(fp, "</td></tr>\r\n</table>\r\n");
  /* an "ignored" rewind can leave old bytes past the end */
  if (fflush(fp) == 0 && ftell(fp) >= 0)
    if (HTS_FTRUNCATE(fp, ftell(fp)) != 0) {
    }
}

/*
  Sort index!
*/
/* Note: NOT utf-8 */
void index_finish(const char *indexpath, hts_kindex mode) {
  char catbuff[CATBUFF_SIZE];
  index_line *tab = NULL;
  char *blk = NULL;
  FILE *fp;
  char *a, *b;
  int index = 0;
  const LLint fs = fpsize(indexer.tmp);
  /* refuse a size size_t cannot hold, or malloct() would wrap short */
  const size_t size = fs > 0 ? llint_to_size_t(fs) : (size_t) -1;

  if (size == (size_t) -1 || !indexer.tmp)
    goto done;
  tab = (index_line *) calloct((size_t) indexer.lines + 2, sizeof(*tab));
  if (!tab)
    goto done;
  blk = malloct(size + 1);
  if (!blk)
    goto done;
  fseek(indexer.tmp, 0, SEEK_SET);
  if (!hts_fread_exact(blk, size, indexer.tmp))
    goto done;

  blk[size] = '\0';
  a = blk;
  while ((b = strchr(a, '\n')) && (index < indexer.lines)) {
    char *page;

    *b = '\0';
    /* "word count page": a line naming no stored page is dropped */
    page = strrchr(a, ' ');
    if (page != NULL) {
      const unsigned long n = strtoul(page + 1, NULL, 10);

      if (n < TypedArraySize(indexer.pages)) {
        *page = '\0';
        tab[index].key = a;
        tab[index].name = TypedArrayNth(indexer.pages, n);
        index++;
      }
    }
    a = b + 1;
  }
  qsort(tab, index, sizeof(*tab), index_line_cmp);

  fclose(indexer.tmp);
  indexer.tmp = NULL;

  fp = hts_path_join(HTS_BUF(catbuff), indexpath,
                     mode == HTS_KINDEX_TEXT ? "index.txt" : "sindex.html")
           ? FOPEN(catbuff, "wb")
           : NULL;
  if (fp) {
    index_write(fp, mode, tab, index);
    fclose(fp);
  }

done:
  freet(blk);
  freet(tab);
  if (indexer.tmp)
    fclose(indexer.tmp);
  indexer.tmp = NULL;
  index_free_pages();
}

LLint index_pending_bytes(void) {
  return indexer.tmp != NULL ? fpsize(indexer.tmp) : -1;
}

/* Subroutines */

/* By "word count", then by name: the order strcmp gave "word count name". */
static int index_line_cmp(const void *_e1, const void *_e2) {
  const index_line *const e1 = (const index_line *) _e1;
  const index_line *const e2 = (const index_line *) _e2;
  const int cmp = strcmp(e1->key, e2->key);

  return cmp != 0 ? cmp : strcmp(e1->name, e2->name);
}
