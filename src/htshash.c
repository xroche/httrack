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
/*       hash table system (fast index)                         */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsopt.h"
#include "htshash.h"

/* specific definitions */
#include "htsbase.h"
#include "htsglobal.h"
#include "htscore.h"
#include "htsctype.h"
#include "htscharset.h"
#include "coucal.h"
/* END specific definitions */

// GESTION DES TABLES DE HACHAGE
// Méthode à 2 clés (adr+fil), 2e cle facultative
// hash[no_enregistrement][pos]->hash est un index dans le tableau général liens
// type: numero enregistrement - 0 est case insensitive (sav) 1 (adr+fil) 2 (former_adr+former_fil)
// recherche dans la table selon nom1,nom2 et le no d'enregistrement

/* Key free handler (NOOP) ; addresses are kept */
static void key_freehandler(void *arg, coucal_key value) {
}

/* Key duplication (pointer copy) */
static coucal_key key_duphandler(void *arg, coucal_key_const name) {
  union {
    coucal_key_const roname;
    coucal_key name;
  } u;
  u.roname = name;
  return u.name;
}

/* The bytes of a save name as a case-folding file system reads it. */
typedef struct savename_fold_iter {
  hts_span rest, cur;
} savename_fold_iter;

/* Return the next folded byte, lowercased, or -1 at the end. */
static int savename_fold_byte(savename_fold_iter *it) {
  int c;

  while (hts_span_empty(it->cur)) {
    if (hts_span_empty(it->rest))
      return -1;
    it->cur = hts_fsfold_next(&it->rest);
  }
  c = hts_tolower((unsigned char) it->cur.p[0]);
  it->cur = hts_span_skip(it->cur, 1);
  return c;
}

static savename_fold_iter savename_fold_of(hts_span s) {
  savename_fold_iter it;

  it.rest = s;
  it.cur = hts_span_at(s.p, 0);
  return it;
}

/* Write SAVE folded into KEY, clipped: the key of every save-name table. */
static void savename_key(hts_buf key, const char *save) {
  savename_fold_iter it = savename_fold_of(hts_span_of(save));
  size_t len = 0;
  int c;

  while ((c = savename_fold_byte(&it)) >= 0 && len + 1 < key.size)
    key.p[len++] = (char) c;
  key.p[len] = '\0';
}

static coucal_hashkeys key_sav_hashes(void *arg, coucal_key_const key) {
  hash_struct *const hash = (hash_struct*) arg;
  savename_key(HTS_BUF(hash->catbuff), (const char *) key);
  return coucal_hash_string(hash->catbuff);
}

static int key_sav_equals(void *arg,
                          coucal_key_const a_,
                          coucal_key_const b_) {
  savename_fold_iter a = savename_fold_of(hts_span_of((const char *) a_));
  savename_fold_iter b = savename_fold_of(hts_span_of((const char *) b_));
  int c;

  (void) arg;
  do {
    c = savename_fold_byte(&a);
    if (c != savename_fold_byte(&b))
      return 0;
  } while (c >= 0);
  return 1;
}

static const char* key_sav_debug_print(void *arg,
                                       coucal_key_const a) {
  return (const char*) a;
}

static const char* value_sav_debug_print(void *arg, coucal_value_const a) {
  return (char*) a.ptr;
}

/* Return ADR's dedup-key host, aliased before urlhack drops a www. prefix. */
static const char *key_host_alias(const hash_struct *hash, const char *adr,
                                  hts_buf buf) {
  const char *const canon =
      hts_host_alias(hash->host_alias, adr, hash->norm_host, buf);

  return canon != NULL ? canon : adr;
}

/* Return ADR past its scheme and login, and past "www." when urlhack merges
   it: the part of a host the link table compares, in any case. */
static const char *hash_url_host(const hash_struct *hash, const char *adr) {
  return hash->norm_host ? jump_normalized_const(adr)
                         : jump_identification_const(adr);
}

/* Must the table keep ADR apart as https? Same test as back_add(). */
static hts_boolean hash_url_tls(const hash_struct *hash, const char *adr) {
  return hash->split_tls && hts_starts_with_ci(adr, "https://");
}

/* Run hash_url_key() with the host alias and strip keys resolved. Store the
   length of the host part in *HOST_LEN. */
static const char *hash_url_key_(const hash_struct *hash, const char *adr_canon,
                                 const char *fil, const char *keys,
                                 hts_boolean tls, hts_buf dst,
                                 size_t *host_len) {
  const char *const adr_norm = hash_url_host(hash, adr_canon);
  size_t len = 0;

  // copy address
  assertf(adr_norm != NULL);
  /* Clip, because a wire URL feeds this, and a clipped key only collides. */
  hts_buf_append_clip(dst, &len, hts_span_of(tls ? "https://" : ""));
  hts_buf_append_clip(dst, &len, hts_span_of(adr_norm));
  *host_len = len;

  // copy link
  assertf(fil != NULL);
  {
    const hts_buf tail = hts_buf_skip(dst, strlen(dst.p));

    /* normalizing never expands, and it takes a path of at most its own
       HTS_URLMAXSIZE * 2, so bound on both */
    if ((hash->norm_slash || hash->norm_query || keys != NULL) &&
        strlen(fil) < tail.size && strlen(fil) < HTS_URLMAXSIZE * 2) {
      fil_normalized_filtered_ex(fil, tail.p, keys, hash->norm_slash,
                                 hash->norm_query);
    } else {
      (void) hts_buf_cpy_clip(tail, fil);
    }
  }
  return dst.p;
}

/* Without rules, skip the buffers the hardened build zero-fills on each call */
static hts_boolean hash_has_rules(const hash_struct *hash) {
  return hash->host_alias != NULL || hash->strip_query != NULL;
}

/* hash_url_key(), also setting *HOST_LEN to the length of the host part. */
static const char *url_key_split(hash_struct *hash, const char *adr,
                                 const char *fil, hts_buf dst,
                                 size_t *host_len) {
  assertf(adr != NULL);
  if (!hash_has_rules(hash)) {
    return hash_url_key_(hash, adr, fil, NULL, hash_url_tls(hash, adr), dst,
                         host_len);
  } else {
    char BIGSTK aliasbuf[HTS_URLMAXSIZE * 2];
    char BIGSTK keybuf[HTS_URLMAXSIZE];
    const char *const adr_canon = key_host_alias(hash, adr, HTS_BUF(aliasbuf));
    /* the per-URL strip keys apply even when urlhack is off */
    const char *const keys = hts_query_strip_keys(hash->strip_query, adr_canon,
                                                  fil, HTS_BUF(keybuf));

    return hash_url_key_(hash, adr_canon, fil, keys, hash_url_tls(hash, adr),
                         dst, host_len);
  }
}

/* see htshash.h */
const char *hash_url_key(hash_struct *hash, const char *adr, const char *fil,
                         hts_buf dst) {
  size_t host_len;

  return url_key_split(hash, adr, fil, dst, &host_len);
}

/* hash_url_key() with the host lowercased, as the link compare folds it. */
static const char *url_key_folded(hash_struct *hash, const char *adr,
                                  const char *fil, hts_buf dst) {
  size_t host_len, i;

  (void) url_key_split(hash, adr, fil, dst, &host_len);
  for (i = 0; i < host_len; i++)
    dst.p[i] = (char) hts_tolower((unsigned char) dst.p[i]);
  return dst.p;
}

/* see htshash.h */
coucal_hashkeys hash_url_hashes(hash_struct *hash, const char *adr,
                                const char *fil, hts_buf dst) {
  return coucal_hash_string(url_key_folded(hash, adr, fil, dst));
}

/* Pseudo-key (lien_url structure) hash function */
static coucal_hashkeys
key_adrfil_hashes_generic(void *arg, coucal_key_const value, const int former) {
  hash_struct *const hash = (hash_struct *) arg;
  const lien_url *const lien = (const lien_url *) value;
  const char *const adr = !former ? lien->adr : lien->former_adr;
  const char *const fil = !former ? lien->fil : lien->former_fil;

  return hash_url_hashes(hash, adr, fil, HTS_BUF(hash->normfil));
}

/* Compare as key_adrfil_equals_generic() with aliases and keys resolved. */
static int key_adrfil_equals_(hash_struct *hash, const char *a_canon,
                              const char *a_fil, const char *keysa,
                              const char *b_canon, const char *b_fil,
                              const char *keysb) {
  const char *const ja = hash_url_host(hash, a_canon);
  const char *const jb = hash_url_host(hash, b_canon);

  assertf(ja != NULL);
  assertf(jb != NULL);
  if (hts_strcasecmp(ja, jb) != 0) {
    return 0;
  }

  // now compare pathes
  if (hash->norm_slash || hash->norm_query || keysa != NULL || keysb != NULL) {
    fil_normalized_filtered_ex(a_fil, hash->normfil, keysa, hash->norm_slash,
                               hash->norm_query);
    fil_normalized_filtered_ex(b_fil, hash->normfil2, keysb, hash->norm_slash,
                               hash->norm_query);
    return strcmp(hash->normfil, hash->normfil2) == 0;
  } else {
    return strcmp(a_fil, b_fil) == 0;
  }
}

/* Pseudo-key (lien_url structure) comparison function */
static int key_adrfil_equals_generic(void *arg,
                                     coucal_key_const a_,
                                     coucal_key_const b_, 
                                     const int former) {
  hash_struct *const hash = (hash_struct *) arg;
  const lien_url*const a = (const lien_url*) a_;
  const lien_url*const b = (const lien_url*) b_;
  const char *const a_adr = !former ? a->adr : a->former_adr;
  const char *const b_adr = !former ? b->adr : b->former_adr;
  const char *const a_fil = !former ? a->fil : a->former_fil;
  const char *const b_fil = !former ? b->fil : b->former_fil;

  // safety
  assertf(a_adr != NULL);
  assertf(b_adr != NULL);
  assertf(a_fil != NULL);
  assertf(b_fil != NULL);

  /* the same bytes normalize the same way */
  if (strcmp(a_fil, b_fil) == 0 && strcmp(a_adr, b_adr) == 0) {
    return 1;
  }
  if (hash_url_tls(hash, a_adr) != hash_url_tls(hash, b_adr)) {
    return 0;
  }
  if (!hash_has_rules(hash)) {
    return key_adrfil_equals_(hash, a_adr, a_fil, NULL, b_adr, b_fil, NULL);
  } else {
    char BIGSTK a_aliasbuf[HTS_URLMAXSIZE * 2], b_aliasbuf[HTS_URLMAXSIZE * 2];
    char BIGSTK ka[HTS_URLMAXSIZE], kb[HTS_URLMAXSIZE];
    const char *const a_canon =
        key_host_alias(hash, a_adr, HTS_BUF(a_aliasbuf));
    const char *const b_canon =
        key_host_alias(hash, b_adr, HTS_BUF(b_aliasbuf));
    const char *const keysa =
        hts_query_strip_keys(hash->strip_query, a_canon, a_fil, HTS_BUF(ka));
    const char *const keysb =
        hts_query_strip_keys(hash->strip_query, b_canon, b_fil, HTS_BUF(kb));

    return key_adrfil_equals_(hash, a_canon, a_fil, keysa, b_canon, b_fil,
                              keysb);
  }
}

static const char* key_adrfil_debug_print_(void *arg,
                                           coucal_key_const a_,
                                           const int former) {
  hash_struct *const hash = (hash_struct*) arg;
  const lien_url*const a = (const lien_url*) a_;
  const char *const a_adr = !former ? a->adr : a->former_adr;
  const char *const a_fil = !former ? a->fil : a->former_fil;
  snprintf(hash->normfil, sizeof(hash->normfil), "%s%s", a_adr, a_fil);
  return hash->normfil;
}

static const char* key_adrfil_debug_print(void *arg,
                                          coucal_key_const a_) {
  return key_adrfil_debug_print_(arg, a_, 0);
}

static const char* key_former_adrfil_debug_print(void *arg,
                                                 coucal_key_const a_) {
  return key_adrfil_debug_print_(arg, a_, 1);
}

static const char* value_adrfil_debug_print(void *arg,
                                            coucal_value_const value) {
  hash_struct *const hash = (hash_struct*) arg;
  snprintf(hash->normfil2, sizeof(hash->normfil2), "%d", (int) value.intg);
  return hash->normfil2;
}

/* "adr"/"fil" lien_url structure members hashing function */
static coucal_hashkeys key_adrfil_hashes(void *arg, coucal_key_const value_) {
  return key_adrfil_hashes_generic(arg, value_, 0);
}

/* "adr"/"fil" lien_url structure members comparison function */
static int key_adrfil_equals(void *arg,
                             coucal_key_const a,
                             coucal_key_const b) {
  return key_adrfil_equals_generic(arg, a, b, 0);
}

/* "former_adr"/"former_fil" lien_url structure members hashing function */
static coucal_hashkeys key_former_adrfil_hashes(void *arg, coucal_key_const value_) {
  return key_adrfil_hashes_generic(arg, value_, 1);
}

/* "former_adr"/"former_fil" lien_url structure members comparison function */
static int key_former_adrfil_equals(void *arg,
                                    coucal_key_const a,
                                    coucal_key_const b) {
  return key_adrfil_equals_generic(arg, a, b, 1);
}

static void guess_miss_free(coucal_opaque arg, coucal_value value) {
  (void) arg;
  freet(value.ptr);
}

void hash_init(httrackp *opt, hash_struct *hash, hts_boolean normalized) {
  hash->sav = coucal_new(0);
  hash->adrfil = coucal_new(0);
  hash->former_adrfil = coucal_new(0);
  hash->probes = coucal_new(0);
  /* urlhack sets all three, and each negative opts one out */
  hash->norm_host = normalized && !opt->no_www_dedup;
  hash->norm_slash = normalized && !opt->no_slash_dedup;
  hash->norm_query = normalized && !opt->no_query_dedup;
  /* a verified https file must never be filled from its plain http twin */
  hash->split_tls = opt->check_cert == HTS_TRUE;
  /* own snapshots: a front end's copy_htsopt() may realloc opt's buffers */
  hts_mutexlock(&opt->state.lock);
  hash->strip_query = StringNotEmpty(opt->strip_query)
                          ? strdupt(StringBuff(opt->strip_query))
                          : NULL;
  /* host-alias rules apply whatever urlhack says */
  hash->host_alias = StringNotEmpty(opt->host_alias)
                         ? strdupt(StringBuff(opt->host_alias))
                         : NULL;
  hts_mutexrelease(&opt->state.lock);

  hts_set_hash_handler(hash->sav, opt);
  hts_set_hash_handler(hash->adrfil, opt);
  hts_set_hash_handler(hash->former_adrfil, opt);
  hts_set_hash_handler(hash->probes, opt);

  coucal_set_name(hash->sav, "hash->sav");
  coucal_set_name(hash->adrfil, "hash->adrfil");
  coucal_set_name(hash->former_adrfil, "hash->former_adrfil");
  coucal_set_name(hash->probes, "hash->probes");
  /* keys are plain strings, which coucal copies */
  hash->savename_next = coucal_new(0);
  hash->savename_probes = 0;
  hts_set_hash_handler(hash->savename_next, opt);
  coucal_set_name(hash->savename_next, "hash->savename_next");
  hash->guess_misses = coucal_new(0);
  hts_set_hash_handler(hash->guess_misses, opt);
  coucal_value_set_value_handler(hash->guess_misses, guess_miss_free, NULL);
  coucal_set_name(hash->guess_misses, "hash->guess_misses");
  /* keys are lowercased copies, as hash->sav compares names */
  hash->guess_miss_saves = coucal_new(0);
  hts_set_hash_handler(hash->guess_miss_saves, opt);
  coucal_set_name(hash->guess_miss_saves, "hash->guess_miss_saves");
  hash->sav_folded = coucal_new(0);
  hts_set_hash_handler(hash->sav_folded, opt);
  coucal_set_name(hash->sav_folded, "hash->sav_folded");
  hash->ban_rules = coucal_new(0);
  hts_set_hash_handler(hash->ban_rules, opt);
  coucal_set_name(hash->ban_rules, "hash->ban_rules");

  /* Case-insensitive comparison ; keys are direct char* filenames */
  coucal_value_set_key_handler(hash->sav,
                                key_duphandler,
                                key_freehandler,
                                key_sav_hashes,
                                key_sav_equals,
                                hash);

  /* URL-style comparison ; keys are lien_url structure pointers casted 
     to char* */
  coucal_value_set_key_handler(hash->adrfil,
                                key_duphandler,
                                key_freehandler,
                                key_adrfil_hashes,
                                key_adrfil_equals,
                                hash);
  coucal_value_set_key_handler(hash->probes, key_duphandler, key_freehandler,
                               key_adrfil_hashes, key_adrfil_equals, hash);
  coucal_value_set_key_handler(hash->former_adrfil,
                                key_duphandler,
                                key_freehandler,
                                key_former_adrfil_hashes,
                                key_former_adrfil_equals,
                                hash);

  /* pretty-printing */
  coucal_set_print_handler(hash->sav,
                            key_sav_debug_print,
                            value_sav_debug_print,
                            NULL);
  coucal_set_print_handler(hash->adrfil,
                            key_adrfil_debug_print,
                            value_adrfil_debug_print,
                            hash);
  coucal_set_print_handler(hash->former_adrfil,
                            key_former_adrfil_debug_print,
                            value_adrfil_debug_print,
                            hash);
}

void hash_free(hash_struct *hash) {
  if (hash != NULL) {
    coucal_delete(&hash->sav);
    coucal_delete(&hash->adrfil);
    coucal_delete(&hash->former_adrfil);
    coucal_delete(&hash->probes);
    coucal_delete(&hash->savename_next);
    coucal_delete(&hash->guess_misses);
    coucal_delete(&hash->guess_miss_saves);
    coucal_delete(&hash->sav_folded);
    coucal_delete(&hash->ban_rules);
    freet(hash->strip_query);
    freet(hash->host_alias);
  }
}

/* see htshash.h */
hts_boolean hash_url_equals_in(hash_struct *hash, const char *adra,
                               const char *fila, const char *adrb,
                               const char *filb) {
  lien_url la, lb;

  memset(&la, 0, sizeof(la));
  memset(&lb, 0, sizeof(lb));
  la.adr = key_duphandler(NULL, adra);
  la.fil = key_duphandler(NULL, fila);
  lb.adr = key_duphandler(NULL, adrb);
  lb.fil = key_duphandler(NULL, filb);
  return key_adrfil_equals(hash, &la, &lb) ? HTS_TRUE : HTS_FALSE;
}

/* Test helper: do the two URLs dedupe to the same key under opt's urlhack
   flags? Exercises the live hash compare (norm_host/slash/query resolution). */
hts_boolean hash_url_equals(httrackp *opt, const char *adra, const char *fila,
                            const char *adrb, const char *filb) {
  hash_struct hash;
  hts_boolean eq;

  hash_init(opt, &hash, opt->urlhack);
  eq = hash_url_equals_in(&hash, adra, fila, adrb, filb);
  hash_free(&hash);
  return eq;
}

/* see htshash.h */
hts_boolean hash_savename_taken(const hash_struct *hash, const char *save) {
  return hash_read(hash, save, NULL, HASH_STRUCT_FILENAME) >= 0 ||
         hash_savename_held_by_miss(hash, save);
}

/* see htshash.h */
HTS_WRAPS uint64_t hash_savename_fold(uint64_t h, hts_span s) {
  savename_fold_iter it = savename_fold_of(s);
  int c;

  /* FNV-1a */
  while ((c = savename_fold_byte(&it)) >= 0) {
    h ^= (uint64_t) c;
    h *= (uint64_t) 1099511628211u;
  }
  return h;
}

/* KEY is the hex text of H. */
static void sav_folded_key(hts_buf key, uint64_t h) {
  (void) !hts_buf_printf(key, "%08lx%08lx", (unsigned long) (h >> 32),
                         (unsigned long) (h & 0xffffffffu));
}

static void sav_folded_write(hash_struct *hash, uint64_t h) {
  char key[20];

  sav_folded_key(HTS_BUF(key), h);
  coucal_write(hash->sav_folded, key, 1);
}

/* Record the folders DIRS[0..N), deepest last, until one is known: a
   recorded folder has its parents recorded. */
static void sav_folded_dirs(hash_struct *hash, const uint64_t *dirs, size_t n) {
  for (; n != 0 && !hash_savename_may_exist(hash, dirs[n - 1]); n--)
    sav_folded_write(hash, dirs[n - 1]);
}

/* Record SAVE, and each of its folders with its trailing '/'. */
static void sav_folded_add(hash_struct *hash, const char *save) {
  uint64_t dirs[32] = {0}; /* gcc warns wrongly without it */
  size_t i, n = 0;
  uint64_t h = HASH_SAVENAME_SEED;
  size_t start = 0;

  /* fold whole code points: a '/' is never inside one */
  for (i = 0; save[i] != '\0'; i++) {
    if (save[i] != '/')
      continue;
    h = hash_savename_fold(h, hts_span_at(save + start, i + 1 - start));
    start = i + 1;
    if (n == sizeof(dirs) / sizeof(dirs[0])) {
      sav_folded_dirs(hash, dirs, n);
      n = 0;
    }
    dirs[n++] = h;
  }
  sav_folded_dirs(hash, dirs, n);
  sav_folded_write(hash, hash_savename_fold(h, hts_span_of(save + start)));
}

/* see htshash.h */
hts_boolean hash_savename_may_exist(const hash_struct *hash, uint64_t h) {
  char key[20];

  sav_folded_key(HTS_BUF(key), h);
  return coucal_exists(hash->sav_folded, key) != 0;
}

/* see htshash.h */
hts_boolean hash_savename_is_folder(const hash_struct *hash, const char *save) {
  const uint64_t h = hash_savename_fold(HASH_SAVENAME_SEED, hts_span_of(save));

  return hash_savename_may_exist(hash, hash_savename_fold(h, hts_span_of("/")));
}

/* see htshash.h */
hts_boolean hash_savename_held_by_miss(const hash_struct *hash,
                                       const char *save) {
  char BIGSTK key[HTS_URLMAXSIZE * 3];

  savename_key(HTS_BUF(key), save);
  return coucal_exists(hash->guess_miss_saves, key) != 0;
}

hts_boolean hts_savename_claimed(const httrackp *opt, const char *save) {
  return opt->hash != NULL &&
         hash_read(opt->hash, save, NULL, HASH_STRUCT_FILENAME) >= 0;
}

// Returns the position, or -1 if not found
int hash_read(const hash_struct * hash, const char *nom1, const char *nom2,
              hash_struct_type type) {
  intptr_t intvalue;
  lien_url lien;

  /* read */
  switch(type) {
  case HASH_STRUCT_FILENAME:
    if (coucal_read(hash->sav, nom1, &intvalue)) {
      return (int) intvalue;
    } else {
      return -1;
    }
    break;
  case HASH_STRUCT_ADR_PATH:
  case HASH_STRUCT_PROBE:
    memset(&lien, 0, sizeof(lien));
    lien.adr = key_duphandler(NULL, nom1);
    lien.fil = key_duphandler(NULL, nom2);
    if (coucal_read(type == HASH_STRUCT_PROBE ? hash->probes : hash->adrfil,
                    (char *) &lien, &intvalue)) {
      return (int) intvalue;
    } else {
      return -1;
    }
    break;
  case HASH_STRUCT_ORIGINAL_ADR_PATH:
    memset(&lien, 0, sizeof(lien));
    lien.former_adr = key_duphandler(NULL, nom1);
    lien.former_fil = key_duphandler(NULL, nom2);
    if (coucal_read(hash->former_adrfil, (char*) &lien, &intvalue)) {
      return (int) intvalue;
    } else {
      return -1;
    }
    break;
  default:
    assertf(! "unexpected case");
    return -1;
    break;
  }
}

/* KEY is KIND followed by NAME folded, as the save-name table compares
   names. */
static void savename_next_key(hts_buf key, char kind, const char *name) {
  const hts_buf plain = hts_buf_at(key.p + 1, HTS_URLMAXSIZE * 2 + 1);

  plain.p[0] = '\0'; /* a save name past any real one aborts, not clips */
  hts_buf_cat(plain, name);
  key.p[0] = (char) hts_tolower((unsigned char) kind);
  savename_key(hts_buf_skip(key, 1), name);
}

/* see htshash.h */
int hash_savename_next(hash_struct *hash, char kind, const char *name) {
  char BIGSTK key[HTS_URLMAXSIZE * 3 + 1];
  intptr_t value;

  savename_next_key(HTS_BUF(key), kind, name);
  return coucal_read(hash->savename_next, key, &value) ? (int) value : 0;
}

/* see htshash.h */
void hash_savename_next_set(hash_struct *hash, char kind, const char *name,
                            int n) {
  char BIGSTK key[HTS_URLMAXSIZE * 3 + 1];

  savename_next_key(HTS_BUF(key), kind, name);
  coucal_write(hash->savename_next, key, (intptr_t) n);
}

/* see htshash.h */
const hts_guess_miss *hash_guess_miss(hash_struct *hash, const char *adr,
                                      const char *fil) {
  char BIGSTK key[HTS_URLMAXSIZE * 4];
  void *miss = NULL;

  if (!coucal_read_pvoid(hash->guess_misses,
                         url_key_folded(hash, adr, fil, HTS_BUF(key)), &miss))
    return NULL;
  return (const hts_guess_miss *) miss;
}

static void guess_miss_write(hash_struct *hash, const lien_adrfil *url,
                             const hts_guess_miss *miss) {
  char BIGSTK key[HTS_URLMAXSIZE * 4];
  hts_guess_miss *const copy = malloct(sizeof(*copy));

  assertf(copy != NULL);
  *copy = *miss;
  coucal_write_pvoid(hash->guess_misses,
                     url_key_folded(hash, url->adr, url->fil, HTS_BUF(key)),
                     copy);
}

/* see htshash.h */
void hash_guess_miss_add(hash_struct *hash, const hts_guess_miss *miss) {
  char BIGSTK key[HTS_URLMAXSIZE * 3];

  savename_key(HTS_BUF(key), miss->afs.save);
  coucal_write(hash->guess_miss_saves, key, 1);
  sav_folded_add(hash, miss->afs.save);
  guess_miss_write(hash, &miss->guess, miss);
  // a redirect target is a second key
  if (strcmp(miss->guess.adr, miss->afs.af.adr) != 0 ||
      strcmp(miss->guess.fil, miss->afs.af.fil) != 0)
    guess_miss_write(hash, &miss->afs.af, miss);
}

void hash_write_probe(hash_struct *hash, size_t lpos) {
  coucal_write(hash->probes, (*hash->liens)[lpos], lpos);
}

// record link lpos in this hash's tables
void hash_write(hash_struct *hash, size_t lpos) {
  /* first entry: destination filename (lowercased) */
  coucal_write(hash->sav, (*hash->liens)[lpos]->sav, lpos);
  sav_folded_add(hash, (*hash->liens)[lpos]->sav);

  /* second entry: URL address and path */
  coucal_write(hash->adrfil, (*hash->liens)[lpos], lpos);

  /* third entry: URL address and path before redirect */
  if ((*hash->liens)[lpos]->former_adr) {        // former_adr existe?
    coucal_write(hash->former_adrfil, (*hash->liens)[lpos], lpos);
  }
}
