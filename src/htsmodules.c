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
/* File: htsmodules.c subroutines:                              */
/*       external modules (parsers)                             */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsglobal.h"
#include "htsmodules.h"
#include "htsopt.h"
#include "htsbasenet.h"
#include "htslib.h"

#ifndef _WIN32
#if HTS_DLOPEN
#include <dlfcn.h>
#endif
#endif

/* >>> Put all modules definitions here */
#include "htszlib.h"
#include "htsbase.h"
#include "htsctype.h"
/* <<< */

/* >>> Put all modules variables here */

int V6_is_available = HTS_INET6;

static char WHAT_is_available[64] = "";

static hts_boolean feature_ipv6(void) { return V6_is_available != 0; }

static hts_boolean feature_tls(void) {
  return HTS_USEOPENSSL ? HTS_TRUE : HTS_FALSE;
}

static hts_boolean feature_brotli(void) {
  return HTS_USEBROTLI ? HTS_TRUE : HTS_FALSE;
}

static hts_boolean feature_always(void) { return HTS_TRUE; }

static hts_boolean feature_zstd(void) {
  return HTS_USEZSTD ? HTS_TRUE : HTS_FALSE;
}

/* What hts_has_feature() knows, and the tag hts_is_available() appends when
   the feature is missing. */
static const struct hts_feature {
  const char *name;
  hts_boolean (*present)(void);
  const char *missing_tag;
} hts_features[] = {
    {"ipv6", feature_ipv6, "-noV6"},
    {"tls", feature_tls, "-nossl"},
    {"brotli", feature_brotli, NULL},
    {"zstd", feature_zstd, NULL},
    {"mptcp", hts_mptcp_available, NULL},
    {"bundle-headers", feature_always, NULL},
    {"bundle-login", feature_always, NULL},
    {"live-login", feature_always, NULL},
    {"challenge-hook", feature_always, NULL},
    {"challenge-target", feature_always, NULL},
    {"winprofile-dropped", feature_always, NULL},
    {"bundle-cookies", feature_always, NULL},
};

/* <<< */

const char *hts_get_version_info(httrackp *opt) {
  size_t size;
  int i;

  strcpybuff(opt->state.HTbuff, WHAT_is_available);
  size = strlen(opt->state.HTbuff);
  for(i = 0; i < opt->libHandles.count; i++) {
    const char *name = opt->libHandles.handles[i].moduleName;

    if (name != NULL) {
      size_t nsize = strlen(name) + sizeof("+");

      size += nsize;
      if (size + 1 >= sizeof(opt->state.HTbuff))
        break;
      strcatbuff(opt->state.HTbuff, "+");
      strcatbuff(opt->state.HTbuff, name);
    }
  }
  return opt->state.HTbuff;
}

static void htspe_log(htsmoduleStruct * str, const char *msg);

int hts_parse_externals(htsmoduleStruct * str) {
  str->wrapper_name = "wrapper-lib";

  /* External callback */
  if (RUN_CALLBACK1(str->opt, detect, str)) {
    if (str->wrapper_name == NULL)
      str->wrapper_name = "wrapper-lib";
    /* Blacklisted */
    if (multipleStringMatch
        (str->wrapper_name, StringBuff(str->opt->mod_blacklist))) {
      return -1;
    } else {
      htspe_log(str, str->wrapper_name);
      return RUN_CALLBACK1(str->opt, parse, str);
    }
  }

  /* Not detected */
  return -1;
}

void *openFunctionLib(const char *file_, hts_buf err) {
  void *handle;
  const size_t size = strlen(file_) + 32;
  char *file = malloct(size);
  const hts_buf fb = hts_buf_at(file, size);

  if (file == NULL) {
    (void) hts_buf_cpy_clip(err, "out of memory");
    return NULL;
  }
#ifdef _WIN32
  handle = LoadLibraryA(file_);
  if (handle == NULL) {
    hts_buf_printf_clip(err, "Windows error %lu",
                        (unsigned long) GetLastError());
    hts_buf_printf_clip(fb, "%s.dll", file_);
    handle = LoadLibraryA(file);
  }
#else
  handle = dlopen(file_, RTLD_LAZY);
  if (handle == NULL) {
    const char *const why = dlerror();

    (void) hts_buf_cpy_clip(err, why != NULL ? why : "unknown error");
    hts_buf_printf_clip(fb, "lib%s.so", file_);
    handle = dlopen(file, RTLD_LAZY);
  }
#endif
  freet(file);
  return handle;
}

void closeFunctionLib(void *handle) {
#ifdef _WIN32
  FreeLibrary(handle);
#else
  dlclose(handle);
#endif
}

void *getFunctionPtr(void *handle, const char *fncname_) {
  if (handle) {
    void *userfunction = NULL;
    char *fncname = strdupt(fncname_);

    /* Strip optional comma */
    char *comma;

    if (fncname == NULL)
      return NULL;
    if ((comma = strchr(fncname, ',')) != NULL) {       /* empty arg */
      *comma++ = '\0';
    }

    /* the function itself */
    userfunction = (void *) DynamicGet(handle, (char *) fncname);

    freet(fncname);

    return userfunction;
  }
  return NULL;
}

void htspe_init(void) {
  static int initOk = 0;

  if (!initOk) {
    initOk = 1;

    /* See CVE-2010-5252 */
#if (defined(_WIN32) && (!defined(_DEBUG)))
    {
      /* See KB 2389418
         "If this parameter is an empty string (""), the call removes the 
         current directory from the default DLL search order" */
      const BOOL dll_dir_ok = SetDllDirectoryA("");
      assertf(dll_dir_ok);
    }
#endif

    /* Options availability */
    {
      size_t i;

      for (i = 0; i < sizeof(hts_features) / sizeof(hts_features[0]); i++) {
        if (hts_features[i].missing_tag != NULL && !hts_features[i].present())
          hts_buf_cat(HTS_BUF(WHAT_is_available), hts_features[i].missing_tag);
      }
    }
  }
}

static void htspe_log(htsmoduleStruct * str, const char *msg) {
  const char *savename = str->filename;
  httrackp *opt = (httrackp *) str->opt;

  hts_log_print(opt, LOG_DEBUG, "(External module): parsing %s using module %s",
                savename, msg);
}

HTSEXT_API const char *hts_is_available(void) {
  return WHAT_is_available;
}

HTSEXT_API hts_boolean hts_has_feature(const char *name) {
  size_t i;

  if (name == NULL)
    return HTS_FALSE;
  for (i = 0; i < sizeof(hts_features) / sizeof(hts_features[0]); i++) {
    if (hts_streq_ci(name, hts_features[i].name))
      return hts_features[i].present();
  }
  return HTS_FALSE;
}
