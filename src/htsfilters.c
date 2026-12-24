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
/*       filters ("regexp")                                     */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

// *.gif                  match all gif files 
// *[file]/*[file].exe    match all exe files with one folder structure
// *[A-Z,a-z,0-9,/,?]     match letters, nums, / and ?
// *[A-Z,a-z,0-9,/,?]

// *.gif*[>10,<100]       match all gif >10KB and <100KB; a size clause ends
//                        the rule, so what follows ']' is not matched
// *[file,>10,<100].gif   FORBIDDEN: you must not mix size test and pattern test

#include "htsfilters.h"

/* specific definitions */
#include "htsbase.h"
#include "htslib.h"
#include <stdint.h>
/* END specific definitions */

// à partir d'un tableau de {"+*.toto","-*.zip","+*.tata"} définit si nom est autorisé
// optionnel: taille à contrôller (ou numéro, etc) en pointeur
//            (en de détection de *size, la taille limite est écrite par dessus *size)
// exemple: +-*.gif*[<5] == supprimer GIF si <5KB
LLint fa_size_bound_max(char *const *filters, int nfil) {
  LLint max = -1;
  int i;

  for (i = 0; i < nfil; i++) {
    const char *p;

    for (p = filters[i]; *p != '\0'; p++) {
      LLint n = 0;

      if ((*p != '<' && *p != '>') || !hts_isdigit((unsigned char) p[1]))
        continue;
      // capped as strjoker_rec() caps it
      for (; hts_isdigit((unsigned char) p[1]); p++)
        if (n < 1000000000)
          n = n * 10 + (p[1] - '0');
      max = hts_max_i64(max, n);
    }
  }
  return max;
}

int fa_strjoker(hts_joker_kind type, char **filters, int nfil, const char *nom,
                LLint *size, int *size_flag, int *depth) {
  int verdict = 0;              // on sait pas
  int i;
  LLint sizelimit = 0;

  if (size)
    sizelimit = *size;
  for(i = 0; i < nfil; i++) {
    LLint sz;
    int filteroffs = 1;

    if (strncmp(filters[i] + filteroffs, "mime:", 5) == 0) {
      if (type == HTS_JOKER_URL)
        continue;
      filteroffs += 5;          // +mime:text/html
    } else {
      if (type != HTS_JOKER_URL)
        continue;
    }
    if (size)
      sz = *size;
    /* size unknown (scan time): no size pointer => size tests stay neutral */
    if (strjoker(nom, filters[i] + filteroffs, size ? &sz : NULL, size_flag)) {
      if (size)
        if (sz != *size)
          sizelimit = sz;
      if (filters[i][0] == '+')
        verdict = 1;            // autorisé
      else
        verdict = -1;           // interdit
      if (depth)
        *depth = i;
    }
  }
  if (size)
    *size = sizelimit;
  return verdict;
}

int fa_strjoker_dual(hts_joker_kind type, char **filters, int nfil,
                     const char *nom1, const char *nom2, LLint *size,
                     int *size_flag, int *depth) {
  int depth1 = 0, depth2 = 0;
  int flag1 = 0, flag2 = 0;
  LLint sz1 = 0, sz2 = 0;
  int jok1, jok2, use1;

  if (size) {
    sz1 = *size;
    sz2 = *size;
  }
  jok1 = fa_strjoker(type, filters, nfil, nom1, size ? &sz1 : NULL,
                     size_flag ? &flag1 : NULL, &depth1);
  jok2 = fa_strjoker(type, filters, nfil, nom2, size ? &sz2 : NULL,
                     size_flag ? &flag2 : NULL, &depth2);
  use1 = jok2 == 0 || (jok1 != 0 && depth1 >= depth2);
  if (size)
    *size = use1 ? sz1 : sz2;
  if (size_flag)
    *size_flag = use1 ? flag1 : flag2;
  if (depth)
    *depth = use1 ? depth1 : depth2;
  return use1 ? jok1 : jok2;
}

/* STRJOKER_MAXLEN alone still allows ~2000 frames, ~900KB of stack, which
   overflows the 1MB a Windows thread gets (#574). */
#define STRJOKER_MAXDEPTH 256u
/* A scanned byte costs one step and a call costs STRJOKER_CALLCOST. */
#define STRJOKER_MAXSTEPS 24000000u
#define STRJOKER_CALLCOST 16u

/* Failure memo for the recursive matcher: one bit per (chaine, joker) offset
   pair keeps star-heavy patterns polynomial instead of exponential (#501). */
typedef struct strjoker_memo {
  const char *chaine0, *joker0; /* offsets are relative to these bases */
  size_t len0; /* strlen(chaine0). chaine is always a suffix of it. */
  size_t stride;                /* strlen(joker0) + 1 */
  unsigned char *failed;        /* failed-pair bitmap; NULL: no memo */
  size_t *nsteps; /* shared work counter; NULL: unbounded (oracle) */
  size_t maxdepth; /* deepest recursion reached */
  hts_boolean cut; /* a branch hit the depth cap: its failures are not final */
} strjoker_memo;

static const char *strjoker_impl(strjoker_memo *memo, const char *chaine,
                                 const char *joker, LLint *size, int *size_flag,
                                 size_t depth);

/* One call reads its whole class, so counting calls alone bounds no real work
   (OSS-Fuzz 5279208050589696). */
static void strjoker_charge(strjoker_memo *memo, size_t n) {
  if (memo->nsteps != NULL)
    *memo->nsteps += n;
}

/* A pair that failed once fails forever (*size is only written on the success
   path), so record NULL results and cut the re-exploration. */
static const char *strjoker_rec(strjoker_memo *memo, const char *chaine,
                                const char *joker, LLint *size, int *size_flag,
                                size_t depth) {
  size_t bit = 0;
  const char *adr;

  if (depth > memo->maxdepth)
    memo->maxdepth = depth;
  /* Charge the budget before the depth cap, because cut disables the memo and
     uncounted deep calls would explode the search (OSS-Fuzz 535114376). */
  if (memo->nsteps != NULL &&
      (*memo->nsteps += STRJOKER_CALLCOST) > STRJOKER_MAXSTEPS)
    return NULL; /* work budget spent: fail the match safely */
  if (depth >= STRJOKER_MAXDEPTH) {
    memo->cut = HTS_TRUE;
    return NULL; /* nesting beyond any real filter: fail the branch safely */
  }
  if (memo->failed) {
    bit = (size_t) (chaine - memo->chaine0) * memo->stride +
          (size_t) (joker - memo->joker0);
    if (memo->failed[bit >> 3] & (unsigned char) (1u << (bit & 7)))
      return NULL;
  }
  adr = strjoker_impl(memo, chaine, joker, size, size_flag, depth + 1);
  /* a cut branch may fail here yet match when reached at a shallower depth */
  if (adr == NULL && memo->failed && !memo->cut)
    memo->failed[bit >> 3] |= (unsigned char) (1u << (bit & 7));
  return adr;
}

/* The star at joker failed from chaine after eating n characters. A start of
   the same star at any of them tries a subset of the offsets that just failed,
   so mark those starts failed too, or a two-star rule goes quadratic. */
static void strjoker_fail_walked(strjoker_memo *memo, const char *chaine,
                                 const char *joker, size_t n) {
  size_t bit;

  if (memo->failed == NULL || memo->cut)
    return; /* same rule as strjoker_rec(): a cut failure is not final */
  strjoker_charge(memo, n);
  bit = (size_t) (chaine - memo->chaine0) * memo->stride +
        (size_t) (joker - memo->joker0);
  for (; n != 0; n--) {
    bit += memo->stride;
    memo->failed[bit >> 3] |= (unsigned char) (1u << (bit & 7));
  }
}

/* Match chaine against joker with a shared work budget *nsteps (a strjokerfind
   sweep passes one counter, bounding the whole scan). */
static const char *strjoker_bounded(const char *chaine, const char *joker,
                                    LLint *size, int *size_flag, size_t *nsteps,
                                    size_t *maxdepth) {
  strjoker_memo memo = {chaine, joker,    chaine != NULL ? strlen(chaine) : 0,
                        0,      NULL,     nsteps,
                        0,      HTS_FALSE};
  unsigned char stackbits[2048];
  hts_boolean onheap = HTS_FALSE;
  const char *adr;

  if (maxdepth != NULL)
    *maxdepth = 0;
  if (chaine != NULL && joker != NULL) {
    const size_t l1 = strlen(chaine), l2 = strlen(joker);

    if (l1 > STRJOKER_MAXLEN || l2 > STRJOKER_MAXLEN)
      return NULL; /* beyond any real filter/URL: bound depth+work */
    memo.stride = l2 + 1;
    if (l1 + 1 <= (SIZE_MAX - 7) / memo.stride) { // overflow-safe bitmap size
      const size_t bytes = ((l1 + 1) * memo.stride + 7) / 8;

      if (bytes <= sizeof(stackbits)) {
        memset(stackbits, 0, bytes);
        memo.failed = stackbits;
      } else {
        memo.failed = (unsigned char *) calloct(bytes, 1);
        onheap = memo.failed != NULL ? HTS_TRUE : HTS_FALSE;
      }
    }
  }
  adr = strjoker_rec(&memo, chaine, joker, size, size_flag, 0);
  if (onheap)
    freet(memo.failed);
  if (maxdepth != NULL)
    *maxdepth = memo.maxdepth;
  return adr;
}

// wildcard comparator: match chaine against joker (pattern), case-insensitive
// returns the address of the first matched letter past any leading joker
// (ie. *[..]toto.. returns the address of toto within chaine), NULL on mismatch
HTS_INLINE const char *strjoker(const char *chaine, const char *joker,
                                LLint *size, int *size_flag) {
  size_t nsteps = 0;

  return strjoker_bounded(chaine, joker, size, size_flag, &nsteps, NULL);
}

/* Test-only oracle: the same matcher without the failure memo. */
const char *strjoker_nomemo(const char *chaine, const char *joker, LLint *size,
                            int *size_flag) {
  strjoker_memo memo = {chaine, joker,    chaine != NULL ? strlen(chaine) : 0,
                        0,      NULL,     NULL,
                        0,      HTS_FALSE};

  return strjoker_rec(&memo, chaine, joker, size, size_flag, 0);
}

/* Test-only: strjoker() reporting the work and depth spent and their caps, so a
   self-test can prove both bound a hostile pattern. */
const char *strjoker_bounds(const char *chaine, const char *joker,
                            size_t *nsteps_out, size_t *maxsteps_out,
                            size_t *depth_out, size_t *maxdepth_out) {
  size_t nsteps = 0, depth = 0;
  const char *r = strjoker_bounded(chaine, joker, NULL, NULL, &nsteps, &depth);

  if (nsteps_out != NULL)
    *nsteps_out = nsteps;
  if (maxsteps_out != NULL)
    *maxsteps_out = STRJOKER_MAXSTEPS;
  if (depth_out != NULL)
    *depth_out = depth;
  if (maxdepth_out != NULL)
    *maxdepth_out = STRJOKER_MAXDEPTH;
  return r;
}

/* Index of the class terminator `right` in a "*[...]" joker, scanned past the
   two-character prefix; the index of the NUL if the class is unterminated. */
static int joker_class_end(const char *joker, char right) {
  const int len = (int) strlen(joker);
  int i = 2;

  while (i < len && joker[i] != right)
    i++;
  return i;
}

static const char *strjoker_impl(strjoker_memo *memo, const char *chaine,
                                 const char *joker, LLint *size, int *size_flag,
                                 size_t depth) {
  if (strnotempty(joker) == 0) {        // fin de chaine joker
    if (strnotempty(chaine) == 0)       // fin aussi pour la chaine: ok
      return chaine;
    else if (chaine[0] == '?')
      return chaine;            // --?-- pour les index.html?Choix=2
    else
      return NULL;              // non trouvé
  }
  // on va progresser en suivant les 'mots' contenus dans le joker
  // un mot peut être un * ou bien toute autre séquence de lettres

  if (strcmp(joker, "*") == 0) {        // ok, rien après
    return chaine;
  }
  // 1er cas: jokers * ou jokers multiples *[..]
  if (joker[0] == '*') {        // comparer joker+reste (*toto/..)
    int jmp;                    // nombre de caractères pour le prochain mot dans joker
    int cut = 0;                // interdire tout caractère superflu
    char pass[256];
    char LEFT = '[', RIGHT = ']';
    int unique = 0;

    switch (joker[1]) {
    case '[':
      LEFT = '[';
      RIGHT = ']';
      unique = 0;
      break;
    case '(':
      LEFT = '(';
      RIGHT = ')';
      unique = 1;
      break;
    }

    if ((joker[1] == LEFT) && (joker[2] != LEFT)) {     // multijoker (tm)
      int i;

      for(i = 0; i < 256; i++)
        pass[i] = 0;
      strjoker_charge(memo, sizeof(pass));

      // noms réservés
      if (hts_starts_with_ci(joker + 2, "file") ||
          hts_starts_with_ci(joker + 2, "name")) {
        for(i = 0; i < 256; i++)
          pass[i] = 1;
        pass[(int) '?'] = 0;
        //pass[(int) ';'] = 0;
        pass[(int) '/'] = 0;
        i = joker_class_end(joker, RIGHT);
        strjoker_charge(memo, sizeof(pass) + (size_t) i);
      } else if (hts_starts_with_ci(joker + 2, "path")) {
        for(i = 0; i < 256; i++)
          pass[i] = 1;
        pass[(int) '?'] = 0;
        //pass[(int) ';'] = 0;
        i = joker_class_end(joker, RIGHT);
        strjoker_charge(memo, sizeof(pass) + (size_t) i);
      } else if (hts_starts_with_ci(joker + 2, "param")) {
        if (chaine[0] == '?') { // il y a un paramètre juste là
          for(i = 0; i < 256; i++)
            pass[i] = 1;
        }                       // sinon synonyme de 'rien'
        i = joker_class_end(joker, RIGHT);
        strjoker_charge(memo, sizeof(pass) + (size_t) i);
      } else {
        // décode les directives comme *[A-Z,âêîôû,0-9]
        i = 2;
        if (joker[i] == RIGHT) {        // *[] signifie "plus rien après"
          cut = 1;              // caractère supplémentaire interdit
        } else {
          int len = (int) strlen(joker);

          strjoker_charge(memo, (size_t) len);
          int nbounds = 0;  // size bounds read so far, all satisfied
          LLint slimit = 0; // last of them, reported back as the limit

          while (i < len && joker[i] != RIGHT) {
            // '\' escapes the next char as a literal member, e.g. *[\[\]]
            if (joker[i] == '\\' && joker[i + 1] != '\0') {
              i++;
              pass[(int) (unsigned char) joker[i]] = 1;
              i++;
            } else if ((joker[i] == '<') ||
                       (joker[i] == '>')) { // *[<10], *[>1<80]
              const char op = joker[i];
              LLint lsize = 0;
              int ndigits = 0;

              // hand-rolled, not sscanf("%d"): a rule off -%S may carry more
              // digits than an int holds, which is undefined there
              i++;
              while (hts_isdigit((unsigned char) joker[i])) {
                if (lsize < 1000000000)
                  lsize = lsize * 10 + (joker[i] - '0');
                i++;
                ndigits++;
              }
              if (ndigits != 0) {
                if (size == NULL || *size < 0)
                  return NULL; // size unknown: no test possible
                if (size_flag)
                  *size_flag = 1; // a size test played
                if (op == '<' ? (*size >= lsize) : (*size <= lsize))
                  return NULL; // out of bounds
                nbounds++;
                slimit = lsize;
              }
            } else if (joker[i + 1] == '-' && joker[i + 2] != '\0') {
              // range *[A-Z]; the '\0' guard rejects a truncated *[a- (else
              // i+=3 overshoots the NUL)
              if ((int) (unsigned char) joker[i + 2] >
                  (int) (unsigned char) joker[i]) {
                int j;

                for(j = (int) (unsigned char) joker[i];
                    j <= (int) (unsigned char) joker[i + 2]; j++)
                  pass[j] = 1;
                strjoker_charge(memo,
                                (size_t) (j - (int) (unsigned char) joker[i]));
              }
              i += 3;
            } else { // 1 car, ex: *[ ]
              pass[(int) (unsigned char) joker[i]] = 1;
              i++;
            }
            if ((joker[i] == ',') || (joker[i] == ';'))
              i++;
          }
          // all bounds held, so match here and skip what follows ']'
          if (nbounds != 0 && size != NULL) {
            *size = slimit;
            return chaine;
          }
        }
      }
      // à sauter dans joker
      jmp = i;
      if (joker[i])
        jmp++;

      //
    } else {                    // tout autoriser
      //
      int i;

      for(i = 0; i < 256; i++)
        pass[i] = 1;            // tout autoriser
      strjoker_charge(memo, sizeof(pass));
      jmp = 1;
    }

    {
      int i, max, walked = 0;
      const char *adr;

      // la chaine doit se terminer exactement
      if (cut) {
        if (strnotempty(chaine))
          return NULL;          // perdu
        else
          return chaine;        // ok
      }
      // comparaison en boucle, c'est ca qui consomme huhu..
      // le tableau pass[256] indique les caractères ASCII autorisés

      // tester sans le joker (pas ()+ mais ()*)
      if (!unique) {
        if ((adr = strjoker_rec(memo, chaine, joker + jmp, size, size_flag,
                                depth))) {
          return adr;
        }
      }
      // tester
      i = 0;
      if (!unique)
        max = (int) (memo->len0 - (size_t) (chaine - memo->chaine0));
      else                      /* *(a) only match a (not aaaaa) */
        max = strnotempty(chaine) ? 1 : 0; /* empty chaine: no char to eat */
      while(i < (int) max) {
        if (pass[(int) (unsigned char) chaine[i]]) {    // caractère autorisé
          if ((adr = strjoker_rec(memo, chaine + i + 1, joker + jmp, size,
                                  size_flag, depth))) {
            return adr;
          }
          i++;
          walked = i;
        } else
          i = max + 2;          // sortir
      }

      // tester chaîne vide
      if (i != max + 2)         // avant c'est ok
        if ((adr = strjoker_rec(memo, chaine + max, joker + jmp, size,
                                size_flag, depth)))
          return adr;

      // *(..) eats one character only, so a later start is still untried
      if (!unique)
        strjoker_fail_walked(memo, chaine, joker, (size_t) walked);
      return NULL;              // perdu
    }

  } else {                      // comparer mot+reste (toto*..)
    if (strnotempty(chaine)) {
      int jmp = 0, ok = 1;

      // comparer début de joker et début de chaine
      while((joker[jmp] != '*') && (joker[jmp]) && (ok)) {
        // CI : remplacer streql par une comparaison !=
        if (!streql(chaine[jmp], joker[jmp])) {
          ok = 0;               // quitter
        }
        jmp++;
      }
      strjoker_charge(memo, (size_t) jmp);

      // comparaison ok?
      if (ok) {
        // continuer la comparaison.
        if (strjoker_rec(memo, chaine + jmp, joker + jmp, size, size_flag,
                         depth))
          return chaine;        // retourner 1e lettre
      }

    }                           // strlen(a)
    return NULL;
  }                             // * ou mot

  return NULL;
}

// recherche multiple
// exemple: find dans un texte de strcpybuff(*[A-Z,a-z],"*[0-9]"); va rechercher la première occurence
// d'un strcpy sur une variable ayant un nom en lettres et copiant une chaine de chiffres
// ATTENTION!! Eviter les jokers en début, où gare au temps machine!
const char *strjokerfind(const char *chaine, const char *joker) {
  size_t nsteps = 0; /* one budget for the whole scan */
  const char *adr;

  if (chaine == NULL || strlen(chaine) > STRJOKER_MAXLEN)
    return NULL;
  while(*chaine) {
    if ((adr = strjoker_bounded(chaine, joker, NULL, NULL, &nsteps,
                                NULL))) { // ok trouvé
      return adr;
    }
    if (nsteps > STRJOKER_MAXSTEPS) // scan budget spent: no match
      return NULL;
    chaine++;
  }
  return NULL;
}
