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
/*       various tools (filename analyzing ..)                  */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/* String */
#include <limits.h>
#include "htscore.h"
#include "htstools.h"
#include "htsio.h"
#include "htsstrings.h"
#include "htsescape.h"
#include "htscharset.h"
#include "htslines.h"
#include "htsshared.h"
#ifdef _WIN32
#include "htswin32.h"
#include <io.h> /* _isatty */
#else
#include <dirent.h>
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#include <sys/stat.h>
#endif

// Portable directory find functions
#ifndef HTS_DEF_FWSTRUCT_find_handle_struct
#define HTS_DEF_FWSTRUCT_find_handle_struct
typedef struct find_handle_struct find_handle_struct;
#endif
#ifdef _WIN32
struct find_handle_struct {
  WIN32_FIND_DATAA hdata;
  HANDLE handle;
};
#else
struct find_handle_struct {
  DIR *hdir;
  struct dirent *dirp;
  STRUCT_STAT filestat;
  char path[2048];
};
#endif

/* Tools */

// Resolve a link against its page into adr and fil. Returns 0, or a
// negative HTS_URL_* error.
static int ident_url_resolve(const char *lien, const char *origin_adr,
                             const char *origin_fil, lien_adrfil *const adrfil,
                             const hts_boolean start_url) {
  int ok = 0;
  int scheme = 0;
  hts_boolean scheme_kept = HTS_TRUE;

  assertf(adrfil != NULL);

  adrfil->adr[0] = '\0';
  adrfil->fil[0] = '\0';                //effacer buffers

  // lien non vide!
  if (strnotempty(lien) == 0)
    return -1;                  // erreur!

  // Scheme?
  {
    const char *a = lien;

    while (hts_isalpha((unsigned char) *a))
      a++;
    if (*a == ':')
      scheme = 1;
  }

#if !HTS_USEOPENSSL
  // Drop every https link: the relative arm below strips "https:" and refetches
  // it from the origin host in the clear.
  if (hts_starts_with_ci(lien, "https:"))
    return HTS_URL_UNSUPPORTED;
#endif

  // filtrer les parazites (mailto & cie)
  // scheme+authority (//)
  if ((hts_starts_with_ci(lien, "http://"))    // scheme+//
      || (hts_starts_with_ci(lien, "file://")) // scheme+//
  ) {
    if (ident_url_absolute(lien, adrfil) == -1) {
      ok = -1;                  // erreur URL
    }
  } else if (strncmp(lien, "//", 2) == 0) {
    // a "//" link keeps an https page's scheme, and is http otherwise
#if HTS_USEOPENSSL
    char BIGSTK abs[HTS_URLMAXSIZE * 2];
#endif

    // an empty host stays an error, as on an http page
    if (origin_adr != NULL && hts_starts_with_ci(origin_adr, "https:") &&
        strchr("/?#", lien[2]) == NULL) {
#if HTS_USEOPENSSL
      if (!hts_buf_try_cpy(HTS_BUF(abs), "https:") ||
          !hts_buf_try_cat(HTS_BUF(abs), lien))
        return HTS_URL_TOO_LONG;
      lien = abs;
#else
      return HTS_URL_UNSUPPORTED;
#endif
    }
    if (ident_url_absolute(lien, adrfil) == -1)
      ok = -1;
  } else if (hts_starts_with_ci(lien, "ftp://")) {
    // Note: ftp:foobar.gif is not valid
    if (ident_url_absolute(lien, adrfil) == -1) {
      ok = -1; // erreur URL
    }
  } else if (hts_starts_with_ci(lien, "https://")) {
    if (ident_url_absolute(lien, adrfil) == -1) {
      ok = -1;                // erreur URL
    }
  } else if ((scheme) && ((!hts_starts_with_ci(lien, "http:")) &&
                          (!hts_starts_with_ci(lien, "https:")) &&
                          (!hts_starts_with_ci(lien, "ftp:")))) {
    ok = -1;                    // unknown scheme
  } else {                      // c'est un lien relatif
    // On forme l'URL complète à partie de l'url actuelle
    // et du chemin actuel si besoin est.

    // sanity check
    if (origin_adr == NULL || origin_fil == NULL 
      || *origin_adr == '\0' || *origin_fil == '\0') {
      return -1;
    }

    // copier adresse
    if (((int) strlen(origin_adr) < HTS_URLMAXSIZE)
        && ((int) strlen(origin_fil) < HTS_URLMAXSIZE)
        && ((int) strlen(lien) < HTS_URLMAXSIZE)) {

      // an https login never goes out in clear, so leaving https drops it
      const char *const cleartext_host =
          adr_scheme_is(origin_adr, "https")
              ? jump_identification_const(origin_adr)
              : adr_jump_protocol(origin_adr);

      /* patch scheme if necessary */
      if (hts_skip_prefix_ci(&lien, "http:")) {
        strcpybuff(adrfil->adr, cleartext_host); // same host, over http
        scheme_kept = !adr_scheme_is(origin_adr, "ftp");
      } else if (hts_skip_prefix_ci(&lien, "https:")) {
        strcpybuff(adrfil->adr, "https://"); // same host, forced to https
        strcatbuff(adrfil->adr, adr_jump_protocol(origin_adr));
        scheme_kept = adr_scheme_is(origin_adr, "https");
      } else if (hts_skip_prefix_ci(&lien, "ftp:")) {
        strcpybuff(adrfil->adr, "ftp://"); // same host, forced to ftp
        strcatbuff(adrfil->adr, cleartext_host);
        scheme_kept = adr_scheme_is(origin_adr, "ftp");
      } else {
        strcpybuff(adrfil->adr, origin_adr);    // même adresse ; et même éventuel protocole
      }

      if (*lien != '/') {       // sinon c'est un lien absolu
        if (*lien == '\0') {
          strcpybuff(adrfil->fil, origin_fil);
        } else if (*lien == '?') {      // example: a href="?page=2"
          char *a;

          strcpybuff(adrfil->fil, origin_fil);
          a = strchr(adrfil->fil, '?');
          if (a)
            *a = '\0';
          /* Every other arm keeps fil under HTS_URLMAXSIZE, and callers size
             their buffers from that. */
          if (!hts_buf_try_cat(HTS_BUF_N(adrfil->fil, HTS_URLMAXSIZE), lien))
            ok = HTS_URL_TOO_LONG;
        } else {
          const char *a = strchr(origin_fil, '?');

          if (a == NULL)
            a = origin_fil + strlen(origin_fil);
          while((*a != '/') && (a > origin_fil))
            a--;
          if (*a == '/') {      // ok on a un '/'
            if ((((int) (a - origin_fil)) + 1 + strlen(lien)) < HTS_URLMAXSIZE) {
              // copy the directory, which fits as checked above
              (void) !hts_buf_put_span(
                  HTS_BUF(adrfil->fil),
                  hts_span_at(origin_fil, a - origin_fil + 1));

              // append the relative path
              if (hts_buf_try_cat(HTS_BUF_N(adrfil->fil, HTS_URLMAXSIZE),
                                  lien + ((*lien == '/') ? 1 : 0))) {
                // resolve the ../ segments
                fil_simplifie(adrfil->fil);
              } else
                ok = -1; // the length check above makes this unreachable
            } else {
              ok = HTS_URL_TOO_LONG;
            }
          } else {              // erreur
            ok = -1;            // erreur URL
          }
        }
      } else {                  // chemin absolu
        // copier chemin directement
        strcatbuff(adrfil->fil, lien);
        fil_simplifie(adrfil->fil);
      }                         // *lien!='/'

      /* the page's login stays on its scheme, and for http(s) in its folder
         and below; an FTP login covers the whole server */
      if (link_has_authorization(adrfil->adr) &&
          !(scheme_kept && adr_scheme_is(adrfil->adr, "ftp"))) {
        char BIGSTK scoped[HTS_URLMAXSIZE * 2];

        if (scheme_kept ? adr_login_for_path(HTS_BUF(scoped), adrfil->adr,
                                             origin_fil, adrfil->fil)
                        : adr_drop_login(HTS_BUF(scoped), adrfil->adr))
          strcpybuff(adrfil->adr, scoped);
        else
          ok = HTS_URL_TOO_LONG;
      }
    } else
      ok = HTS_URL_TOO_LONG;

  } // test news: etc.

  // host names are case-insensitive
  hts_lowcase(jump_identification(adrfil->adr));

  // IDNA / RFC 3492 (Punycode) handling for HTTP(s)
  if (!link_has_authority(adrfil->adr) ||
      hts_starts_with_ci(adrfil->adr, "https:")) {
    char *const a = jump_identification(adrfil->adr);
    const size_t room = sizeof(adrfil->adr) - (size_t) (a - adrfil->adr);

    // a host with no ASCII form, or too long once converted, is kept raw
    (void) !hts_host_to_ascii(
        hts_buf_at(a, room < HTS_URLMAXSIZE ? room : HTS_URLMAXSIZE),
        hts_span_of(a));
  }

  // only a local page or a start URL may lead to a local file
  if (ok == 0 && hts_streq_ci(adrfil->adr, "file://") && !start_url &&
      (origin_adr == NULL || !hts_streq_ci(origin_adr, "file://"))) {
    adrfil->adr[0] = adrfil->fil[0] = '\0';
    ok = -1;
  }

  return ok;
}

void url_drop_fragment(char *const url) {
  char *const frag = strchr(url, '#');
  if (frag != NULL)
    *frag = '\0';
}

int ident_url_relatif(const char *lien, const char *origin_adr,
                      const char *origin_fil, lien_adrfil *const adrfil) {
  return ident_url_resolve(lien, origin_adr, origin_fil, adrfil, HTS_FALSE);
}

int ident_url_relatif_start(const char *lien, const char *origin_adr,
                            const char *origin_fil, lien_adrfil *const adrfil) {
  return ident_url_resolve(lien, origin_adr, origin_fil, adrfil, HTS_TRUE);
}

/* Bounded substring search: bodies and archive records carry NUL bytes, so
   strstr() would stop at the first one. */
const char *hts_memstr(hts_span hay, hts_span needle) {
  size_t i;

  if (needle.len == 0 || hay.len < needle.len)
    return NULL;
  for (i = 0; i + needle.len <= hay.len; i++) {
    if (hay.p[i] == needle.p[0] && memcmp(hay.p + i, needle.p, needle.len) == 0)
      return hay.p + i;
  }
  return NULL;
}

/* Both paths are already absolute (ident_url_relatif ran first). */
static int relative_link(hts_buf s, const char *link, const char *curr_fil,
                         const hts_boolean fold_case) {
  char BIGSTK _curr[HTS_URLMAXSIZE * 2];
  char BIGSTK newcurr_fil[HTS_URLMAXSIZE * 2], newlink[HTS_URLMAXSIZE * 2];
  char *curr;

  char *a;
  int slash = 0;

  //
  newcurr_fil[0] = '\0';
  newlink[0] = '\0';
  //

  // patch: éliminer les ? (paramètres) sinon bug
  {
    const char *a;

    if ((a = strchr(curr_fil, '?'))) {
      strncatbuff(newcurr_fil, curr_fil, (int) (a - curr_fil));
      curr_fil = newcurr_fil;
    }
    if ((a = strchr(link, '?'))) {
      strncatbuff(newlink, link, (int) (a - link));
      link = newlink;
    }
  }

  // copy only the current path
  curr = _curr;
  strlcpybuff(curr, curr_fil, sizeof(_curr));
  if ((a = strchr(curr, '?')) == NULL) { // cut at the ? (query parameters)
    a = hts_lastcharptr(curr);
  }
  while((*a != '/') && (a > curr))
    a--;                        // chercher dernier / du chemin courant
  if (*a == '/')
    *(a + 1) = '\0';            // couper dernier /

  // "effacer" s
  s.p[0] = '\0';

  // sauter ce qui est commun aux 2 chemins
  {
    const char *l;

    if (*link == '/')
      link++;                   // sauter slash
    if (*curr == '/')
      curr++;
    l = link;
    // skip the shared prefix
    while ((fold_case ? streql(*link, *curr) : *link == *curr) && *link != 0) {
      link++;
      curr++;
    }
    // mais on veut un répertoirer entier!
    // si on a /toto/.. et /toto2/.. on ne veut pas sauter /toto !
    while(((*link != '/') || (*curr != '/')) && (link > l)) {
      link--;
      curr--;
    }
  }

  // calculer la profondeur du répertoire courant et remonter
  // LES ../ ONT ETE SIMPLIFIES
  a = curr;
  if (*a == '/')
    a++;
  // "../" outgrows the "a/" it replaces, so two legal paths can overflow s
  while(*a)
    if (*(a++) == '/' && !hts_buf_try_cat(s, "../"))
      return -1;

  if (slash && !hts_buf_try_cat(s, "/")) // keep it absolute!
    return -1;

  // we are in the starting directory, copy
  if (!hts_buf_try_cat(s, link + ((*link == '/') ? 1 : 0)))
    return -1;

  /* Security check */
  if (strlen(s.p) >= HTS_URLMAXSIZE)
    return -1;

  // on a maintenant une chaine de la forme ../../test/truc.html  
  return 0;
}

int lienrelatif(hts_buf s, const char *link, const char *curr_fil) {
  return relative_link(s, link, curr_fil, HTS_FALSE);
}

int lienrelatif_ci(hts_buf s, const char *link, const char *curr_fil) {
  return relative_link(s, link, curr_fil, HTS_TRUE);
}

/* see htstools.h */
hts_boolean hts_adr_same_host(const char *a, const char *b) {
  const char *const host = jump_identification_const(a);

  return *host != '\0' && hts_streq_ci(host, jump_identification_const(b));
}

/* Is the link absolute (http://www..) or relative (/bar/foo.html) ? */
int link_has_authority(const char *lien) {
  return hts_shared_link_has_authority(lien);
}

hts_boolean link_base_is_hostname(const char *lien) {
  const char *a;

  if (*lien == '.')
    return HTS_FALSE;
  for (a = lien; *a != '\0' && *a != '/' && *a != '?' && *a != '#'; a++) {
    if (*a == '.' || *a == ':')
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

hts_boolean link_dir_is_multisegment(const char *lien) {
  size_t slashes = 0, other = 0;
  const char *a;

  for (a = lien; *a != '\0'; a++) {
    if (*a == '/')
      slashes++;
    else
      other++;
  }
  return (slashes >= 2 && other != 0) ? HTS_TRUE : HTS_FALSE;
}

hts_boolean link_dir_has_fragment_or_query(const char *lien) {
  /* A '&' before the marker may decode into an earlier one, so answer no. */
  const size_t cut = strcspn(lien, "#?&");

  if (cut == 0 || lien[cut] == '\0' || lien[cut] == '&' || lien[cut - 1] != '/')
    return HTS_FALSE;
  /* "/" is the site root, and anything longer needs a name. */
  return (cut == 1 || strspn(lien, "/") < cut) ? HTS_TRUE : HTS_FALSE;
}

int link_has_authorization(const char *lien) {
  const char *adr = jump_protocol_const(lien);

  return memchr(adr, '@', (size_t) (hts_authority_end(adr) - adr)) != NULL;
}

hts_boolean adr_login_for_path(hts_buf out, const char *adr,
                               const char *from_fil, const char *to_fil) {
  size_t folder = strcspn(from_fil, "?");

  while (folder > 0 && from_fil[folder - 1] != '/')
    folder--;
  /* an FTP login covers the whole server */
  if (!link_has_authorization(adr) || adr_scheme_is(adr, "ftp") ||
      strncmp(to_fil, from_fil, folder) == 0)
    return hts_buf_try_cpy(out, adr);
  return adr_drop_login(out, adr);
}

hts_boolean adr_drop_login(hts_buf out, const char *adr) {
  /* when adr fits, its copy without the login fits too */
  if (strlen(adr) >= out.size)
    return HTS_FALSE;
  hts_url_drop_login(out, adr, HTS_URL_STORED);
  return HTS_TRUE;
}

// conversion chemin de fichier/dossier vers 8-3 ou ISO9660
void long_to_83(int mode, hts_buf n83, char *save) {
  n83.p[0] = '\0';

  while(*save) {
    char fn83[256], fnl[256];
    size_t i, j;

    fn83[0] = fnl[0] = '\0';
    for(i = j = 0 ; save[i] && save[i] != '/' ; i++) {
      if (j + 1 < sizeof(fnl)) {
        fnl[j++] = save[i];
      }
    }
    fnl[j] = '\0';
    // conversion
    longfile_to_83(mode, HTS_BUF(fn83), fnl);
    hts_buf_cat(n83, fn83);

    save += i;
    if (*save == '/') {
      hts_buf_cat(n83, "/");
      save++;
    }
  }
}

// conversion nom de fichier/dossier isolé vers 8-3 ou ISO9660
void longfile_to_83(int mode, hts_buf n83, char *save) {
  int j = 0, max = 0;
  int i = 0;
  char nom[256];
  char ext[256];

  nom[0] = ext[0] = '\0';

  switch (mode) {
  case 1:
    max = 8;
    break;
  case 2:
    max = 31;
    break;
  default:
    max = 8;
    break;
  }

  /* No starting . */
  if (save[0] == '.') {
    save[0] = '_';
  }
  /* No multiple dots */
  {
    char *last_dot = strrchr(save, '.');
    char *dot;

    while((dot = strchr(save, '.'))) {
      *dot = '_';
    }
    if (last_dot) {
      *last_dot = '.';
    }
  }
  /* 
     Avoid: (ISO9660, but also suitable for 8-3)
     (Thanks to jonat@cellcast.com for te hint)
     /:;?\#*~
     0x00-0x1f and 0x80-0xff
   */
  for(i = 0, j = 0; save[i] != 0; i++) {
    char a = save[i];

    if (a >= 'a' && a <= 'z') {
      a -= 'a' - 'A';
    } else
      if (!
          ((a >= 'A' && a <= 'Z') || (a >= '0' && a <= '9') || a == '_'
           || a == '.')) {
      if (j != 0 && save[j - 1] == '_') {
        continue;  // avoid __
      }
      a = '_';
    }
    save[j++] = a;
  }
  save[j] = '\0';

  i = j = 0;
  while((i < max) && (save[j]) && (save[j] != '.')) {
    if (save[j] != ' ') {
      nom[i] = save[j];
      i++;
    }
    j++;
  }                             // recopier nom
  nom[i] = '\0';
  if (save[j]) {                // il reste au moins un point
    const char *a = hts_path_ext_dot(save, "/");

    if (a != NULL) {
      int j = 0;

      for (a++; j < 3 && *a != '\0'; a++) {
        if (*a != ' ')
          ext[j++] = *a;
      }
      ext[j] = '\0';
    }
  }
  // corriger vers 8-3
  n83.p[0] = '\0';
  hts_buf_catn(n83, nom, max);
  if (strnotempty(ext)) {
    hts_buf_cat(n83, ".");
    hts_buf_catn(n83, ext, 3);
  }
}

/* Writes backblue.gif and fade.gif into base (utf-8) when missing or stale. */
int verif_backblue(httrackp *opt, const char *base) {
  static const struct {
    const char *name;
    const char *data;
    size_t size;
  } gifs[] = {{"backblue.gif", HTS_DATA_BACK_GIF, HTS_DATA_BACK_GIF_LEN},
              {"fade.gif", HTS_DATA_FADE_GIF, HTS_DATA_FADE_GIF_LEN}};
  int ret = 0;
  size_t i;

  if (!base) { // init
    opt->state.verif_backblue_done = 0;
    return 0;
  }
  if (opt->state.verif_backblue_done &&
      fsize_utf8(hts_optpath(opt, base, gifs[0].name)) == HTS_DATA_BACK_GIF_LEN)
    return 0;
  opt->state.verif_backblue_done = 1;
  for (i = 0; i < sizeof(gifs) / sizeof(gifs[0]); i++) {
    const char *const path = hts_optpath(opt, base, gifs[i].name);
    FILE *const fp = filecreate(&opt->state.strc, path);

    if (fp) {
      if (!hts_fwrite_exact(gifs[i].data, gifs[i].size, fp))
        ret = 1;
      fclose(fp);
      hts_owned_note(opt, path, HTS_OWNED_THIS_RUN);
      usercommand(opt, 0, NULL, hts_optpath(opt, base, gifs[i].name), "", "");
    } else
      ret = 1;
  }
  return ret;
}

hts_boolean verif_external(httrackp *opt, int nb) {
  const int flag = 1 << nb;
  int *const status = &opt->state.verif_external_status;

  if ((*status & flag) == 0) {
    *status |= flag;
    return HTS_TRUE;
  }
  return HTS_FALSE;
}

HTS_INLINE char html_prevc(const char *adr, const char *start) {
  return adr > start ? adr[-1] : ' ';
}

/* Offset past `s<spaces>=` at adr, or 0; rech_tageq() in htstools.h checks the
 * preceding char. */
HTS_INLINE int __rech_tageq(const char *adr, const char *s) {
  const char *p = adr;

  if (hts_skip_prefix_ci(&p, s)) {
    // not strspn: ASan strict_string_checks reads to the page end
    while (is_space(*p))
      p++;
    if (*p == '=') {
      return (int) (p - adr) + 1;
    }
  }
  return 0;
}

HTS_INLINE int rech_tageq_all(const char *adr, const char *s) {
  int p;
  char quot = 0;
  const char *token = NULL;
  int s_len = (int) strlen(s);

  if (adr == NULL) {
    return 0;
  }
  /* Bounded, so a tag with no '>' is not rescanned to the page end per tag. */
  for (p = 0; p < 4096 && adr[p] != 0; p++) {
    if (quot == 0) {
      if (adr[p] == '"' || adr[p] == '\'') {
        quot = adr[p];
      } else if (adr[p] == '=' || is_realspace(adr[p])) {
        token = NULL;
      } else if (adr[p] == '>') {
        break;
      } else {                  /* note: bogus for bogus foo = bar */
        if (token == NULL) {
          if (hts_strncasecmp(&adr[p], s, s_len) == 0 &&
              (is_realspace(adr[p + s_len]) || adr[p + s_len] == '=')) {
            p += s_len;
            /* Within the window too, as each tag before it rescans these. */
            while (p < 4096 && (is_realspace(adr[p]) || adr[p] == '='))
              p++;
            return p;
          }
          token = &adr[p];
        }
      }
    } else if (adr[p] == quot) {
      quot = 0;
    }
  }
  return 0;
}

HTS_INLINE int rech_endtoken(const char *adr, const char **start) {
  char quote = '\0';
  int length = 0;
  /* One budget for the blanks and the value, so an unterminated value is not
     read to the page end once per tag. */
  int left = HTS_ENDTOKEN_MAX;

  /* HTS_SPACES would eat the quote, so trim only whitespace here (#1915). */
  for (; left > 0 && is_realspace(*adr); left--)
    adr++;
  if (*adr == '"' || *adr == '\'') {
    quote = *adr++;
    for (; left > 0 && is_realspace(*adr); left--)
      adr++;
  }
  *start = adr;
  while (length < left && *adr != 0 && *adr != quote &&
         (quote != '\0' || !is_space(*adr))) {
    length++;
    adr++;
  }
  return length;
}

// same, but check beginning of adr with s (for <object src="bar.mov" .. hotspot123="foo.html">)
HTS_INLINE int __rech_tageqbegdigits(const char *adr, const char *s) {
  const char *p = adr;

  if (hts_skip_prefix_ci(&p, s)) {
    while (hts_isdigit((unsigned char) *p))
      p++;                      // jump digits
    // not strspn: ASan strict_string_checks reads to the page end
    while (is_space(*p))
      p++;
    if (*p == '=') {
      return (int) (p - adr) + 1;
    }
  }
  return 0;
}

// teste si un fichier dépasse le quota
int istoobig(httrackp *opt, LLint size, LLint maxhtml, LLint maxnhtml,
             const char *type) {
  int ok = 1;

  if (size > 0) {
    if (is_hypertext_mime(opt, type, "")) {
      if (maxhtml > 0) {
        if (size > maxhtml)
          ok = 0;
      }
    } else {
      if (maxnhtml > 0) {
        if (size > maxnhtml)
          ok = 0;
      }
    }
  }
  return (!ok);
}

static int sortTopIndexFnc(const void *a_, const void *b_) {
  int cmp;
  const topindex_chain *const*const a = (const topindex_chain *const*) a_;
  const topindex_chain *const*const b = (const topindex_chain *const*) b_;

  /* Category first, then name */
  if ((cmp = (*a)->level - (*b)->level) == 0) {
    if ((cmp = hts_strcasecmp((*a)->category, (*b)->category)) == 0) {
      cmp = hts_strcasecmp((*a)->name, (*b)->name);
    }
  }
  return cmp;
}

typedef struct hts_template_format_buf {
  FILE *fp;
  char *buffer;
  size_t size;
  size_t offset;
} hts_template_format_buf;

// Bounded append to a template buffer (or FILE); returns -1 on overflow/error.
static int htsfmt_putc(hts_template_format_buf *buf, char c) {
  if (buf->fp != NULL) {
    assertf(buf->buffer == NULL);
    if (fputc(c, buf->fp) < 0)
      return -1;
  } else {
    assertf(buf->buffer != NULL);
    if (buf->offset + 1 < buf->size)
      buf->buffer[buf->offset++] = c;
    else
      return -1;
  }
  return 0;
}

static int htsfmt_puts(hts_template_format_buf *buf, const char *s) {
  size_t i;
  assertf(s != NULL);
  for (i = 0; s[i] != '\0'; i++) {
    if (htsfmt_putc(buf, s[i]) < 0)
      return -1;
  }
  return 0;
}

// note: upstream arg list MUST be NULL-terminated for safety
// returns a negative value upon error
static int hts_template_formatv(hts_template_format_buf *buf,
                                const char *format, va_list args) {
#undef FPUTC
#undef FPUTS
#define FPUTC(B, C)                                                            \
  do {                                                                         \
    if (htsfmt_putc((B), (C)) < 0)                                             \
      return -1;                                                               \
  } while (0)
#define FPUTS(B, S)                                                            \
  do {                                                                         \
    if (htsfmt_puts((B), (S)) < 0)                                             \
      return -1;                                                               \
  } while (0)

  if (buf != NULL && format != NULL) {
    const char *arg_expanded[32];
    size_t i, nbArgs, posArgs;
    /* Expand internal code args. */
    const char *str;
    for(nbArgs = 0 ; ( str = va_arg(args, const char*) ) != NULL ; nbArgs++) {
      assertf(nbArgs < sizeof(arg_expanded)/sizeof(arg_expanded[0]));
      arg_expanded[nbArgs] = str;
    }
    /* Expand user-injected format string. */
    for(posArgs = 0, i = 0 ; format[i] != '\0' ; i++) {
      const unsigned char c = format[i];
      if (c == '%') {
        const unsigned char cFormat = format[++i];
        switch(cFormat) {
        case '\0': /* trailing %: back up, or the loop reads past the NUL */
          FPUTC(buf, '%');
          i--;
          break;
        case '%':
          FPUTC(buf, '%');
          break;
        case 's':
          if (posArgs < nbArgs) {
            assertf(arg_expanded[posArgs] != NULL);
            FPUTS(buf, arg_expanded[posArgs]);
            posArgs++;
          } else {
            FPUTS(buf, "???"); /* error (args overflow) */
          }
          break;
        default:  /* ignored */
          FPUTC(buf, '%');
          FPUTC(buf, cFormat);
          break;
        }
      } else {
        FPUTC(buf, c);
      }
    }
    /* Terminating NULL. */
    if (buf->buffer != NULL) {
      buf->buffer[buf->offset] = 0;
    }
    return 1;
  } else {
    return -1;
  }
#undef FPUTC
#undef FPUTS
}

// note: upstream arg list MUST be NULL-terminated for safety
// returns a negative value upon error
int hts_template_format(FILE *const out, const char *format, ...) {
  int success;
  hts_template_format_buf buf = { NULL, NULL, 0, 0 };
  va_list args;
  buf.fp = out;
  va_start(args, format);
  success = hts_template_formatv(&buf, format, args);
  va_end(args);
  return success;
}

// note: upstream arg list MUST be NULL-terminated for safety
// returns a negative value upon error
int hts_template_format_str(hts_buf buffer, const char *format, ...) {
  int success;
  hts_template_format_buf buf = {NULL, buffer.p, buffer.size, 0};
  va_list args;
  va_start(args, format);
  success = hts_template_formatv(&buf, format, args);
  va_end(args);
  return success;
}

// Indexed by hts_footer_field_id. Sized by the initializer, then pinned below:
// a new id without a name here is a compile error, not a NULL slot.
static const char *const footer_field_names[] = {
    HTS_SPAN_WORDS("addr", "path", "url", "date", "lastmodified", "version",
                   "mime", "charset", "status", "size")};

enum {
  footer_field_names_complete =
      1 / (int) (sizeof(footer_field_names) / sizeof(footer_field_names[0]) ==
                 HTS_FOOTER_FIELD_COUNT + 1)
};

const char *hts_footer_field_list(hts_buf buffer) {
  htsbuff fields = htsbuff_ptr(buffer.p, buffer.size);
  size_t i;

  for (i = 0; i < HTS_FOOTER_FIELD_COUNT; i++) {
    if (i != 0)
      htsbuff_catc(&fields, ' ');
    htsbuff_catc(&fields, '{');
    htsbuff_cat(&fields, footer_field_names[i]);
    htsbuff_catc(&fields, '}');
  }
  return htsbuff_str(&fields);
}

HTSEXT_API hts_boolean hts_footer_field_ok(const char *name) {
  return name != NULL &&
         hts_span_index(hts_span_of(name), footer_field_names) >= 0;
}

// Value of a field, or "" (never NULL, so callers can pass it straight to a
// formatter).
static const char *footer_field_value(const char *const *values,
                                      hts_footer_field_id id) {
  return values[id] != NULL ? values[id] : "";
}

int hts_footer_format(hts_buf buffer, const char *footer,
                      const char *const values[HTS_FOOTER_FIELD_COUNT]) {
  hts_template_format_buf buf = {NULL, buffer.p, buffer.size, 0};
  size_t i;

  if (footer == NULL || buffer.p == NULL || buffer.size == 0)
    return -1;
  // %s keeps the legacy positional model, byte-for-byte for existing -%F
  // strings: addr, path, date, version, looked up by name and
  // order-independent.
  if (strstr(footer, "%s") != NULL)
    return hts_template_format_str(
        buffer, footer, footer_field_value(values, HTS_FOOTER_ADDR),
        footer_field_value(values, HTS_FOOTER_PATH),
        footer_field_value(values, HTS_FOOTER_DATE),
        footer_field_value(values, HTS_FOOTER_VERSION), /* EOF */ NULL);
  // "{{"/"}}" emit a literal brace; an unknown "{...}" is left verbatim so
  // typos stay visible.
  for (i = 0; footer[i] != '\0'; i++) {
    const char c = footer[i];
    if (c == '{' && footer[i + 1] == '{') {
      if (htsfmt_putc(&buf, '{') < 0)
        return -1;
      i++;
    } else if (c == '}' && footer[i + 1] == '}') {
      if (htsfmt_putc(&buf, '}') < 0)
        return -1;
      i++;
    } else if (c == '{') {
      const char *const end = strchr(footer + i + 1, '}');
      int matched = 0;
      if (end != NULL) {
        const size_t namelen = (size_t) (end - (footer + i + 1));
        const int j = hts_span_index(hts_span_at(footer + i + 1, namelen),
                                     footer_field_names);
        if (j >= 0) {
          if (htsfmt_puts(&buf, footer_field_value(
                                    values, (hts_footer_field_id) j)) < 0)
            return -1;
          i += namelen + 1; // consume the name and its closing '}'
          matched = 1;
        }
      }
      if (!matched && htsfmt_putc(&buf, '{') < 0)
        return -1;
    } else if (htsfmt_putc(&buf, c) < 0) {
      return -1;
    }
  }
  buffer.p[buf.offset] = '\0';
  return 1;
}

/* Move the finished tmp onto the live index. Both paths are the system charset,
   RENAME is utf-8 on Windows. */
static hts_boolean topindex_commit(httrackp *opt, const char *tmp,
                                   const char *dst) {
#ifdef _WIN32
  char *tmp_utf8 = hts_convertStringSystemToUTF8(tmp, strlen(tmp));
  char *dst_utf8 = hts_convertStringSystemToUTF8(dst, strlen(dst));
  const hts_boolean moved =
      hts_rename_over(opt, tmp_utf8 != NULL ? tmp_utf8 : tmp,
                      dst_utf8 != NULL ? dst_utf8 : dst);
  /* the caller logs with LOG_ERRNO, and freet() may clobber errno */
  const int err = errno;

  freet(tmp_utf8);
  freet(dst_utf8);
  errno = err;
  return moved;
#else
  return hts_rename_over(opt, tmp, dst);
#endif
}

/* Note: NOT utf-8 */
/* Test hook: the Nth project row of the next top index fails to allocate. */
int topindex_failrow = 0;

/* Template NAME under BINPATH, or a copy of DEF when it cannot be read. */
static char *read_template(const char *binpath, const char *name,
                           const char *def) {
  char catbuff[CATBUFF_SIZE];

  /* a path too long reads as a missing template */
  return readfile_or(
      hts_fpath_join(HTS_BUF(catbuff), binpath, name) ? catbuff : "", def);
}

HTSEXT_API int hts_buildtopindex(httrackp * opt, const char *path,
                                 const char *binpath) {
  FILE *fpo;
  int retval = 0;
  char BIGSTK rpath[1024 * 2];
  char *toptemplate_header = NULL, *toptemplate_body =
    NULL, *toptemplate_footer = NULL, *toptemplate_bodycat = NULL;
  char catbuff[CATBUFF_SIZE];

  toptemplate_header = read_template(binpath, "templates/topindex-header.html",
                                     HTS_TOPINDEX_HEADER);
  toptemplate_body =
      read_template(binpath, "templates/topindex-body.html", HTS_TOPINDEX_BODY);
  toptemplate_bodycat = read_template(
      binpath, "templates/topindex-bodycat.html", HTS_TOPINDEX_BODYCAT);
  toptemplate_footer = read_template(binpath, "templates/topindex-footer.html",
                                     HTS_TOPINDEX_FOOTER);

  if (toptemplate_header && toptemplate_body && toptemplate_footer
      && toptemplate_bodycat) {
    char BIGSTK dst[CATBUFF_SIZE], tmp[CATBUFF_SIZE];

    strcpybuff(rpath, path);
    hts_striplastchar(rpath, '/');

    /* Build aside and rename over: a reader of the live index gets the previous
       file or the new one, never the truncated middle (#1329). The temporary is
       named shorter than the index so it cannot be the one to hit MAX_PATH. */
    if (!slprintfbuff(dst, sizeof(dst), "%s/index.html", rpath) ||
        !slprintfbuff(tmp, sizeof(tmp), "%s/index.tmp", rpath)) {
      hts_log_print(opt, LOG_WARNING, "top index path too long: %s", rpath);
      fpo = NULL;
    } else if ((fpo = fopen(fconv(catbuff, sizeof(catbuff), tmp), "wb")) ==
               NULL) {
      hts_log_print(opt, LOG_WARNING | LOG_ERRNO, "could not create %s", tmp);
    }
    if (fpo) {
      find_handle h;

      // générer gif. verif_backblue() is utf-8, but our path is the system
      // charset, so on Windows convert it or the gifs land in a mangled twin
      // dir (#217). Elsewhere the system charset is already utf-8.
#ifdef _WIN32
      {
        const char *const base = hts_optpath(opt, rpath, "/");
        char *base_utf8 = hts_convertStringSystemToUTF8(base, strlen(base));

        verif_backblue(opt, base_utf8 != NULL ? base_utf8 : base);
        freet(base_utf8);
      }
#else
      verif_backblue(opt, hts_optpath(opt, rpath, "/"));
#endif
      // Header
      hts_template_format(fpo, toptemplate_header,
              "<!-- Mirror and index made by HTTrack Website Copier/"
              HTTRACK_VERSION " " HTTRACK_AFF_AUTHORS " -->", /* EOF */ NULL);

      /* Find valid project names */
      h = hts_findfirst(rpath);
      if (h) {
        struct topindex_chain *chain = NULL;
        struct topindex_chain *startchain = NULL;
        String iname = STRING_EMPTY;
        int chainSize = 0;

        do {
          if (hts_findisdir(h)) {
            StringCopy(iname, rpath);
            StringCat(iname, "/");
            StringCat(iname, hts_findgetname(h));
            StringCat(iname, "/index.html");
            if (fexist(StringBuff(iname))) {
              int level = 0;
              char *category = NULL;
              struct topindex_chain *oldchain = chain;
              struct topindex_chain *elt;

              /* Check for an existing category */
              StringCopy(iname, rpath);
              StringCat(iname, "/");
              StringCat(iname, hts_findgetname(h));
              StringCat(iname, "/hts-cache/winprofile.ini");
              if (fexist(StringBuff(iname))) {
                category = hts_getcategory(StringBuff(iname));
                if (category != NULL) {
                  if (*category == '\0') {
                    freet(category);
                    category = NULL;
                  }
#ifdef _WIN32
                  /* a legacy category is ANSI-codepage, doc is utf-8 (#216) */
                  else if (!hts_profile_declares_utf8(StringBuff(iname))) {
                    char *cat_utf8 = hts_convertStringSystemToUTF8(
                        category, strlen(category));
                    if (cat_utf8 != NULL) {
                      freet(category);
                      category = cat_utf8;
                    }
                  }
#endif
                }
              }
              if (category == NULL) {
                category = strdupt("No categories");
                level = 1;
              }

              elt = topindex_failrow > 0 && --topindex_failrow == 0
                        ? NULL
                        : calloct(1, sizeof(struct topindex_chain));
              if (elt == NULL) {
                hts_log_print(opt, LOG_WARNING,
                              "not enough memory to list %s in the top index",
                              hts_findgetname(h));
                freet(category);
              } else {
                chain = elt;
                chainSize++;
                if (!startchain) {
                  startchain = chain;
                }
                if (oldchain) {
                  oldchain->next = chain;
                }
                chain->next = NULL;
#ifdef _WIN32
                /* name is ANSI-codepage, doc is utf-8: convert (#216) */
                {
                  const char *const name = hts_findgetname(h);
                  char *name_utf8 =
                      hts_convertStringSystemToUTF8(name, strlen(name));
                  strcpybuff(chain->name, name_utf8 != NULL ? name_utf8 : name);
                  freet(name_utf8);
                }
#else
                strcpybuff(chain->name, hts_findgetname(h));
#endif
                chain->category = category;
                chain->level = level;
              }
            }

          }
        } while(hts_findnext(h));
        hts_findclose(h);
        StringFree(iname);

        /* Sort chain */
        {
          struct topindex_chain **sortedElts =
              (struct topindex_chain **) calloct(sizeof(topindex_chain *),
                                                 chainSize > 0 ? chainSize : 1);
          if (sortedElts != NULL) {
            int i;
            const char *category = "";

            /* Build array */
            struct topindex_chain *chain = startchain;

            for(i = 0; i < chainSize; i++) {
              assertf(chain != NULL);
              sortedElts[i] = chain;
              chain = chain->next;
            }
            qsort(sortedElts, chainSize, sizeof(topindex_chain *),
                  sortTopIndexFnc);

            /* Build sorted index */
            for(i = 0; i < chainSize; i++) {
              char BIGSTK hname[HTS_URLMAXSIZE * 2];

              escape_uri_utf(sortedElts[i]->name, HTS_SIZED(hname));

              /* Changed category */
              if (strcmp(category, sortedElts[i]->category) != 0) {
                category = sortedElts[i]->category;
                hts_template_format(fpo, toptemplate_bodycat, category, /* EOF */ NULL);
              }
              hts_template_format(fpo, toptemplate_body, hname, sortedElts[i]->name, /* EOF */ NULL);
            }

            /* Wipe elements */
            for(i = 0; i < chainSize; i++) {
              freet(sortedElts[i]->category);
              freet(sortedElts[i]);
              sortedElts[i] = NULL;
            }
            freet(sortedElts);

            /* Return value */
            retval = 1;
          } else {
            /* no room to sort: drop the list rather than abort */
            hts_log_print(opt, LOG_WARNING,
                          "not enough memory to build the top index");
            while (startchain != NULL) {
              struct topindex_chain *const next = startchain->next;

              freet(startchain->category);
              freet(startchain);
              startchain = next;
            }
          }
        }

      }
      // Footer
      hts_template_format(fpo, toptemplate_footer,
              "<!-- Mirror and index made by HTTrack Website Copier/"
              HTTRACK_VERSION " " HTTRACK_AFF_AUTHORS " -->", /* EOF */ NULL);

      {
        const hts_boolean written = ferror(fpo) == 0 ? HTS_TRUE : HTS_FALSE;
        const hts_boolean flushed = fclose(fpo) == 0 ? HTS_TRUE : HTS_FALSE;

        /* A short write must not reach the index either: it would look as
           complete as a good one. */
        if (!written || !flushed || !topindex_commit(opt, tmp, dst)) {
          hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                        "could not rebuild the top index %s", dst);
          /* raw unlink: UNLINK is utf-8 on Windows, this path is not */
          (void) unlink(fconv(catbuff, sizeof(catbuff), tmp));
          retval = 0;
        }
      }
    }

  }

  if (toptemplate_header)
    freet(toptemplate_header);
  if (toptemplate_body)
    freet(toptemplate_body);
  if (toptemplate_footer)
    freet(toptemplate_footer);
  if (toptemplate_bodycat)
    freet(toptemplate_bodycat);

  return retval;
}

/* Find the first line starting with key; never a long line's tail. */
static size_t profile_key_line(FILE *fp, const char *key, hts_buf line) {
  int c = 0;

  assertf(line.size != 0);
  while (c != EOF) {
    size_t n = 0;
    const char *rest = line.p;

    while (n + 1 < line.size && (c = fgetc(fp)) != EOF && c != '\n') {
      if (c != '\r' && c != '\t' && c != '\f')
        line.p[n++] = (char) c;
    }
    line.p[n] = '\0';
    if (n + 1 >= line.size) {
      while ((c = fgetc(fp)) != EOF && c != '\n')
        ;
    }
    if (hts_skip_prefix_ci(&rest, key))
      return (size_t) (rest - line.p);
  }
  return 0;
}

char *hts_getcategory(const char *filename) {
  String categ = STRING_EMPTY;
  FILE *const fp = fexist(filename) ? fopen(filename, "rb") : NULL;

  if (fp != NULL) {
    char BIGSTK line[1022];
    const size_t off = profile_key_line(fp, "category=", HTS_BUF(line));

    if (off != 0)
      hts_unescapehttp(line + off, &categ);
    fclose(fp);
  }
  return StringBuffRW(categ);
}

hts_boolean hts_profile_declares_utf8(const char *filename) {
  hts_boolean utf8 = HTS_FALSE;
  FILE *const fp = fopen(filename, "rb");

  if (fp != NULL) {
    char BIGSTK line[1022];
    const size_t off = profile_key_line(fp, "charset=", HTS_BUF(line));

    utf8 = off != 0 && hts_isCharsetUTF8(line + off);
    fclose(fp);
  }
  return utf8;
}

HTSEXT_API char *hts_getcategories(char *path, int type) {
  String categ = STRING_EMPTY;
  String profiles = STRING_EMPTY;
  char *rpath = path;
  find_handle h;
  coucal hashCateg = NULL;

  /* note: patching stored (inhash) value */
  hts_striplastchar(rpath, '/');
  h = hts_findfirst(rpath);
  if (h) {
    String iname = STRING_EMPTY;

    if (type == 1) {
      hashCateg = coucal_new(0);
      coucal_set_name(hashCateg, "hashCateg");
    }
    do {
      if (hts_findisdir(h)) {
        char BIGSTK line2[1022];

        StringCopy(iname, rpath);
        StringCat(iname, "/");
        StringCat(iname, hts_findgetname(h));
        StringCat(iname, "/hts-cache/winprofile.ini");
        if (fexist(StringBuff(iname))) {
          if (type == 1) {
            FILE *fp = fopen(StringBuff(iname), "rb");

            if (fp != NULL) {
              const size_t off =
                  profile_key_line(fp, "category=", HTS_BUF(line2));
              const char *const value = line2 + off;

              if (off != 0 && *value != '\0' &&
                  !coucal_read(hashCateg, value, NULL)) {
                coucal_write(hashCateg, value, 0);
                if (StringLength(categ) > 0) {
                  StringCat(categ, "\r\n");
                }
                hts_unescapehttp(value, &categ);
              }
              line2[0] = '\0';
              fclose(fp);
            }
          } else {
            if (StringLength(profiles) > 0) {
              StringCat(profiles, "\r\n");
            }
            StringCat(profiles, hts_findgetname(h));
          }
        }

      }
    } while(hts_findnext(h));
    hts_findclose(h);
    StringFree(iname);
  }
  if (hashCateg) {
    coucal_delete(&hashCateg);
    hashCateg = NULL;
  }
  if (type == 1)
    return StringBuffRW(categ);
  else
    return StringBuffRW(profiles);
}

// Portable directory find functions
/*
// Example:
find_handle h = hts_findfirst("/tmp");
if (h) {
  do {
    if (hts_findisfile(h))
      printf("File: %s, " LLintP " bytes\n",
             hts_findgetname(h), hts_findgetsize64(h));
    else if (hts_findisdir(h))
      printf("Dir: %s\n",hts_findgetname(h));
  } while(hts_findnext(h));
  hts_findclose(h);
}
*/
HTSEXT_API find_handle hts_findfirst(char *path) {
  if (path) {
    if (strnotempty(path)) {
      find_handle_struct *find =
          (find_handle_struct *) calloct(1, sizeof(find_handle_struct));
      if (find) {
#ifdef _WIN32
        {
          char BIGSTK rpath[1024 * 2];

          strcpybuff(rpath, path);
          if (rpath[0]) {
            if (hts_lastchar(rpath) != '\\')
              strcatbuff(rpath, "\\");
          }
          strcatbuff(rpath, "*.*");
          find->handle = FindFirstFileA(rpath, &find->hdata);
          if (find->handle != INVALID_HANDLE_VALUE)
            return find;
        }
#else
        strcpybuff(find->path, path);
        {
          if (find->path[0]) {
            if (hts_lastchar(find->path) != '/')
              strcatbuff(find->path, "/");
          }
        }
        find->hdir = opendir(path);
        if (find->hdir != NULL) {
          if (hts_findnext(find) == 1)
            return find;
        }
#endif
        freet(find);
      }
    }
  }
  return NULL;
}

HTSEXT_API hts_boolean hts_findnext(find_handle find) {
  if (find) {
#ifdef _WIN32
    if ((FindNextFileA(find->handle, &find->hdata)))
      return HTS_TRUE;
#else
    char catbuff[CATBUFF_SIZE];

    memset(&(find->filestat), 0, sizeof(find->filestat));
    if ((find->dirp = readdir(find->hdir))) {
      /* a dangling link is listed as neither file nor dir, not ended on */
      if (!hts_path_join(HTS_BUF(catbuff), find->path, find->dirp->d_name) ||
          STAT(catbuff, &find->filestat) != 0) {
        memset(&(find->filestat), 0, sizeof(find->filestat));
        find->filestat.st_size = -1;
      }
      return HTS_TRUE;
    }
#endif
  }
  return HTS_FALSE;
}

HTSEXT_API int hts_findclose(find_handle find) {
  if (find) {
#ifdef _WIN32
    if (find->handle) {
      FindClose(find->handle);
      find->handle = NULL;
    }
#else
    if (find->hdir) {
      closedir(find->hdir);
      find->hdir = NULL;
    }
#endif
    freet(find);
  }
  return 0;
}

HTSEXT_API char *hts_findgetname(find_handle find) {
  if (find) {
#ifdef _WIN32
    return find->hdata.cFileName;
#else
    if (find->dirp)
      return find->dirp->d_name;
#endif
  }
  return NULL;
}

HTSEXT_API LLint hts_findgetsize64(find_handle find) {
  if (find) {
#ifdef _WIN32
    const uint64_t size =
        ((uint64_t) find->hdata.nFileSizeHigh << 32) | find->hdata.nFileSizeLow;

    return (LLint) size;
#else
    return find->filestat.st_size;
#endif
  }
  return -1;
}

HTSEXT_API int hts_findgetsize(find_handle find) {
  const LLint size = hts_findgetsize64(find);

  /* Report the error sentinel rather than the low bits: a caller sizing a
     buffer off a plausible small number takes a heap overflow. */
  return size >= 0 && size <= INT_MAX ? (int) size : -1;
}

HTSEXT_API hts_boolean hts_findisdir(find_handle find) {
  if (find) {
    if (!hts_findissystem(find)) {
#ifdef _WIN32
      if (find->hdata.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return 1;
#else
      if (S_ISDIR(find->filestat.st_mode))
        return 1;
#endif
    }
  }
  return 0;
}
HTSEXT_API hts_boolean hts_findisfile(find_handle find) {
  if (find) {
    if (!hts_findissystem(find)) {
#ifdef _WIN32
      if (!(find->hdata.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return 1;
#else
      if (S_ISREG(find->filestat.st_mode))
        return 1;
#endif
    }
  }
  return 0;
}
HTSEXT_API hts_boolean hts_findissystem(find_handle find) {
  if (find) {
#ifdef _WIN32
    if (find->hdata.
        dwFileAttributes & (FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN |
                            FILE_ATTRIBUTE_TEMPORARY))
      return 1;
    else if ((!strcmp(find->hdata.cFileName, ".."))
             || (!strcmp(find->hdata.cFileName, ".")))
      return 1;
#else
    if ((S_ISCHR(find->filestat.st_mode))
        || (S_ISBLK(find->filestat.st_mode))
        || (S_ISFIFO(find->filestat.st_mode))
        || (S_ISSOCK(find->filestat.st_mode))
      )
      return 1;
    else if ((!strcmp(find->dirp->d_name, ".."))
             || (!strcmp(find->dirp->d_name, ".")))
      return 1;
#endif
  }
  return 0;
}

/* Park cdst under a free sibling name; caside receives it. */
static hts_boolean rename_park_aside(hts_buf caside, const char *cdst) {
  int i;

  for (i = 0; i < 16; i++) {
    if (!hts_buf_printf(caside, "%s.hts-old%d", cdst, i))
      return HTS_FALSE;
    /* Skip a name the mirror already holds: POSIX rename() would clobber it
       (#774). A non-regular entry reads as free and the rename refuses it. */
    if (fexist_utf8(caside.p))
      continue;
    if (RENAME(cdst, caside.p) == 0)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* cdst is in the way of the move: park it, retry, and put it back if the retry
   fails too. Unlinking it instead would leave nothing at all (#790). */
static hts_boolean rename_over_aside(httrackp *opt, const char *csrc,
                                     const char *cdst) {
  char caside[CATBUFF_SIZE];
  int err;

  /* Only a regular file may be parked: a directory in the way is not what the
     caller asked to replace, and parking it orphans it (UNLINK cannot drop). */
  if (!fexist_utf8(cdst))
    return HTS_FALSE;
  if (!rename_park_aside(HTS_BUF(caside), cdst))
    return HTS_FALSE;
  if (RENAME(csrc, cdst) == 0) {
    (void) UNLINK(caside);
    return HTS_TRUE;
  }
  err = errno;
  /* Retry once, then name the parked copy: nothing else on disk or in the log
     points at it, and an --update purge would delete it unnoticed. */
  if (RENAME(caside, cdst) != 0 && RENAME(caside, cdst) != 0)
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                  "could not put %s back; its previous content is now %s", cdst,
                  caside);
  errno = err;
  return HTS_FALSE;
}

hts_boolean hts_write_file(const char *file, hts_span data) {
  /* the change report and the run record list URLs with their logins */
  FILE *const fp = hts_fopen_private(file, "wb");
  hts_boolean written;

  if (fp == NULL)
    return HTS_FALSE;
  written = hts_fwrite_span(data, fp);
  if (fclose(fp) != 0)
    written = HTS_FALSE;
  return written;
}

hts_boolean hts_write_over(httrackp *opt, const char *tmp, const char *dst,
                           hts_span data) {
  int err;

  if (hts_write_file(tmp, data) && hts_rename_over(opt, tmp, dst))
    return HTS_TRUE;
  err = errno;
  (void) UNLINK(tmp);
  errno = err;
  return HTS_FALSE;
}

hts_boolean hts_rename_over(httrackp *opt, const char *src, const char *dst) {
  char csrc[CATBUFF_SIZE], cdst[CATBUFF_SIZE];

  fconv(csrc, sizeof(csrc), src);
  fconv(cdst, sizeof(cdst), dst);
  if (RENAME(csrc, cdst) == 0)
    return HTS_TRUE;
  /* Only a dst in the way is something the fallback can clear, and the CRT maps
     that to EEXIST; it keeps EACCES for a src another process holds, where the
     retry would fail the same way. The src check covers a CRT that reports
     neither. */
  const int err = errno;

  if (err != EEXIST || !fexist_utf8(src))
    return HTS_FALSE;
  return rename_over_aside(opt, csrc, cdst);
}

hts_boolean hts_rmdir_empty(const char *path) {
  char cpath[CATBUFF_SIZE];
  const int saved_errno = errno;
  size_t len;

  fconv(cpath, sizeof(cpath), path);
  len = strlen(cpath);
  /* rmdir refuses a full directory, and a trailing separator names one */
  if (len != 0 && cpath[len - 1] != PATH_SEPARATOR && RMDIR(cpath) == 0)
    return HTS_TRUE;
  /* callers log the errno of the move that failed, not ours */
  errno = saved_errno;
  return HTS_FALSE;
}

hts_boolean hts_rename_over_aside_selftest(httrackp *opt, const char *src,
                                           const char *dst) {
  char csrc[CATBUFF_SIZE], cdst[CATBUFF_SIZE];

  fconv(csrc, sizeof(csrc), src);
  fconv(cdst, sizeof(cdst), dst);
  return rename_over_aside(opt, csrc, cdst);
}

hts_boolean hts_stdout_isterminal(void) {
#ifdef _WIN32
  return _isatty(_fileno(stdout)) ? HTS_TRUE : HTS_FALSE;
#else
  return isatty(fileno(stdout)) ? HTS_TRUE : HTS_FALSE;
#endif
}
