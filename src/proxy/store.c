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

Please visit our Website: http://www.httrack.com
*/

/* Parts (inside ARC format routines) by Lars Clausen (lc@statsbiblioteket.dk) */

/* ------------------------------------------------------------ */
/* File: Cache manager for ProxyTrack                           */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Locking */
#ifdef _WIN32
#include <process.h>            /* _beginthread, _endthread */
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define HTSSAFE_ABORT_FUNCTION(A,B,C)
#include "htsglobal.h"

#define HTS_INTERNAL_BYTECODE
#include "coucal.h"
#include "htsmd5.h"
#undef HTS_INTERNAL_BYTECODE
#include "../minizip/mztools.h"
#include "../minizip/zip.h"

#include "htscore.h"
#include "htsback.h"
#include "htslib.h" /* hts_mime_declared */
#include "htsio.h"
#include "htsurlport.h"
#include "htscachecodec.h"

#include "store.h"
#include "proxystrings.h"
#include "proxytrack.h"

/* fread fills this cache 1.0 record layout, so keep it fixed. */
typedef struct OLD_t_proxy {
  int active;
  char name[1024];
  int port;
} OLD_t_proxy;

typedef struct OLD_htsblk {
  int statuscode;
  int notmodified;
  int is_write;
  char *adr;
  FILE *out;
  int size;
  char msg[80];
  char contenttype[64];
  char *location;
  int totalsize;
  int is_file;
  T_SOC soc;
  FILE *fp;
  OLD_t_proxy proxy;
  int user_agent_send;
  char user_agent[64];
  int http11;
} OLD_htsblk;

/* Locking */

#ifdef _WIN32
static void MutexInit(PT_Mutex *pMutex) {
  *pMutex = CreateMutex(NULL, FALSE, NULL);
}

static void MutexLock(PT_Mutex *pMutex) {
  WaitForSingleObject(*pMutex, INFINITE);
}

static void MutexUnlock(PT_Mutex *pMutex) { ReleaseMutex(*pMutex); }

static void MutexFree(PT_Mutex *pMutex) {
  CloseHandle(*pMutex);
  *pMutex = NULL;
}
#else
static void MutexInit(PT_Mutex *pMutex) {
  (void) pthread_mutex_init(pMutex, 0);
}

static void MutexLock(PT_Mutex *pMutex) { pthread_mutex_lock(pMutex); }

static void MutexUnlock(PT_Mutex *pMutex) { pthread_mutex_unlock(pMutex); }

static void MutexFree(PT_Mutex *pMutex) { pthread_mutex_destroy(pMutex); }
#endif

/* Indexes */

typedef struct _PT_Index__New _PT_Index__New;
typedef struct _PT_Index__Old _PT_Index__Old;
typedef struct _PT_Index__Arc _PT_Index__Arc;
typedef struct _PT_Index_Functions _PT_Index_Functions;

typedef struct _PT_Index__New *PT_Index__New;
typedef struct _PT_Index__Old *PT_Index__Old;
typedef struct _PT_Index__Arc *PT_Index__Arc;
typedef struct _PT_Index_Functions *PT_Index_Functions;

enum {
  PT_CACHE_UNDEFINED = -1,
  PT_CACHE_MIN = 0,
  PT_CACHE__NEW = PT_CACHE_MIN,
  PT_CACHE__OLD,
  PT_CACHE__ARC,
  PT_CACHE_MAX = PT_CACHE__ARC
};

static hts_boolean PT_LoadCache__New(PT_Index index, const char *filename);
static void PT_Index_Delete__New(PT_Index * pindex);
static PT_Element PT_ReadCache__New(PT_Index index, const char *url, int flags);
static int PT_SaveCache__New(PT_Indexes indexes, const char *filename);
static hts_boolean PT_LoadCache__Old(PT_Index index, const char *filename);
static void PT_Index_Delete__Old(PT_Index * pindex);
static PT_Element PT_ReadCache__Old(PT_Index index, const char *url, int flags);
static hts_boolean PT_LoadCache__Arc(PT_Index index, const char *filename);
static void PT_Index_Delete__Arc(PT_Index * pindex);
static PT_Element PT_ReadCache__Arc(PT_Index index, const char *url, int flags);
static int PT_SaveCache__Arc(PT_Indexes indexes, const char *filename);
static PT_Index PT_LoadCache(const char *filename);
static void PT_Index_Delete(PT_Index *pindex);
static PT_Element PT_ReadCache(PT_Index index, const char *url, int flags);
static int PT_IndexMerge(PT_Indexes indexes, PT_Index *pindex);
static time_t PT_GetTimeIndex(PT_Indexes indexes);

struct _PT_Index_Functions {
  /* Mandatory services */
  hts_boolean (*PT_LoadCache)(PT_Index index, const char *filename);
  void (*PT_Index_Delete) (PT_Index * pindex);
  /* called with the index lock held */
  PT_Element (*PT_ReadCache)(PT_Index index, const char *url, int flags);

  /* Optional services */
  int (*PT_SaveCache) (PT_Indexes indexes, const char *filename);
};

static const _PT_Index_Functions _IndexFuncts[] = {
    {PT_LoadCache__New, PT_Index_Delete__New, PT_ReadCache__New,
     PT_SaveCache__New},
    {PT_LoadCache__Old, PT_Index_Delete__Old, PT_ReadCache__Old, NULL},
    {PT_LoadCache__Arc, PT_Index_Delete__Arc, PT_ReadCache__Arc,
     PT_SaveCache__Arc},
    {NULL, NULL, NULL, NULL}};

#define PT_INDEX_COMMON_STRUCTURE \
	time_t timestamp;								\
	coucal hash;										\
	char startUrl[1024]

struct _PT_Index__New {
  PT_INDEX_COMMON_STRUCTURE;
  char path[1024]; /* mirror root, ending in /; empty if none */
  int fixedPath;
  int safeCache;
  unzFile zFile;
  PT_Mutex zFileLock;
};

struct _PT_Index__Old {
  PT_INDEX_COMMON_STRUCTURE;
  char filenameDat[1024];
  char filenameNdx[1024];
  FILE *dat, *ndx;
  long int datSize; /* bound for the lengths read out of the .dat */
  PT_Mutex fileLock;
  int version;
  char lastmodified[1024];
  char path[1024]; /* mirror root, ending in /; empty if none */
  int fixedPath;
  int safeCache;
};

struct _PT_Index__Arc {
  PT_INDEX_COMMON_STRUCTURE;
  FILE *file;
  long int fileSize; /* bound for the lengths read out of the file */
  PT_Mutex fileLock;
  int version;
  char lastmodified[1024];
  char line[8192];
  char filenameIndexBuff[8192];
};

struct _PT_Index {
  int type;
  union {
    _PT_Index__New formatNew;
    _PT_Index__Old formatOld;
    _PT_Index__Arc formatArc;
    struct {
      PT_INDEX_COMMON_STRUCTURE;
    } common;
  } slots;
};

struct _PT_Indexes {
  coucal cil;
  struct _PT_Index **index;
  int index_size;
};

PT_Indexes PT_New(void) {
  PT_Indexes index = (PT_Indexes) calloct(sizeof(_PT_Indexes), 1);

  index->cil = coucal_new(0);
  coucal_set_name(index->cil, "index->cil");
  index->index_size = 0;
  index->index = NULL;
  return index;
}

void PT_Delete(PT_Indexes index) {
  if (index != NULL) {
    int i;

    /* PT_IndexMerge took ownership of each index, file handle included */
    for (i = 0; i < index->index_size; i++) {
      PT_Index_Delete(&index->index[i]);
    }
    freet(index->index);
    coucal_delete(&index->cil);
    freet(index);
  }
}

/* Reads one line into "s" and returns the advance. *cut, when asked for, says
   the line did not fit. */
static int binput(char *buff, hts_buf s, hts_boolean *cut) {
  int count = 0;
  size_t destCount = 0;

  if (cut != NULL) {
    *cut = HTS_FALSE;
  }
  /* Consume the whole line, or the next call reads a clipped tail as a field */
  while (buff[count] != '\0' && buff[count] != '\n') {
    if (buff[count] != '\r') {
      if (destCount < s.size - 1) {
        s.p[destCount++] = buff[count];
      } else if (cut != NULL) {
        *cut = HTS_TRUE;
      }
    }
    count++;
  }
  s.p[destCount] = '\0';

  /* Step over a newline only, never the NUL or a truncated field's byte */
  return buff[count] == '\n' ? count + 1 : count;
}

static time_t file_timestamp(const char *file) {
  struct stat buf;

  if (stat(file, &buf) == 0) {
    time_t tt = buf.st_mtime;

    if (tt != (time_t) 0 && tt != (time_t) - 1) {
      return tt;
    }
  }
  return (time_t) 0;
}

static hts_boolean PT_Index_Check__(PT_Index index, const char *file,
                                    int line) {
  if (index == NULL)
    return HTS_FALSE;
  if (index->type >= PT_CACHE_MIN && index->type <= PT_CACHE_MAX)
    return HTS_TRUE;
  proxytrack_print_log(CRITICAL, "index corrupted in memory at %s:%d", file,
                       line);
  return HTS_FALSE;
}

#define SAFE_INDEX(index) PT_Index_Check__(index, __FILE__, __LINE__)

/* Return the lock that serializes reads; index must have passed SAFE_INDEX. */
static PT_Mutex *PT_Index_Lock(PT_Index index) {
  switch (index->type) {
  case PT_CACHE__NEW:
    return &index->slots.formatNew.zFileLock;
  case PT_CACHE__OLD:
    return &index->slots.formatOld.fileLock;
  case PT_CACHE__ARC:
  default:
    return &index->slots.formatArc.fileLock;
  }
}

/* ------------------------------------------------------------ */
/* Generic cache dispatch                                       */
/* ------------------------------------------------------------ */

static void PT_Index_Delete(PT_Index *pindex) {
  if (pindex != NULL && (*pindex) != NULL) {
    PT_Index index = *pindex;

    if (SAFE_INDEX(index)) {
      _IndexFuncts[index->type].PT_Index_Delete(pindex);
    }
    freet(index);
    *pindex = NULL;
  }
}

static void PT_Index_Delete__New(PT_Index * pindex) {
  if (pindex != NULL && (*pindex) != NULL) {
    PT_Index__New index = &(*pindex)->slots.formatNew;

    if (index->zFile != NULL) {
      unzClose(index->zFile);
      index->zFile = NULL;
    }
    if (index->hash != NULL) {
      coucal_delete(&index->hash);
      index->hash = NULL;
    }
    MutexFree(&index->zFileLock);
  }
}

static void PT_Index_Delete__Old(PT_Index * pindex) {
  if (pindex != NULL && (*pindex) != NULL) {
    PT_Index__Old index = &(*pindex)->slots.formatOld;

    if (index->dat != NULL) {
      fclose(index->dat);
    }
    if (index->ndx != NULL) {
      fclose(index->ndx);
    }
    if (index->hash != NULL) {
      coucal_delete(&index->hash);
      index->hash = NULL;
    }
    MutexFree(&index->fileLock);
  }
}

static void PT_Index_Delete__Arc(PT_Index * pindex) {
  if (pindex != NULL && (*pindex) != NULL) {
    PT_Index__Arc index = &(*pindex)->slots.formatArc;

    if (index->file != NULL) {
      fclose(index->file);
      index->file = NULL;
    }
    if (index->hash != NULL) {
      coucal_delete(&index->hash);
      index->hash = NULL;
    }
    MutexFree(&index->fileLock);
  }
}

int PT_AddIndex(PT_Indexes indexes, const char *path) {
  PT_Index index = PT_LoadCache(path);

  if (index != NULL) {
    int ret = PT_IndexMerge(indexes, &index);

    if (index != NULL) {
      PT_Index_Delete(&index);
    }
    return ret;
  }
  return -1;
}

PT_Element PT_Index_HTML_BuildRootInfo(PT_Indexes indexes) {
  if (indexes != NULL) {
    PT_Element elt = PT_ElementNew();
    int i;
    String html = STRING_EMPTY;

    StringClear(html);
    StringCat(html,
              "<html>" PROXYTRACK_COMMENT_HEADER
              DISABLE_IE_FRIENDLY_HTTP_ERROR_MESSAGES "<head>\r\n"
              "<title>ProxyTrack " PROXYTRACK_VERSION " Catalog</title>"
              "</head>\r\n" "<body>\r\n"
              "<h3>Available sites in this cache:</h3><br />" "<br />");
    StringCat(html, "<ul>\r\n");
    for(i = 0; i < indexes->index_size; i++) {
      if (indexes->index[i] != NULL
          && indexes->index[i]->slots.common.startUrl[0] != '\0') {
        const char *url = indexes->index[i]->slots.common.startUrl;

        StringCat(html, "<li>\r\n");
        StringCat(html, "<a href=\"");
        StringCat(html, url);
        StringCat(html, "\">");
        StringCat(html, url);
        StringCat(html, "</a>\r\n");
        StringCat(html, "</li>\r\n");
      }
    }
    StringCat(html, "</ul>\r\n");
    StringCat(html, "</body></html>\r\n");
    elt->size = StringLength(html);
    elt->adr = StringAcquire(&html);
    elt->statuscode = HTTP_OK;
    strcpybuff(elt->charset, "iso-8859-1");
    strcpybuff(elt->contenttype, "text/html");
    strcpybuff(elt->msg, "OK");
    StringFree(html);
    return elt;
  }
  return NULL;
}

static char *strchr_stop(char *str, char c, char stop) {
  for(; *str != 0 && *str != stop && *str != c; str++) ;
  if (*str == c)
    return str;
  return NULL;
}

char **PT_Enumerate(PT_Indexes indexes, const char *url, int subtree) {
  // should be cached!
  if (indexes != NULL && indexes->cil != NULL) {
    unsigned int urlSize;
    String list = STRING_EMPTY;
    String listindexes = STRING_EMPTY;
    String subitem = STRING_EMPTY;
    unsigned int listCount = 0;
    struct_coucal_enum en = coucal_enum_new(indexes->cil);
    coucal_item *chain;
    void *blk = NULL;
    /* Always built, because coucal does not check for a NULL table. The
       dedup below is skipped under subtree, where keys can reduce to one. */
    coucal hdupes = coucal_new(0);

    coucal_set_name(hdupes, "hdupes");
    StringClear(list);
    StringClear(listindexes);
    StringClear(subitem);
    if (strncmp(url, "http://", 7) == 0)
      url += 7;
    urlSize = (unsigned int) strlen(url);
    while((chain = coucal_enum_next(&en))) {
      long int index = (long int) chain->value.intg;

      if (urlSize == 0 || strncmp(chain->name, url, urlSize) == 0) {
        if (index >= 0 && index < indexes->index_size) {
          char *item = (char*) chain->name + urlSize;

          if (*item == '/')
            item++;
          {
            char *pos = subtree ? 0 : strchr_stop(item, '/', '?');
            unsigned int len =
              pos ? (unsigned int) (pos - item) : (unsigned int) strlen(item);
            if (len > 0 /* default document */  || *item == 0) {
              int isFolder = (item[len] == '/');

              StringClear(subitem);
              if (len > 0)
                StringMemcat(subitem, item, len);
              if (len == 0 || subtree ||
                  !coucal_exists(hdupes, StringBuff(subitem))) {
                if (len > 0)
                  StringCat(list, StringBuff(subitem));
                if (isFolder)
                  StringCat(list, "/");
                StringMemcat(list, "\0", 1); /* NULL terminated strings */
                listCount++;
                coucal_write(hdupes, StringBuff(subitem), 0);
              }
            }
          }
        } else {
          proxytrack_print_log(CRITICAL,
                               "PT_Enumerate:Corrupted central index locator");
        }
      }
    }
    StringFree(subitem);
    coucal_delete(&hdupes);
    if (listCount > 0) {
      /* One slot per URL plus the NULL that ends the array. */
      const size_t slots = (size_t) listCount + 1;
      char *nullPointer = NULL;
      char *str;
      size_t i;

      /* The array of references first, then the strings it points into. */
      for (i = 0; i < slots; i++)
        StringMemcat(listindexes, (char *) &nullPointer, sizeof(nullPointer));
      StringMemcat(listindexes, StringBuff(list), StringLength(list));
      /* ---- no reallocation beyond this point (fixed addresses) ---- */
      /* The enumeration loop appended one NUL-terminated name per count,
         in this order, so walking them fills the slots. The last stays NULL. */
      str = StringBuffRW(listindexes) + slots * sizeof(char *);
      for(i = 0; i < listCount; i++) {
        /* memcpy, because a char* buffer is not aligned for a char** store. */
        memcpy(&StringBuffRW(listindexes)[i * sizeof(char *)], &str,
               sizeof(str));
        str += strlen(str) + 1;
      }
      blk = StringAcquire(&listindexes);
    }
    StringFree(list);
    StringFree(listindexes);
    return (char **) blk;
  }
  return NULL;
}

void PT_Enumerate_Delete(char ***plist) {
  if (plist != NULL && *plist != NULL) {
    freet(*plist);
    *plist = NULL;
  }
}

static int PT_GetType(const char *filename) {
  char *dot = strrchr(filename, '.');

  if (dot != NULL) {
    if (hts_strcasecmp(dot, ".zip") == 0) {
      return PT_CACHE__NEW;
    } else if (hts_strcasecmp(dot, ".ndx") == 0 ||
               hts_strcasecmp(dot, ".dat") == 0) {
      return PT_CACHE__OLD;
    } else if (hts_strcasecmp(dot, ".arc") == 0) {
      return PT_CACHE__ARC;
    }
  }
  return PT_CACHE_UNDEFINED;
}

static PT_Index PT_LoadCache(const char *filename) {
  int type = PT_GetType(filename);

  if (type != PT_CACHE_UNDEFINED) {
    PT_Index index = calloct(sizeof(_PT_Index), 1);

    if (index != NULL) {
      index->type = type;
      index->slots.common.timestamp = (time_t) time(NULL);
      index->slots.common.startUrl[0] = '\0';
      index->slots.common.hash = coucal_new(0);
      coucal_set_name(index->slots.common.hash, "index->slots.common.hash");
      if (!_IndexFuncts[type].PT_LoadCache(index, filename)) {
        proxytrack_print_log(DEBUG,
                             "reading httrack cache (format #%d) %s : error",
                             type, filename);
        /* the loader may already hold a file handle and entries */
        PT_Index_Delete(&index);
        return NULL;
      } else {
        proxytrack_print_log(DEBUG,
                             "reading httrack cache (format #%d) %s : success",
                             type, filename);
      }
      /* default starting URL is the first hash entry */
      if (index->slots.common.startUrl[0] == '\0') {
        struct_coucal_enum en = coucal_enum_new(index->slots.common.hash);
        coucal_item *chain;

        chain = coucal_enum_next(&en);
        if (chain != NULL && strstr(chain->name, "/robots.txt") != NULL) {
          chain = coucal_enum_next(&en);
        }
        /* Drop a URL too long to fit. Empty reads as "unset" */
        if (chain != NULL &&
            !hts_url_absolute(HTS_BUF(index->slots.common.startUrl),
                              chain->name, ""))
          index->slots.common.startUrl[0] = '\0';
      }
    }
    return index;
  }
  return NULL;
}

static long int filesize(const char *filename) {
  struct stat st;

  memset(&st, 0, sizeof(st));
  if (stat(filename, &st) == 0) {
    return (long int) st.st_size;
  }
  return -1;
}

/* Return the size of an open file, or -1, and keep the read position. */
static long int stream_size(FILE *fp) {
  const long int at = ftell(fp);
  long int size;

  if (at < 0 || fseek(fp, 0, SEEK_END) != 0)
    return -1;
  size = ftell(fp);
  if (fseek(fp, at, SEEK_SET) != 0)
    return -1;
  return size;
}

/** Would reading n bytes at fp's offset stay inside a file of fileSize bytes?
    An unknown size (< 0), which a 32-bit long gives past 2 GB, is refused. **/
static hts_boolean cache_fits(FILE *fp, long int fileSize, size_t n) {
  const long int at = ftell(fp);

  if (at < 0 || fileSize < 0)
    return HTS_FALSE;
  return at <= fileSize && n <= (size_t) (fileSize - at) ? HTS_TRUE : HTS_FALSE;
}

/** Read exactly size (< INT_MAX) bytes of the open zip entry into a new
    NUL-terminated buffer, or NULL with *short_read telling a short entry from
    an allocation failure. The buffer grows with the data, so a lying size in
    X-Size or in the zip header cannot buy a large allocation. **/
static char *read_zip_entry(unzFile z, size_t size, hts_boolean *short_read) {
  char *buf = malloct(1);
  size_t got = 0, cap = 0;

  *short_read = HTS_FALSE;
  while (buf != NULL && got < size) {
    int n;

    if (got == cap) {
      const size_t step = cap < 65536 ? 65536 : cap;
      char *grown;

      cap += step < size - got ? step : size - got;
      grown = realloct(buf, cap + 1);
      if (grown == NULL) {
        freet(buf);
        return NULL;
      }
      buf = grown;
    }
    n = unzReadCurrentFile(z, buf + got, (unsigned int) (cap - got));
    if (n <= 0) {
      freet(buf);
      *short_read = HTS_TRUE;
      return NULL;
    }
    got += (size_t) n;
  }
  if (buf != NULL)
    buf[got] = '\0';
  return buf;
}

/* Make filename exist owner-only, as the archive names each URL with its
   login; the "wb" opens after it truncate the file and keep that mode.
   Returns HTS_FALSE when the file cannot be made owner-only. */
static hts_boolean PT_CreatePrivate(const char *filename) {
#ifndef _WIN32
  const int fd = open(filename, O_WRONLY | O_CREAT, 0600);
  hts_boolean ok;

  if (fd == -1)
    return HTS_FALSE;
  ok = fchmod(fd, 0600) == 0;
  close(fd);
  return ok;
#else
  (void) filename;
  return HTS_TRUE;
#endif
}

int PT_SaveCache(PT_Indexes indexes, const char *filename) {
  int type = PT_GetType(filename);

  if (type != PT_CACHE_UNDEFINED) {
    /* never write logins into a file others can read */
    if (_IndexFuncts[type].PT_SaveCache != NULL && PT_CreatePrivate(filename)) {
      int ret = _IndexFuncts[type].PT_SaveCache(indexes, filename);

      if (ret == 0) {
        /* a failure only dates the saved cache as new */
        (void) !set_filetime_time_t(filename, PT_GetTimeIndex(indexes));
        return 0;
      }
    }
  }
  return -1;
}

static int PT_EnumCache(PT_Indexes indexes,
                        int (*callback)(void *, const char *url, PT_Element),
                        void *arg) {
  if (indexes != NULL && indexes->cil != NULL) {
    struct_coucal_enum en = coucal_enum_new(indexes->cil);
    coucal_item *chain;

    while((chain = coucal_enum_next(&en))) {
      const long int index_id = (long int) chain->value.intg;
      const char *const url = chain->name;

      if (index_id >= 0 && index_id < indexes->index_size) {
        PT_Element item =
          PT_ReadCache(indexes->index[index_id], url,
                       FETCH_HEADERS | FETCH_BODY);
        if (item != NULL) {
          int ret = callback(arg, url, item);

          PT_Element_Delete(&item);
          if (ret != 0)
            return ret;
        }
      } else {
        proxytrack_print_log(CRITICAL,
                             "PT_ReadCache:Corrupted central index locator");
        return -1;
      }
    }
  }
  return 0;
}

time_t PT_Index_Timestamp(PT_Index index) {
  return index->slots.common.timestamp;
}

static int PT_IndexMerge(PT_Indexes indexes, PT_Index *pindex) {
  if (pindex != NULL && *pindex != NULL && (*pindex)->slots.common.hash != NULL
      && indexes != NULL) {
    PT_Index index = *pindex;
    struct_coucal_enum en = coucal_enum_new(index->slots.common.hash);
    coucal_item *chain;
    /* index_size counts a slot only once the array holds it, so a failed
       realloc leaves neither a phantom entry nor a dropped array */
    PT_Index *const grown = realloct(
        indexes->index, sizeof(*indexes->index) * (indexes->index_size + 1));
    int index_id;
    int nMerged = 0;

    if (grown != NULL) {
      indexes->index = grown;
      index_id = indexes->index_size++;
      indexes->index[index_id] = index;
      *pindex = NULL;
      while((chain = coucal_enum_next(&en)) != NULL) {
        const char *url = chain->name;

        if (url != NULL && url[0] != '\0') {
          intptr_t previous_index_id = 0;

          if (coucal_read(indexes->cil, url, &previous_index_id)) {
            if (previous_index_id >= 0
                && previous_index_id < indexes->index_size) {
              if (indexes->index[previous_index_id]->slots.common.timestamp > index->slots.common.timestamp)    // existing entry is newer
                continue;
            } else {
              proxytrack_print_log(CRITICAL,
                                   "PT_IndexMerge:Corrupted central index locator");
            }
          }
          coucal_write(indexes->cil, chain->name, index_id);
          nMerged++;
        }
      }
    } else {
      proxytrack_print_log(CRITICAL, "PT_IndexMerge:Memory exhausted");
    }
    return nMerged;
  }
  return -1;
}

void PT_Element_Delete(PT_Element * pentry) {
  if (pentry != NULL) {
    PT_Element entry = *pentry;

    if (entry != NULL) {
      if (entry->adr != NULL) {
        freet(entry->adr);
        entry->adr = NULL;
      }
      if (entry->headers != NULL) {
        freet(entry->headers);
        entry->headers = NULL;
      }
      if (entry->location != NULL) {
        freet(entry->location);
        entry->location = NULL;
      }
      freet(entry);
    }
    *pentry = NULL;
  }
}

/* Both consumers emit element->size bytes whatever the status code, so a
   partly-filled body would ship its uninitialised tail. */
static void PT_Element_DropBody(PT_Element entry) {
  freet(entry->adr);
  entry->adr = NULL;
}

PT_Element PT_ReadIndex(PT_Indexes indexes, const char *url, int flags) {
  if (indexes != NULL) {
    intptr_t index_id;

    if (strncmp(url, "http://", 7) == 0)
      url += 7;
    if (coucal_read(indexes->cil, url, &index_id)) {
      if (index_id >= 0 && index_id < indexes->index_size) {
        PT_Element item = PT_ReadCache(indexes->index[index_id], url, flags);

        if (item != NULL) {
          item->indexId = (int) index_id;
          return item;
        }
      } else {
        proxytrack_print_log(CRITICAL,
                             "PT_ReadCache:Corrupted central index locator");
      }
    }
  }
  return NULL;
}

hts_boolean PT_LookupIndex(PT_Indexes indexes, const char *url) {
  if (indexes != NULL) {
    intptr_t index_id;

    if (strncmp(url, "http://", 7) == 0)
      url += 7;
    if (coucal_read(indexes->cil, url, &index_id)) {
      if (index_id >= 0 && index_id < indexes->index_size) {
        return HTS_TRUE;
      } else {
        proxytrack_print_log(CRITICAL,
                             "PT_ReadCache:Corrupted central index locator");
      }
    }
  }
  return HTS_FALSE;
}

static time_t PT_GetTimeIndex(PT_Indexes indexes) {
  if (indexes != NULL && indexes->index_size > 0) {
    int i;
    time_t maxt = indexes->index[0]->slots.common.timestamp;

    for(i = 1; i < indexes->index_size; i++) {
      const time_t currt = indexes->index[i]->slots.common.timestamp;

      if (currt > maxt) {
        maxt = currt;
      }
    }
    return maxt;
  }
  return (time_t) - 1;
}

PT_Index PT_GetIndex(PT_Indexes indexes, int indexId) {
  if (indexes != NULL && indexId >= 0 && indexId < indexes->index_size) {
    return indexes->index[indexId];
  }
  return NULL;
}

PT_Element PT_ElementNew(void) {
  PT_Element r = NULL;

  if ((r = calloct(sizeof(_PT_Element), 1)) == NULL)
    return NULL;
  r->statuscode = STATUSCODE_INVALID;
  r->indexId = -1;
  return r;
}

/* ProxyTrack's htsblk_failf(): a clipped, diagnostic-only failure reason. */
#define PT_Element_failf(R, ...)                                               \
  slprintfbuff_clip((R)->msg, sizeof((R)->msg), __VA_ARGS__)

static PT_Element PT_ReadCache(PT_Index index, const char *url, int flags) {
  if (index != NULL && SAFE_INDEX(index)) {
    PT_Mutex *const lock = PT_Index_Lock(index);
    PT_Element r;

    MutexLock(lock);
    r = _IndexFuncts[index->type].PT_ReadCache(index, url, flags);
    MutexUnlock(lock);
    return r;
  }
  return NULL;
}

/* ------------------------------------------------------------ */
/* New HTTrack cache (new.zip) format                           */
/* ------------------------------------------------------------ */

/* Does c separate folders here? A POSIX name can hold a '\\'. */
static hts_boolean is_native_sep(char c) {
#ifdef _WIN32
  return HTS_IS_PATH_SEP(c);
#else
  return c == '/';
#endif
}

/* Set path to the parent of filename's hts-cache folder, separator included.
   Empty for any other folder, or when the root would not fit. */
static void index_base_path(hts_buf path, const char *filename) {
  const char *name, *dir, *end;

  path.p[0] = '\0';
  for (name = filename + strlen(filename);
       name > filename && !is_native_sep(name[-1]); name--)
    ;
  if (name == filename) {
    return;
  }
  for (dir = name - 1; dir > filename && !is_native_sep(dir[-1]); dir--)
    ;
  end = dir;
  if (!hts_skip_prefix_ci(&end, "hts-cache") || end != name - 1) {
    return;
  }
  if (dir == filename) { /* run from the mirror: "" would mean no root */
    hts_buf_cpy(path, "./");
  } else if (hts_buf_put_span(path, hts_span_between(filename, dir))) {
#ifdef _WIN32
    char *c;

    for (c = path.p; *c != '\0'; c++) {
      if (*c == '\\') {
        *c = '/';
      }
    }
#endif
  }
}

/* index_base_path() in UTF-8, as the X-Save names joined to it: a Windows
   command line gives the archive name in the ANSI code page. */
static void index_base_path_utf8(hts_buf path, const char *filename) {
#ifdef _WIN32
  WCHAR wname[CATBUFF_SIZE];
  char name[CATBUFF_SIZE];

  path.p[0] = '\0';
  if (MultiByteToWideChar(CP_ACP, 0, filename, -1, wname,
                          (int) (sizeof(wname) / sizeof(wname[0]))) > 0 &&
      WideCharToMultiByte(CP_UTF8, 0, wname, -1, name, (int) sizeof(name), NULL,
                          NULL) > 0) {
    index_base_path(path, name);
  }
#else
  index_base_path(path, filename);
#endif
}

/* Opens a file the engine saved under a UTF-8 name. Unlike FOPEN(), it never
   falls back to ANSI, which could open a look-alike name. */
static FILE *fopen_saved(const char *name) {
#ifdef _WIN32
  WCHAR wname[CATBUFF_SIZE];

  if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wname,
                          (int) (sizeof(wname) / sizeof(wname[0]))) <= 0) {
    return NULL;
  }
  return _wfopen(wname, L"rb");
#else
  return FOPEN(name, "rb");
#endif
}

/* The engine lowercases the host directory but not the key, so ignore case.
   ProxyTrack does not link strstrcase(). */
static const char *save_find_host(const char *save, const char *host) {
  const char *p;

  for (p = save; *p != '\0'; p++) {
    if (hts_starts_with_ci(p, host)) {
      return p;
    }
  }
  return NULL;
}

/* The root can be empty, so an absolute name is refused, as is a clipped
   join. dst is empty after a refusal. */
static HTS_CHECK_RESULT hts_boolean index_join_root(hts_buf dst,
                                                    const char *root,
                                                    const char *name) {
  dst.p[0] = '\0';
  if (!hts_path_is_relative_contained(name)) {
    proxytrack_print_log(WARNING,
                         "cache filename is not a contained relative name, "
                         "not serving it: %s",
                         name);
    return HTS_FALSE;
  }
  if (!hts_buf_printf(dst, "%s%s", root, name)) {
    proxytrack_print_log(WARNING,
                         "cache filename does not fit under the store root, "
                         "not serving it: %s",
                         name);
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Each caller logs why, because a later handler overwrites this message. */
static void PT_Element_refuse_save(PT_Element r, const char *save) {
  PT_Element_failf(r, "Cache filename leaving the store: %s", save);
  r->statuscode = STATUSCODE_INVALID;
}

/* Resolve save under root into dst, refusing a name that leaves it. An empty
   root leaves dst empty.
   relativeNames is set for new.zip, whose names are relative to root. */
static void PT_resolve_previous_save(hts_buf dst, const char *root,
                                     hts_boolean relativeNames,
                                     const char *save, PT_Element r,
                                     const char *url, int *fixedPath,
                                     int *safeCache) {
  int pathLen;

  if (save[0] == '\0')
    return;
  if (!hts_path_is_contained(save)) {
    /* save is opened and its bytes go to the client */
    proxytrack_print_log(WARNING,
                         "cache filename holds a \"..\" component, "
                         "not serving it: %s",
                         save);
    PT_Element_refuse_save(r, save);
    return;
  }
  pathLen = (int) strlen(root);
  /* no mirror around the store, so no file on disk to read */
  if (pathLen == 0)
    return;
  /* old (<3.40) buggy format */
  if (relativeNames ? hts_cache_save_holds_root(save, root)
                    : (pathLen > 0 && strncmp(save, root, pathLen) == 0)) {
    hts_buf_cpy(dst, save);
  }
  // relative ? (hack)
  else if (*safeCache || (save[0] != '/' // /home/foo/bar.gif
                          && (!hts_isalpha((unsigned char) save[0]) ||
                              save[1] != ':')) // c:/home/foo/bar.gif
  ) {
    if (!index_join_root(dst, root, save)) {
      PT_Element_refuse_save(r, save);
    } else {
      *safeCache = 1;
    }
  }
  // bogus format (includes buggy absolute path)
  else {
    /* guess previous path */
    if (*fixedPath == 0) {
      const char *start = jump_protocol_and_auth(url);
      const char *end = start ? strchr(start, '/') : NULL;
      int len = (int) (end - start);

      if (start != NULL && end != NULL && len > 0 && len < 128) {
        char piece[128 + 2];
        const char *where;

        (void) !hts_buf_put_span(HTS_BUF(piece),
                                 hts_span_at(start, len)); // len is capped
        if ((where = save_find_host(save, piece)) != NULL) {
          *fixedPath = (int) (where - save);
        }
      }
    }
    if (*fixedPath > 0) {
      int saveLen = (int) strlen(save);

      if (*fixedPath >= saveLen) {
        PT_Element_failf(r, "Bogus fixePath prefix for %s (prefixLen=%d)", save,
                         *fixedPath);
        r->statuscode = STATUSCODE_INVALID;
      } else if (!index_join_root(dst, root, save + *fixedPath)) {
        PT_Element_refuse_save(r, save);
      }
    } else {
      /* The host guess left no relative part of this absolute name */
      proxytrack_print_log(
          WARNING,
          "cache filename is absolute and holds no path to reduce, "
          "not serving it: %s",
          save);
      PT_Element_refuse_save(r, save);
    }
  }
}

/* Returns url without its login ("user:pass@"), built in dst when it has one.
   Index names are shown to every client, so no entry is keyed with a login. */
static const char *url_without_login(hts_buf dst, const char *url) {
  /* "ftp://host/" starts with a scheme, "ftp:pass@host/" with a user name */
  const char *const authority =
      hts_shared_link_has_authority(url) ? strstr(url, "//") + 2 : url;
  /* a '@' after the authority is no login */
  const char *const host = hts_userinfo_end(authority, "/?#\\");

  if (host == NULL)
    return url;
  hts_buf_printf_clip(dst, "%.*s%s", (int) (authority - url), url, host);
  return dst.p;
}

typedef struct index_walk_new {
  PT_Index__New index;
  hts_boolean firstSeen;
} index_walk_new;

static void index_entry_new(void *arg, const char *name, intptr_t pos) {
  index_walk_new *const walk = (index_walk_new *) arg;
  char BIGSTK key[CACHE_ENTRYNAME_SIZE];

  name = url_without_login(HTS_BUF(key), name);
  coucal_add(walk->index->hash, name, pos);
  /* First link as starting URL */
  if (!walk->firstSeen && strstr(name, "/robots.txt") == NULL) {
    /* Skip a URL too long to fit */
    if (hts_url_absolute(HTS_BUF(walk->index->startUrl), name, ""))
      walk->firstSeen = HTS_TRUE;
    else
      walk->index->startUrl[0] = '\0';
  }
}

static void index_bad_new(void *arg, const char *what, int entry) {
  (void) arg;
  fprintf(stderr, "%s #%d" LF, what, entry);
}

hts_boolean PT_LoadCache__New(PT_Index index_, const char *filename) {
  if (index_ != NULL && filename != NULL) {
    PT_Index__New index = &index_->slots.formatNew;
    unzFile zFile = index->zFile = unzOpen(filename);

    index->timestamp = file_timestamp(filename);
    MutexInit(&index->zFileLock);

    // Opened ?
    if (zFile != NULL) {
      index_walk_new walk;
      int entries;

      walk.index = index;
      walk.firstSeen = HTS_FALSE;
      index_base_path_utf8(HTS_BUF(index->path), filename);

      /* Ready directory entries */
      if (hts_cache_walk_index(zFile, index_entry_new, index_bad_new, &walk,
                               &entries) == Z_OK) {
        return HTS_TRUE;
      } else {
        coucal_delete(&index->hash);
        index = NULL;
      }
    } else {
      index = NULL;
    }
  }
  return HTS_FALSE;
}

/* Append "name: value\r\n" to *headers, doubling its *cap-byte block.
   Unlike StringCat, it drops the line on allocation failure. */
static void PT_AppendHeader(char **headers, size_t *len, size_t *cap,
                            const char *name, const char *raw) {
  char BIGSTK addr[HTS_CACHE_LINE_SIZE];
  /* the engine records each entry's address here, login included */
  const char *const value = hts_streq_ci(name, "X-Addr")
                                ? url_without_login(HTS_BUF(addr), raw)
                                : raw;
  const size_t nameLen = strlen(name);
  const size_t valueLen = strlen(value);
  const size_t need = nameLen + valueLen + sizeof(": \r\n"); /* NUL included */

  if (need > *cap - *len) {
    const size_t want = (*cap > SIZE_MAX / 2 - need) ? 0 : *cap * 2 + need;
    char *const grown = want != 0 ? realloct(*headers, want) : NULL;

    if (grown == NULL)
      return;
    *headers = grown;
    *cap = want;
  }
  memcpy(*headers + *len, name, nameLen);
  memcpy(*headers + *len + nameLen, ": ", 2);
  memcpy(*headers + *len + nameLen + 2, value, valueLen);
  memcpy(*headers + *len + nameLen + 2 + valueLen, "\r\n", 3);
  *len += nameLen + 2 + valueLen + 2;
}

typedef struct PT_HeaderSink {
  char **headers;
  size_t *len;
  size_t *cap;
} PT_HeaderSink;

/* hts_cache_read_fields() callback: pass an unknown cached line through. */
static void PT_AppendHeaderSink(void *arg, const char *name,
                                const char *value) {
  PT_HeaderSink *const sink = (PT_HeaderSink *) arg;

  PT_AppendHeader(sink->headers, sink->len, sink->cap, name, value);
}

static PT_Element PT_ReadCache__New(PT_Index index_, const char *url,
                                    int flags) {
  PT_Index__New index = (PT_Index__New) & index_->slots.formatNew;
  char location_default[HTS_URLMAXSIZE * 2];
  char previous_save[HTS_URLMAXSIZE * 2];
  char previous_save_[HTS_URLMAXSIZE * 2];
  char catbuff[CATBUFF_SIZE];
  intptr_t hash_pos;
  int hash_pos_return;
  size_t headersLen = 0, headersCap = 0;
  PT_Element r = NULL;

  if (index == NULL || index->hash == NULL || index->zFile == NULL
      || url == NULL || *url == 0)
    return NULL;
  if ((r = PT_ElementNew()) == NULL)
    return NULL;
  location_default[0] = '\0';
  previous_save[0] = previous_save_[0] = '\0';
  memset(r, 0, sizeof(_PT_Element));
  r->location = location_default;
  r->location[0] = '\0';
  if (strncmp(url, "http://", 7) == 0)
    url += 7;
  hash_pos_return = coucal_read(index->hash, url, &hash_pos);

  if (hash_pos_return) {
    if (hts_cache_seek_entry(index->zFile, hash_pos, url, url_without_login)) {
      /* Read header (Max 8KiB) */
      if (unzOpenCurrentFile(index->zFile) == Z_OK) {
        char headerBuff[8192 + 2];
        int readSizeHeader;
        int dataincache = 0;
        /* Signed, it catches a corrupt value before the size_t cast */
        LLint declared_size = 0;

        /* For BIG comments */
        headerBuff[0]
          = headerBuff[sizeof(headerBuff) - 1]
          = headerBuff[sizeof(headerBuff) - 2]
          = headerBuff[sizeof(headerBuff) - 3] = '\0';

        if ((readSizeHeader =
             unzGetLocalExtrafield(index->zFile, headerBuff,
                                   sizeof(headerBuff) - 2)) > 0) {
          PT_HeaderSink sink;
          const hts_cache_field fields[] = {
              {"X-In-Cache", HTS_CACHE_FIELD_INT, &dataincache, 0},
              {"X-Statuscode", HTS_CACHE_FIELD_INT, &r->statuscode, 0},
              {"X-StatusMessage", HTS_CACHE_FIELD_STRING, r->msg,
               sizeof(r->msg)},
              {"X-Size", HTS_CACHE_FIELD_LLINT, &declared_size, 0},
              {"Content-Type", HTS_CACHE_FIELD_STRING, r->contenttype,
               sizeof(r->contenttype)},
              {"X-Charset", HTS_CACHE_FIELD_STRING, r->charset,
               sizeof(r->charset)},
              {"Last-Modified", HTS_CACHE_FIELD_STRING, r->lastmodified,
               sizeof(r->lastmodified)},
              {"Etag", HTS_CACHE_FIELD_STRING, r->etag, sizeof(r->etag)},
              {"Location", HTS_CACHE_FIELD_STRING, r->location,
               sizeof(location_default)},
              {"Content-Disposition", HTS_CACHE_FIELD_STRING, r->cdispo,
               sizeof(r->cdispo)},
              {"X-Save", HTS_CACHE_FIELD_STRING, previous_save_,
               sizeof(previous_save_)},
              /* naming-only marker: consumed so it never reaches a reply */
              {"X-Kept", HTS_CACHE_FIELD_SKIP, NULL, 0},
          };

          sink.headers = &r->headers;
          sink.len = &headersLen;
          sink.cap = &headersCap;
          headerBuff[readSizeHeader] = '\0';
          if (!hts_cache_read_fields(
                  hts_span_at(headerBuff, (size_t) readSizeHeader), fields,
                  sizeof(fields) / sizeof(fields[0]), PT_AppendHeaderSink,
                  &sink)) {
            r->statuscode = STATUSCODE_INVALID;
            strcpybuff(r->msg, "Cache Read Error : NUL In Header");
          }

          PT_resolve_previous_save(HTS_BUF(previous_save), index->path,
                                   HTS_TRUE, previous_save_, r, url,
                                   &index->fixedPath, &index->safeCache);

          /* The 32-bit zip writer cannot store an in-cache body of INT_MAX
             or more. */
          if (declared_size < 0 ||
              (LLint) (size_t) declared_size != declared_size ||
              (dataincache && declared_size >= INT_MAX)) {
            r->statuscode = STATUSCODE_INVALID;
            strcpybuff(r->msg, "Cache Read Error : Bad Size");
          } else {
            r->size = (size_t) declared_size;
          }

          /* Complete fields */
          r->adr = NULL;
          if (r->statuscode != STATUSCODE_INVALID) {    /* Can continue */
            int ok = 0;

            // Court-circuit:
            // Peut-on stocker le fichier directement sur disque?
            if (ok) {
              if (r->msg[0] == '\0') {
                strcpybuff(r->msg, "Cache Read Error : Unexpected error");
              }
            } else {            // lire en mémoire

              if (!dataincache) {
                /* Read in memory from cache */
                if (flags & FETCH_BODY) {
                  if (!strnotempty(previous_save)) {
                    r->statuscode = STATUSCODE_INVALID;
                    strcpybuff(r->msg, "Cached file name is invalid");
                  } else if (r->size >= INT_MAX) {
                    /* Read whole into memory: htscache.c's own limit, past
                       which r->size + 1 wraps to zero on a 32-bit size_t. */
                    r->statuscode = STATUSCODE_INVALID;
                    strcpybuff(r->msg, "Cache Read Error : Bad Size");
                  } else {
                    FILE *fp = fopen_saved(
                        file_convert(HTS_BUF(catbuff), previous_save));

                    if (fp != NULL &&
                        !cache_fits(fp, stream_size(fp), r->size)) {
                      /* not a Bad Size, but refused before allocating */
                      r->statuscode = STATUSCODE_INVALID;
                      strcpybuff(r->msg, "Read error in cache disk data: "
                                         "file shorter than X-Size");
                      fclose(fp);
                    } else if (fp != NULL) {
                      r->adr = (char *) malloct(r->size + 1);
                      if (r->adr != NULL) {
                        if (r->size > 0 &&
                            !hts_fread_exact(r->adr, r->size, fp)) {
                          int last_errno = errno;

                          PT_Element_DropBody(r);
                          r->statuscode = STATUSCODE_INVALID;
                          PT_Element_failf(r,
                                           "Read error in cache disk data: %s",
                                           strerror(last_errno));
                        } else {
                          r->adr[r->size] = '\0';
                        }
                      } else {
                        r->statuscode = STATUSCODE_INVALID;
                        strcpybuff(r->msg,
                                   "Read error (memory exhausted) from cache");
                      }
                      fclose(fp);
                    } else {
                      r->statuscode = STATUSCODE_INVALID;
                      PT_Element_failf(
                          r, "Read error (can't open '%s') from cache",
                          file_convert(HTS_BUF(catbuff), previous_save));
                    }
                  }
                }
              } else {
                // read the whole entry at once
                if (flags & FETCH_BODY) {
                  hts_boolean short_read;

                  r->adr = read_zip_entry(index->zFile, r->size, &short_read);
                  if (r->adr == NULL) {
                    r->statuscode = STATUSCODE_INVALID;
                    strcpybuff(r->msg, short_read
                                           ? "Cache Read Error : Read Data, "
                                             "entry shorter than X-Size"
                                           : "Cache Memory Error");
                  }
                }
              }
            }
          }                     // si save==null, ne rien charger (juste en tête)
        } else {
          r->statuscode = STATUSCODE_INVALID;
          strcpybuff(r->msg, "Cache Read Error : Read Header Data");
        }
        unzCloseCurrentFile(index->zFile);
      } else {
        r->statuscode = STATUSCODE_INVALID;
        strcpybuff(r->msg, "Cache Read Error : Open File");
      }

    } else {
      r->statuscode = STATUSCODE_INVALID;
      strcpybuff(r->msg, "Cache Read Error : Bad Offset");
    }
  } else {
    r->statuscode = STATUSCODE_INVALID;
    strcpybuff(r->msg, "File Cache Entry Not Found");
  }
  if (r->location[0] != '\0') {
    r->location = strdupt(r->location);
  } else {
    r->location = NULL;
  }
  return r;
}

/* Bytes a writer may take from an element: a reader that could not fetch the
   body still hands back the declared size (#931). */
static size_t PT_Element_BodySize(const PT_Element element) {
  return element->adr != NULL ? element->size : 0;
}

static int PT_SaveCache__New_Fun(void *arg, const char *url, PT_Element element) {
  zipFile zFileOut = (zipFile) arg;
  const size_t body_size = PT_Element_BodySize(element);
  char headers[8192];
  size_t headersSize = 0;
  int headersDropped = 0;
  zip_fileinfo fi;
  int zErr;
  const char *url_adr = "";
  const char *url_fil = "";

  /* Fields */
  headers[0] = '\0';
  /* */
  if (!hts_cache_status_line(HTS_BUF(headers), &headersSize,
                             element->statuscode, element->msg)) {
    headersDropped++;
  }

  /* Second line MUST ALWAYS be X-In-Cache */
  ZIP_FIELD_INT_FORCE(headers, headersSize, headersDropped, "X-In-Cache", 1);
  ZIP_FIELD_INT(headers, headersSize, headersDropped, "X-StatusCode",
                element->statuscode);
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-StatusMessage",
                   element->msg);
  ZIP_FIELD_INT(headers, headersSize, headersDropped, "X-Size",
                body_size); // size
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Content-Type",
                   element->contenttype); // contenttype
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-Charset",
                   element->charset); // contenttype
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Last-Modified",
                   element->lastmodified); // last-modified
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Etag",
                   element->etag); // Etag
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Location",
                   element->location); // 'location' pour moved
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Content-Disposition",
                   element->cdispo); // Content-disposition
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-Addr",
                   url_adr); // Original address
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-Fil",
                   url_fil); // Original URI filename
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-Save",
                   ""); // Original save filename
  if (hts_cache_put_confines(
          HTS_BUF(headers), &headersSize, &headersDropped, 0,
          hts_span_of(element->headers != NULL ? element->headers : ""),
          HTS_TRUE, 0) != 0) {
    fprintf(stderr, "Headers of %s: confining line(s) kept as a stand-in" LF,
            url);
  }
  if (headersDropped != 0) {
    fprintf(stderr, "Headers of %s: %d field(s) dropped" LF, url,
            headersDropped);
  }

  /* Time */
  hts_cache_zip_date(&fi, element->lastmodified);

  /* Open file - NOTE: headers in "comment" */
  if ((zErr = zipOpenNewFileInZip(zFileOut, url, &fi,
                                  /* 
                                     Store headers in realtime in the local file directory as extra field
                                     In case of crash, we'll be able to recover the whole ZIP file by rescanning it
                                   */
                                  headers, (uInt) strlen(headers), NULL, 0, NULL,       /* comment */
                                  Z_DEFLATED, Z_DEFAULT_COMPRESSION)) != Z_OK) {
    assertf(! "zip_zipOpenNewFileInZip_failed");
  }

  /* Write data in cache */
  if (body_size != 0) {
    if ((zErr = zipWriteInFileInZip(zFileOut, element->adr, (int) body_size)) !=
        Z_OK) {
      assertf(! "zip_zipWriteInFileInZip_failed");
    }
  }

  /* Close */
  if ((zErr = zipCloseFileInZip(zFileOut)) != Z_OK) {
    assertf(! "zip_zipCloseFileInZip_failed");
  }

  /* Flush */
  if ((zErr = zipFlush(zFileOut)) != 0) {
    assertf(! "zip_zipFlush_failed");
  }

  return 0;
}

static int PT_SaveCache__New(PT_Indexes indexes, const char *filename) {
  zipFile zFileOut = zipOpen(filename, 0);

  if (zFileOut != NULL) {
    int ret = PT_EnumCache(indexes, PT_SaveCache__New_Fun, (void *) zFileOut);

    if (zipClose(zFileOut, "Created by HTTrack Website "
                           "Copier/ProxyTrack " PROXYTRACK_VERSION) != ZIP_OK &&
        ret == 0) {
      proxytrack_print_log(CRITICAL, "could not write %s", filename);
      ret = -1;
    }
    zFileOut = NULL;
    if (ret != 0)
      (void) unlink(filename);
    return ret;
  }
  return -1;
}

/* ------------------------------------------------------------ */
/* Old HTTrack cache (dat/ndx) format                           */
/* ------------------------------------------------------------ */

/* Largest field the legacy format ever carried; past it the length is
   corruption */
#define CACHE_FIELD_MAXSIZE 32768

static int cache_brstr(char *adr, hts_buf s) {
  int i;
  int off;
  char buff[256 + 4];
  const char *num = buff;
  LLint len;

  off = binput(adr, HTS_BUF_N(buff, 256 + 1), NULL);
  /* no length-prefixed value follows a field the terminating NUL stopped */
  if (adr[off] == '\0') {
    s.p[0] = '\0';
    return off;
  }
  /* An empty or non-numeric length reads as 0 */
  i = hts_scan_llint(&num, 0, CACHE_FIELD_MAXSIZE, &len) == HTS_SCAN_OK
          ? (int) len
          : 0;
  if (i > 0) {
    /* A corrupt length may pass the buffer end, so bound by what is there */
    const size_t avail = strnlen(adr + off, (size_t) i);

    (void) !hts_buf_put_span_clip(s,
                                  hts_span_at(adr + off, avail)); // cache data
    off += (int) avail;
  } else {
    s.p[0] = '\0';
  }
  return off;
}

/** Returns HTS_FALSE on a bad length, because the next fields cannot align. **/
static hts_boolean cache_rlen(FILE *fp, long int datSize, size_t *len) {
  LLint i;
  char buff[256 + 4];
  const char *num = buff;

  *len = 0;
  hts_shared_linput(fp, HTS_BUF_N(buff, 256), HTS_LINPUT_SKIP_NUL);
  if (hts_scan_llint(&num, 0, CACHE_FIELD_MAXSIZE, &i) != HTS_SCAN_OK)
    return HTS_FALSE;
  if (!cache_fits(fp, datSize, (size_t) i))
    return HTS_FALSE;
  *len = (size_t) i;
  return HTS_TRUE;
}

/** Read one length-prefixed field into s. HTS_FALSE leaves s empty and the
    stream at an unknown offset, so the caller must drop the whole record. **/
static hts_boolean cache_rstr(FILE *fp, hts_buf s, long int datSize) {
  size_t want;

  s.p[0] = '\0';
  if (!cache_rlen(fp, datSize, &want))
    return HTS_FALSE;
  if (want != 0) {
    /* store at most s.size-1 bytes, but consume all of them so the next field
       stays aligned when a cache declares more than the destination holds */
    const size_t store = want < s.size ? want : s.size - 1;

    if (!hts_fread_exact(s.p, store, fp))
      return HTS_FALSE;
    if (want > store && fseek(fp, (long) (want - store), SEEK_CUR) != 0)
      return HTS_FALSE;
    s.p[store] = '\0';
  }
  return HTS_TRUE;
}

/** Read one length-prefixed field into a fresh buffer the caller owns, NULL
    for an empty field. HTS_FALSE on a refused record, *out left NULL. **/
static hts_boolean cache_rstr_addr(FILE *fp, long int datSize, char **out) {
  size_t want;
  char *addr;

  *out = NULL;
  if (!cache_rlen(fp, datSize, &want))
    return HTS_FALSE;
  if (want == 0)
    return HTS_TRUE;
  if ((addr = malloct(want + 1)) == NULL)
    return HTS_FALSE;
  if (!hts_fread_exact(addr, want, fp)) {
    freet(addr);
    return HTS_FALSE;
  }
  addr[want] = '\0';
  *out = addr;
  return HTS_TRUE;
}

/* Allocate n+1 bytes for an n-byte cache body, rejecting a hostile/corrupt
   length that would demand an absurd allocation or wrap n+1. NULL on refuse. */
static char *cache_alloc_body(size_t n) {
  if (n >= (size_t) INT32_MAX)
    return NULL;
  return (char *) malloct(n + 1);
}

/** Read a length-prefixed decimal field. HTS_FALSE also on a non-numeric one,
    which is corruption the caller must not carry into the record. **/
static hts_boolean cache_rint(FILE *fp, long int datSize, int *i) {
  char s[256];

  *i = 0;
  if (!cache_rstr(fp, HTS_BUF(s), datSize))
    return HTS_FALSE;
  return sscanf(s, "%d", i) == 1 ? HTS_TRUE : HTS_FALSE;
}

/** Same, for a size field: a negative value is refused rather than wrapped,
    since cast to unsigned it would shrink a later body allocation. **/
static hts_boolean cache_rLLint(FILE *fp, long int datSize, unsigned long *i) {
  LLint l;
  char s[256];
  const char *num = s;

  *i = 0;
  if (!cache_rstr(fp, HTS_BUF(s), datSize))
    return HTS_FALSE;
  if (hts_scan_llint(&num, 0, INT_MAX, &l) != HTS_SCAN_OK)
    return HTS_FALSE;
  *i = (unsigned long) l;
  return HTS_TRUE;
}

static hts_boolean PT_LoadCache__Old(PT_Index index_, const char *filename) {
  if (index_ != NULL && filename != NULL) {
    char *pos = strrchr(filename, '.');
    PT_Index__Old cache = &index_->slots.formatOld;
    long int ndxSize;

    cache->filenameDat[0] = '\0';
    cache->filenameNdx[0] = '\0';
    /* Init before any early return, as readers and the destructor use it */
    MutexInit(&cache->fileLock);

    index_base_path(HTS_BUF(cache->path), filename);

    /* Index/data filenames */
    if (pos != NULL) {
      const size_t nLen = (size_t) (pos - filename);

      /* a base clipped to fit would name a different pair of files */
      if (nLen > sizeof(cache->filenameDat) - sizeof(".dat")) {
        return HTS_FALSE;
      }
      strlncatbuff(cache->filenameDat, filename, sizeof(cache->filenameDat),
                   nLen);
      strlncatbuff(cache->filenameNdx, filename, sizeof(cache->filenameNdx),
                   nLen);
      strcatbuff(cache->filenameDat, ".dat");
      strcatbuff(cache->filenameNdx, ".ndx");
    }
    ndxSize = filesize(cache->filenameNdx);
    cache->datSize = filesize(cache->filenameDat);
    cache->timestamp = file_timestamp(cache->filenameDat);
    cache->dat = fopen(cache->filenameDat, "rb");
    cache->ndx = fopen(cache->filenameNdx, "rb");
    if (cache->dat != NULL && cache->ndx != NULL && ndxSize > 0) {
      char *use = malloct((size_t) ndxSize + 1);

      /* the index is the whole file read at once: a short read refuses it */
      if (use == NULL || !hts_fread_exact(use, (size_t) ndxSize, cache->ndx)) {
        freet(use);
      } else {
        /* zeroed: the analyzer cannot tie firstline[8] to the strncmp() */
        char firstline[256] = "";
        char *a = use;

        use[ndxSize] = '\0';
        a += cache_brstr(a, HTS_BUF(firstline));
        if (strncmp(firstline, "CACHE-", 6) == 0) {     // Nouvelle version du cache
          if (strncmp(firstline, "CACHE-1.", 8) == 0) { // Version 1.1x
            cache->version = (int) (firstline[8] - '0');        // cache 1.x
            if (cache->version <= 5) {
              a += cache_brstr(a, HTS_BUF(firstline));
              strcpybuff(cache->lastmodified, firstline);
            } else {
              fclose(cache->dat);
              cache->dat = NULL;
              freet(use);
            }
          } else { // non supporté
            fclose(cache->dat);
            cache->dat = NULL;
            freet(use);
          }
          /* */
        } else {                // Vieille version du cache
          /* */
          cache->version = 0;   // cache 1.0
          strcpybuff(cache->lastmodified, firstline);
        }

        /* Create hash table for the cache (MUCH FASTER!) */
        if (use) {
          char line[HTS_URLMAXSIZE * 2];
          char key[sizeof(line)];
          char linepos[256];
          const char *name;
          int pos;
          int firstSeen = 0;

          while((a != NULL) && (a < (use + ndxSize))) {
            a = strchr(a + 1, '\n');    /* start of line */
            if (a) {
              a++;
              /* read "host/file" */
              a += binput(a, HTS_BUF_N(line, HTS_URLMAXSIZE + 1), NULL);
              a += binput(a, hts_buf_skip(HTS_BUF(line), strlen(line)), NULL);
              /* read position */
              a += binput(a, HTS_BUF_N(linepos, 200 + 1), NULL);
              /* an unparseable field must not carry the previous entry's
                 offset over, nor read the stack on the first one */
              if (sscanf(linepos, "%d", &pos) != 1)
                pos = 0;

              /* Add entry */
              name = url_without_login(HTS_BUF(key), line);
              coucal_add(cache->hash, name, pos);

              /* First link as starting URL */
              if (!firstSeen) {
                if (strstr(name, "/robots.txt") == NULL) {
                  PT_Index__Old index = cache;

                  /* dropped rather than truncated; try the next entry */
                  if (hts_url_absolute(HTS_BUF(index->startUrl), name, ""))
                    firstSeen = 1;
                  else
                    index->startUrl[0] = '\0';
                }
              }

            }
          }
          /* Not needed anymore! */
          freet(use);
          return HTS_TRUE;
        }
      }
    }
  }
  return HTS_FALSE;
}

static String DecodeUrl(const char *url) {
  int i;
  String s = STRING_EMPTY;

  StringClear(s);
  for(i = 0; url[i] != '\0'; i++) {
    if (url[i] == '+') {
      StringAddchar(s, ' ');
    } else if (url[i] == '%') {
      if (url[i + 1] == '%') {
        StringAddchar(s, '%');
        i++;
      } else if (url[i + 1] != 0 && url[i + 2] != 0) {
        char tmp[3];
        int codepoint = 0;

        tmp[0] = url[i + 1];
        tmp[1] = url[i + 2];
        tmp[2] = 0;
        if (sscanf(tmp, "%x", &codepoint) == 1) {
          StringAddchar(s, (char) codepoint);
        }
        i += 2;
      }
    } else {
      StringAddchar(s, url[i]);
    }
  }
  return s;
}

static PT_Element PT_ReadCache__Old(PT_Index index_, const char *url,
                                    int flags) {
  PT_Index__Old cache = (PT_Index__Old) & index_->slots.formatOld;
  intptr_t hash_pos;
  int hash_pos_return;
  char location_default[HTS_URLMAXSIZE * 2];
  char previous_save[HTS_URLMAXSIZE * 2];
  char previous_save_[HTS_URLMAXSIZE * 2];
  PT_Element r;
  int ok = 0;

  if (cache == NULL || cache->hash == NULL || url == NULL || *url == 0)
    return NULL;
  if ((r = PT_ElementNew()) == NULL)
    return NULL;
  location_default[0] = '\0';
  previous_save[0] = previous_save_[0] = '\0';
  memset(r, 0, sizeof(_PT_Element));
  r->location = location_default;
  r->location[0] = '\0';
  if (strncmp(url, "http://", 7) == 0)
    url += 7;
  hash_pos_return = coucal_read(cache->hash, url, &hash_pos);

  if (hash_pos_return) {
    const int pos = (int) hash_pos; /* simply */
    /* The sign flags "body on disk", and INT_MIN has no positive offset */
    const long int offset = pos == INT_MIN ? -1 : (pos > 0 ? pos : -pos);

    if (offset >= 0 && fseek(cache->dat, offset, SEEK_SET) == 0) {
      /* Importer cache1.0 */
      if (cache->version == 0) {
        OLD_htsblk old_r;

        if (hts_fread_exact(
                &old_r, sizeof(old_r),
                cache->dat)) { // lire tout (y compris statuscode etc)
          int i;
          String urlDecoded;

          r->statuscode = old_r.statuscode;
          r->size = old_r.size > 0 ? (size_t) old_r.size : 0; // taille fichier
          /* these fixed fields come straight from fread and carry no guaranteed
             NUL; terminate them before the bounded copy */
          old_r.msg[sizeof(old_r.msg) - 1] = '\0';
          old_r.contenttype[sizeof(old_r.contenttype) - 1] = '\0';
          strcpybuff(r->msg, old_r.msg);
          strcpybuff(r->contenttype, old_r.contenttype);

          /* Guess the destination filename.. this sucks, because this method is not reliable.
             Yes, the old 1.0 cache format was *that* bogus. /rx */
#define FORBIDDEN_CHAR(c) (c == '~' \
	|| c == '\\' \
	|| c == ':' \
	|| c == '*' \
	|| c == '?' \
	|| c == '\"' \
	|| c == '<' \
	|| c == '>' \
	|| c == '|' \
	|| c == '@' \
	|| ((unsigned char) c ) <= 31 \
	|| ((unsigned char) c ) == 127 \
	)
          urlDecoded = DecodeUrl(jump_protocol_and_auth(url));
          strclipbuff(previous_save_, sizeof(previous_save_),
                      StringBuff(urlDecoded));
          StringFree(urlDecoded);
          for(i = 0; previous_save_[i] != '\0' && previous_save_[i] != '?'; i++) {
            if (FORBIDDEN_CHAR(previous_save_[i])) {
              previous_save_[i] = '_';
            }
          }
          previous_save_[i] = '\0';
#undef FORBIDDEN_CHAR
          ok = 1;               /* import  ok */
        }
        /* */
        /* Cache 1.1 */
      } else {
        const long int datSize = cache->datSize;
        char check[256];
        unsigned long size_read = 0;
        unsigned long int size_ = 0;

        check[0] = '\0';
        /* the fields are consecutive, so the first one that does not read
           leaves every later one at the wrong offset: refuse the record
           rather than serve fields decoded from the wrong bytes */
        if (cache_rint(cache->dat, datSize, &r->statuscode) &&
            cache_rLLint(cache->dat, datSize, &size_) &&
            cache_rstr(cache->dat, HTS_BUF(r->msg), datSize) &&
            cache_rstr(cache->dat, HTS_BUF(r->contenttype), datSize) &&
            (cache->version < 3 ||
             cache_rstr(cache->dat, HTS_BUF(r->charset), datSize)) &&
            cache_rstr(cache->dat, HTS_BUF(r->lastmodified), datSize) &&
            cache_rstr(cache->dat, HTS_BUF(r->etag), datSize) &&
            cache_rstr(cache->dat,
                       hts_buf_at(r->location, sizeof(location_default)),
                       datSize) &&
            (cache->version < 2 ||
             cache_rstr(cache->dat, HTS_BUF(r->cdispo), datSize)) &&
            (cache->version < 4 ||
             (cache_rstr(cache->dat, HTS_BUF(previous_save_),
                         datSize) && // adr
              cache_rstr(cache->dat, HTS_BUF(previous_save_),
                         datSize) && // fil
              cache_rstr(cache->dat, HTS_BUF(previous_save_),
                         datSize))) && // save
            (cache->version < 5 ||
             cache_rstr_addr(cache->dat, datSize, &r->headers)) &&
            cache_rstr(cache->dat, HTS_BUF(check), datSize) &&
            strcmp(check, "HTS") == 0 && /* intégrité OK */
            cache_rLLint(cache->dat, datSize, &size_read)) {
          ok = 1;
        }
        /* size_read is the authoritative one when written here; without it the
           body lives in a separate file */
        r->size = ok ? (size_t) size_read : 0;
      }

      PT_resolve_previous_save(HTS_BUF(previous_save), cache->path, HTS_FALSE,
                               previous_save_, r, url, &cache->fixedPath,
                               &cache->safeCache);

      /* Read data */
      if (ok) {
        r->adr = NULL;
        if ((r->statuscode >= 0) && (r->statuscode <= 999)) {
          r->adr = NULL;
          if (pos < 0) {
            if (flags & FETCH_BODY) {
              /* plain fopen(): .dat caches are older than UTF-8 save names */
              FILE *fp = fopen(previous_save, "rb");

              if (fp != NULL) {
                /* same two bounds as a .dat-held body: the format's ceiling,
                   then the file the bytes have to come out of */
                if (r->size >= (size_t) INT_MAX ||
                    !cache_fits(fp, filesize(previous_save), r->size)) {
                  r->statuscode = STATUSCODE_INVALID;
                  strcpybuff(r->msg, "Cache Read Error : Bad Size");
                } else if ((r->adr = cache_alloc_body(r->size)) == NULL) {
                  r->statuscode = STATUSCODE_INVALID;
                  strcpybuff(r->msg,
                             "Read error (memory exhausted) from cache");
                } else if (r->size > 0 &&
                           !hts_fread_exact(r->adr, r->size, fp)) {
                  PT_Element_DropBody(r);
                  r->statuscode = STATUSCODE_INVALID;
                  strcpybuff(r->msg, "Read error in cache disk data");
                } else {
                  r->adr[r->size] = '\0';
                }
                fclose(fp);
              } else {
                r->statuscode = STATUSCODE_INVALID;
                strcpybuff(r->msg, "Previous cache file not found (2)");
              }
            }
          } else {
            // lire fichier (d'un coup)
            if (flags & FETCH_BODY) {
              /* INT_MAX caps the 32-bit size field. The .dat bound catches
                 corruption before the allocation. */
              if (r->size >= (size_t) INT_MAX ||
                  !cache_fits(cache->dat, cache->datSize, r->size)) {
                r->statuscode = STATUSCODE_INVALID;
                strcpybuff(r->msg, "Cache Read Error : Bad Size");
              } else if ((r->adr = cache_alloc_body(r->size)) == NULL) {
                r->statuscode = STATUSCODE_INVALID;
                strcpybuff(r->msg, "Cache Memory Error");
              } else if (!hts_fread_exact(r->adr, r->size, cache->dat)) {
                PT_Element_DropBody(r);
                r->statuscode = STATUSCODE_INVALID;
                strcpybuff(r->msg, "Cache Read Error : Read Data");
              } else {
                r->adr[r->size] = '\0';
              }
            }
          }
        } else {
          r->statuscode = STATUSCODE_INVALID;
          strcpybuff(r->msg, "Cache Read Error : Bad Data");
        }
      } else {                  // erreur
        r->statuscode = STATUSCODE_INVALID;
        strcpybuff(r->msg, "Cache Read Error : Read Header");
        fprintf(stderr, "Truncated or corrupt cache record for %s" LF, url);
      }
    } else {
      r->statuscode = STATUSCODE_INVALID;
      strcpybuff(r->msg, "Cache Read Error : Seek Failed");
    }
  } else {
    r->statuscode = STATUSCODE_INVALID;
    strcpybuff(r->msg, "File Cache Entry Not Found");
  }
  if (r->location[0] != '\0') {
    r->location = strdupt(r->location);
  } else {
    r->location = NULL;
  }
  return r;
}

/* ------------------------------------------------------------ */
/* Internet Archive Arc 1.0 (arc) format                        */
/* Xavier Roche (roche@httrack.com)                             */
/* Lars Clausen (lc@statsbiblioteket.dk)                        */
/* ------------------------------------------------------------ */

#define ARC_SP ' '

static const char *getArcField(const char *line, int pos) {
  int i;

  for(i = 0; line[i] != '\0' && pos > 0; i++) {
    if (line[i] == ARC_SP)
      pos--;
  }
  if (pos == 0)
    return &line[i];
  return NULL;
}

static char *copyArcField(const char *line, int npos, hts_buf dest) {
  const char *pos;

  if ((pos = getArcField(line, npos)) != NULL) {
    const char *end = pos;

    while (*end != '\0' && *end != ARC_SP)
      end++;
    /* index->line, which holds the field, is no longer than dest */
    (void) !hts_buf_put_span_clip(dest, hts_span_between(pos, end));
    return dest.p;
  }
  dest.p[0] = '\0';
  return NULL;
}

static int getArcLength(const char *line) {
  const char *pos;

  if ((pos = getArcField(line, 9)) != NULL
      || (pos = getArcField(line, 4)) != NULL
      || (pos = getArcField(line, 2)) != NULL) {
    int length;

    if (sscanf(pos, "%d", &length) == 1) {
      return length;
    }
  }
  return -1;
}

static int skipArcNl(FILE * file) {
  if (fgetc(file) == 0x0a) {
    return 0;
  }
  return -1;
}

/* Stop on the newline opening the first record: archives whose version block
   length swallowed the closing blank line leave only that one. */
static int skipArcVersionNl(FILE *file) {
  long int pos = ftell(file);

  if (pos < 0 || fgetc(file) != 0x0a) {
    return -1;
  }
  if (fgetc(file) == 0x0a) { /* the blank line, when outside the length */
    pos++;
  }
  return fseek(file, pos, SEEK_SET);
}

static int skipArcData(FILE * file, const char *line) {
  int jump = getArcLength(line);

  if (jump != -1) {
    if (fseek(file, jump, SEEK_CUR) == 0 /* && skipArcNl(file) == 0 */ ) {
      return 0;
    }
  }
  return -1;
}

static int getDigit(const char digit) {
  return (int) (digit - '0');
}

static int getDigit2(const char *const pos) {
  return getDigit(pos[0]) * 10 + getDigit(pos[1]);
}

static int getDigit4(const char *const pos) {
  return getDigit(pos[0]) * 1000 + getDigit(pos[1]) * 100 +
    getDigit(pos[2]) * 10 + getDigit(pos[3]);
}

static time_t getGMT(struct tm *tm) {
  time_t t;

  return hts_tm_filetime(tm, &t) ? t : (time_t) -1;
}

static time_t getArcTimestamp(const char *const line) {
  const char *pos;

  if ((pos = getArcField(line, 2)) != NULL) {
    int i;

    /* date == YYYYMMDDhhmmss (Greenwich Mean Time) */
    /* example: 20050405154029  */
    for(i = 0; pos[i] >= '0' && pos[i] <= '9'; i++) ;
    if (i == 14) {
      struct tm tm;

      memset(&tm, 0, sizeof(tm));
      tm.tm_year = getDigit4(pos + 0) - 1900;   /* current year minus 1900 */
      tm.tm_mon = getDigit2(pos + 4) - 1;       /* 0 – 11 */
      tm.tm_mday = getDigit2(pos + 6);  /* 1 – 31 */
      tm.tm_hour = getDigit2(pos + 8);  /* 0 – 23 */
      tm.tm_min = getDigit2(pos + 10);  /* 0 – 59 */
      tm.tm_sec = getDigit2(pos + 12);  /* 0 – 59 */
      tm.tm_isdst = 0;
      return getGMT(&tm);
    }
  }
  return (time_t) - 1;
}

/* Where the walk and the scan clip a line: a line this long may be cut. */
#define ARC_LINE_MAX ((int) sizeof(((PT_Index__Arc) NULL)->line) - 2)

/* The longest line the writer emits, which the loader reads whole. */
#define ARC_WRITE_LINE_MAX (ARC_LINE_MAX - 1)

/* The engine's longest URL, every byte escaped, leaves 1 KB for the rest. */
HTS_STATIC_ASSERT(3 * (2 * HTS_URLMAXSIZE - 1) + 1024 <= ARC_WRITE_LINE_MAX,
                  arc_line_holds_any_url);

/* Dropping NUL lets a record line carrying one be indexed and served. */
#define ARC_LINPUT (HTS_LINPUT_SKIP_NUL | HTS_LINPUT_DROP_TAIL)

/* Read a line into index->line. HTS_FALSE when it may be cut: its tail is
   dropped, never read as a line. */
static hts_boolean readArcLine(PT_Index__Arc index) {
  return hts_shared_linput(index->file,
                           HTS_BUF_N(index->line, sizeof(index->line) - 1),
                           ARC_LINPUT) < ARC_LINE_MAX;
}

/* 0 on a record line read whole, -1 on an empty or missing one, -2 on a cut
   one. */
static int readArcURLRecord(PT_Index__Arc index) {
  index->line[0] = '\0';
  if (!readArcLine(index))
    return -2;
  return index->line[0] != '\0' ? 0 : -1;
}

#define str_begins(str, sstr) ( strncmp(str, sstr, sizeof(sstr) - 1) == 0 )
static int PT_CompatibleScheme(const char *url) {
  return (str_begins(url, "http:")
          || str_begins(url, "https:")
          || str_begins(url, "ftp:")
          || str_begins(url, "file:"));
}

static hts_boolean arcPastRecordEnd(FILE *file, long int end) {
  return (end >= 0 && ftell(file) > end) ? HTS_TRUE : HTS_FALSE;
}

/* Length of the digit run filling the field at pos, or -1 for anything else. */
static int arcDigitField(const char *pos) {
  int i;

  for (i = 0; pos[i] >= '0' && pos[i] <= '9'; i++)
    ;
  return (pos[i] == '\0' || pos[i] == ARC_SP) ? i : -1;
}

/* A scheme, an address, a date, a MIME type and a length, in five fields
   (arc 1.0) or ten (arc 1.1). Trailing spaces do not count, because one of them
   is the whole difference on an otherwise ordinary line. */
static hts_boolean arcHasRecordShape(const char *line) {
  const char *pos;
  int fields = 1;
  int last;
  int i;

  if (!hts_isalpha((unsigned char) line[0]))
    return HTS_FALSE;
  for (i = 0; line[i] != ':'; i++) {
    if (!hts_isalnum((unsigned char) line[i]) && line[i] != '+' &&
        line[i] != '-' && line[i] != '.')
      return HTS_FALSE;
  }
  if (line[i + 1] == '\0' || line[i + 1] == ARC_SP)
    return HTS_FALSE;
  for (last = i; line[i] != '\0'; i++) {
    if (line[i] != ARC_SP)
      last = i;
  }
  for (i = 0; i < last; i++) {
    if (line[i] == ARC_SP)
      fields++;
  }
  if (fields != 5 && fields != 10)
    return HTS_FALSE;
  pos = getArcField(line, fields - 1);
  return (pos != NULL && arcDigitField(pos) > 0) ? HTS_TRUE : HTS_FALSE;
}

/* Accepts every record PT_LoadCache__Arc indexes, plus unserved ones such as
   Heritrix "dns:", because they still bound their neighbour. */
static hts_boolean arcIsRecordLine(const char *line) {
  if (PT_CompatibleScheme(line) && getArcLength(line) >= 0)
    return HTS_TRUE;
  return arcHasRecordShape(line);
}

/* Could this raw span open a record line? Every one names a scheme, so the
   first field has to reach a ':' through scheme characters alone, and that
   turns away almost every line of an archived page before it is copied. */
static hts_boolean arcMayOpenRecord(hts_span raw) {
  size_t i;

  for (i = 0; i < raw.len && hts_shared_linput_drops(raw.p[i], ARC_LINPUT); i++)
    ;
  if (i == raw.len || !hts_isalpha((unsigned char) raw.p[i]))
    return HTS_FALSE;
  for (; i < raw.len; i++) {
    const char c = raw.p[i];

    if (c == ':')
      return HTS_TRUE;
    if (hts_shared_linput_drops(c, ARC_LINPUT))
      continue;
    if (!hts_isalnum((unsigned char) c) && c != '+' && c != '-' && c != '.')
      return HTS_FALSE;
  }
  return HTS_FALSE;
}

/* Append what hts_shared_linput() would have kept of raw, clipped to
   line.size - 1, which must be hts_shared_linput's cap. */
static size_t arcAppendLine(hts_buf line, size_t len, hts_span raw) {
  size_t i;

  for (i = 0; i < raw.len && len < line.size - 1; i++) {
    if (!hts_shared_linput_drops(raw.p[i], ARC_LINPUT))
      line.p[len++] = raw.p[i];
  }
  line.p[len] = '\0';
  return len;
}

/* A line counts by where it starts. Reading forward keeps small records from
   being read many times over. */
static hts_boolean arcDataHoldsARecord(PT_Index__Arc index, long int from,
                                       long int to) {
  char buffer[32768];
  /* zeroed: the analyzer does not see arcAppendLine() write through hts_buf */
  char line[ARC_LINE_MAX + 1] = "";
  long int base = from; /* offset buffer[0] was read from */
  size_t lineLen = 0;

  while (base < to) {
    const long int left = to - base;
    size_t want =
        (left < (long int) sizeof(buffer)) ? (size_t) left : sizeof(buffer);
    const size_t got = fread(buffer, 1, want, index->file);
    size_t i = 0;

    while (i < got) {
      char *const nl = (char *) memchr(&buffer[i], 0x0a, got - i);
      const size_t chunk = (nl != NULL) ? (size_t) (nl - &buffer[i]) : got - i;

      if (lineLen == 0 && nl != NULL) {
        /* the whole line is in the buffer, so weigh it before copying it out */
        const hts_span raw = hts_span_at(&buffer[i], chunk);

        if (arcMayOpenRecord(raw)) {
          (void) arcAppendLine(HTS_BUF(line), 0, raw);
          if (arcIsRecordLine(line))
            return HTS_TRUE;
        }
      } else {
        lineLen = arcAppendLine(HTS_BUF(line), lineLen,
                                hts_span_at(&buffer[i], chunk));
        if (nl != NULL && arcMayOpenRecord(hts_span_at(line, lineLen)) &&
            arcIsRecordLine(line))
          return HTS_TRUE;
      }
      i += chunk;
      if (nl == NULL)
        break;
      i++;
      lineLen = 0;
    }
    base += (long int) got;
    if (got < want) /* short read: end of file */
      break;
  }
  /* Check the data's last line, which ends at the separator */
  if (lineLen != 0 && arcMayOpenRecord(hts_span_at(line, lineLen)))
    return arcIsRecordLine(line);
  return HTS_FALSE;
}

hts_boolean PT_LoadCache__Arc(PT_Index index_, const char *filename) {
  if (index_ != NULL && filename != NULL) {
    PT_Index__Arc index = &index_->slots.formatArc;

    index->timestamp = file_timestamp(filename);
    MutexInit(&index->fileLock);
    index->file = fopen(filename, "rb");

    // Opened ?
    if (index->file != NULL) {
      coucal hashtable = index->hash;

      /* past LONG_MAX a 32-bit ftell cannot answer; keep serving the records
         it can still reach, with the bound no longer constraining */
      if (fseek(index->file, 0, SEEK_END) != 0 ||
          (index->fileSize = ftell(index->file)) < 0) {
        index->fileSize = LONG_MAX;
      }
      rewind(index->file);
      if (readArcURLRecord(index) == 0) {
        int entries = 0;

        /* Read first line */
        if (strncmp(index->line, "filedesc://", sizeof("filedesc://") - 1) != 0) {
          fprintf(stderr, "Unexpected bad signature #%s" LF, index->line);
          fclose(index->file);
          index->file = NULL;
          return HTS_FALSE;
        }
        /* Timestamp */
        index->timestamp = getArcTimestamp(index->line);
        /* Skip the version block, leaving the record loop its own separator */
        if (skipArcData(index->file, index->line) != 0 ||
            skipArcVersionNl(index->file) != 0) {
          fprintf(stderr, "Unexpected bad data offset size first entry" LF);
          fclose(index->file);
          index->file = NULL;
          return HTS_FALSE;
        }
        /* Read all meta-entries (not data) */
        while(!feof(index->file)) {
          unsigned long int fpos = ftell(index->file);
          int got = -1;

          if (skipArcNl(index->file) == 0 &&
              (got = readArcURLRecord(index)) == 0) {
            int length = getArcLength(index->line);

            if (length >= 0) {
              const hts_buf fn =
                  HTS_BUF_N(index->filenameIndexBuff,
                            sizeof(index->filenameIndexBuff) - 1);
              const char *filenameIndex = copyArcField(index->line, 0, fn);
              char key[sizeof(index->filenameIndexBuff)];

              if (strncmp(filenameIndex, "http://", 7) == 0) {
                filenameIndex += 7;
              }
              filenameIndex = url_without_login(HTS_BUF(key), filenameIndex);
              if (*filenameIndex != 0) {
                const long int dataStart = ftell(index->file);
                long int dataEnd;

                /* the declared length is untrusted, so it stands alone here */
                if (dataStart < 0 || length > LONG_MAX - dataStart) {
                  fprintf(stderr,
                          "Corrupted cache data entry #%d (truncated file?), aborting read"
                          LF, (int) entries);
                  break;
                }
                dataEnd = dataStart + length;
                if (arcDataHoldsARecord(index, dataStart, dataEnd)) {
                  fprintf(stderr,
                          "Cache data entry #%d reaches into the next record,"
                          " skipped" LF,
                          (int) entries);
                  /* Skip only this record and resume at its end */
                  if (fseek(index->file, dataEnd, SEEK_SET) != 0)
                    break;
                  continue;
                }
                if (fseek(index->file, dataEnd, SEEK_SET) != 0) {
                  fprintf(stderr,
                          "Corrupted cache data entry #%d (truncated file?), "
                          "aborting read" LF,
                          (int) entries);
                  break;
                }
                /*fprintf(stdout, "adding %s [%d]\n", filenameIndex, (int)fpos); */
                if (PT_CompatibleScheme(index->filenameIndexBuff)) {
                  coucal_add(hashtable, filenameIndex, fpos);  /* position of meta-data */
                  entries++;
                }
              } else {
                fprintf(stderr, "Corrupted cache meta entry #%d" LF,
                        (int) entries);
              }
            } else {
              fprintf(stderr,
                      "Corrupted cache meta entry #%d, aborting read" LF,
                      (int) entries);
              break;
            }
          } else {
            if (got == -2)
              fprintf(stderr,
                      "Cache meta entry #%d is too long, aborting read" LF,
                      (int) entries);
            break;
          }
        }

        /* OK */
        return HTS_TRUE;
      } else {
        fprintf(stderr, "Bad file (empty ?)" LF);
      }
    } else {
      fprintf(stderr, "Unable to open file" LF);
      index = NULL;
    }
  } else {
    fprintf(stderr, "Bad arguments" LF);
  }
  return HTS_FALSE;
}

static PT_Element PT_ReadCache__Arc(PT_Index index_, const char *url,
                                    int flags) {
  PT_Index__Arc index = (PT_Index__Arc) & index_->slots.formatArc;
  char location_default[HTS_URLMAXSIZE * 2];
  intptr_t hash_pos;
  int hash_pos_return;
  size_t headersLen = 0, headersCap = 0;
  PT_Element r = NULL;

  if (index == NULL || index->hash == NULL || url == NULL || *url == 0)
    return NULL;
  if ((r = PT_ElementNew()) == NULL)
    return NULL;
  location_default[0] = '\0';
  memset(r, 0, sizeof(_PT_Element));
  r->location = location_default;
  r->location[0] = '\0';
  if (strncmp(url, "http://", 7) == 0)
    url += 7;
  hash_pos_return = coucal_read(index->hash, url, &hash_pos);

  if (hash_pos_return) {
    if (fseek(index->file, (long) hash_pos, SEEK_SET) == 0) {
      if (skipArcNl(index->file) == 0 && readArcURLRecord(index) == 0) {
        long int fposMeta = ftell(index->file);
        int dataLength = getArcLength(index->line);
        /* a line reaching past this belongs to the record stored after it */
        const long int fposEnd = dataLength >= 0 ? fposMeta + dataLength : -1;
        const char *pos;
        LLint declaredLength = 0;
        /* a full line: the charset may lie beyond r->contenttype's size */
        char contentType[sizeof(index->line)] = "";
        const hts_cache_field fields[] = {
            {"Content-Length", HTS_CACHE_FIELD_LLINT, &declaredLength, 0},
            {"Content-Type", HTS_CACHE_FIELD_STRING, contentType,
             sizeof(contentType)},
            {"Last-Modified", HTS_CACHE_FIELD_STRING, r->lastmodified,
             sizeof(r->lastmodified)},
            {"Etag", HTS_CACHE_FIELD_STRING, r->etag, sizeof(r->etag)},
            {"Location", HTS_CACHE_FIELD_STRING, r->location,
             sizeof(location_default)},
            {"Content-Disposition", HTS_CACHE_FIELD_STRING, r->cdispo,
             sizeof(r->cdispo)},
        };

        /* Read HTTP headers */
        /* HTTP/1.1 404 Not Found */
        if (readArcLine(index) && index->line[0] != '\0' &&
            !arcPastRecordEnd(index->file, fposEnd)) {
          if ((pos = getArcField(index->line, 1)) != NULL) {
            if (sscanf(pos, "%d", &r->statuscode) != 1) {
              r->statuscode = STATUSCODE_INVALID;
            }
          }
          if ((pos = getArcField(index->line, 2)) != NULL) {
            r->msg[0] = '\0';
            strncatbuff(r->msg, pos, sizeof(r->msg) - 1);
          }
          for (;;) {
            const hts_boolean whole = readArcLine(index);
            char *const line = index->line;
            char *value = strchr(line, ':');

            if (line[0] == '\0' || arcPastRecordEnd(index->file, fposEnd))
              break;
            if (whole && value != NULL) {
              *value = '\0';
              for(value++; *value == ' ' || *value == '\t'; value++) ;
              if (!hts_cache_store_field(fields,
                                         sizeof(fields) / sizeof(fields[0]),
                                         line, value) &&
                  line[0] != '\0') {
                PT_AppendHeader(&r->headers, &headersLen, &headersCap, line,
                                value);
              }
            }
          }

          /* size_t is 32 bits on some targets, so narrow only what fits */
          r->size = declaredLength > 0 && (uint64_t) declaredLength <= SIZE_MAX
                        ? (size_t) declaredLength
                        : 0;

          /* keep the record's charset, as X-Charset does in a zip cache */
          if (contentType[0] != '\0') {
            char *pos = strchr(contentType, ';');
            char charset[sizeof(r->charset)];

            /* one token, as replies quote it, and none if too long */
            if (hts_header_param(contentType, ";", "charset",
                                 HTS_SIZED(charset))) {
              const char *const c = charset + strspn(charset, HTS_SPACES);

              (void) strclipbuff(r->charset, sizeof(r->charset), c);
              r->charset[strcspn(r->charset, HTS_SPACES)] = '\0';
              /* a reply prints it in quotes, so only token bytes may stay */
              if (r->charset[strspn(r->charset, "abcdefghijklmnopqrstuvwxyz"
                                                "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                "0123456789!#$%&'*+-.^_`|~")] !=
                  '\0') {
                r->charset[0] = '\0';
              }
            }
            if (pos != NULL) {
              *pos = 0;
              if ((pos = strchr(contentType, ' ')) != NULL) {
                *pos = 0;
              }
            }
            (void) strclipbuff(r->contenttype, sizeof(r->contenttype),
                               contentType);
          }

          /* Read data */
          if (r->statuscode != STATUSCODE_INVALID) {    /* Can continue */
            if (flags & FETCH_BODY) {
              long int fposCurrent = ftell(index->file);
              long int metaSize = fposCurrent - fposMeta;
              LLint fetchSize = declaredLength;

              if (fetchSize <= 0) {
                fetchSize = dataLength - metaSize;
              }
              /* the declared body may exceed the archive we allocate it from */
              if (fetchSize < 0 || fetchSize > dataLength - metaSize ||
                  fetchSize > index->fileSize - fposCurrent) {
                r->statuscode = STATUSCODE_INVALID;
                strcpybuff(r->msg, "Cache Read Error : Truncated Data");
              }
              r->size = 0;
              if (r->statuscode != STATUSCODE_INVALID) {
                r->adr = (char *) malloct((size_t) fetchSize);
                if (r->adr != NULL) {
                  if (fetchSize > 0 &&
                      (r->size = fread(r->adr, 1, (size_t) fetchSize,
                                       index->file)) != (size_t) fetchSize) {
                    int last_errno = errno;

                    r->statuscode = STATUSCODE_INVALID;
                    PT_Element_failf(r, "Read error in cache disk data: %s",
                                     strerror(last_errno));
                  }
                } else {
                  r->statuscode = STATUSCODE_INVALID;
                  strcpybuff(r->msg,
                             "Read error (memory exhausted) from cache");
                }
              }
            }
          }

        } else {
          r->statuscode = STATUSCODE_INVALID;
          strcpybuff(r->msg, "Cache Read Error : Read Header Error");
        }

      } else {
        r->statuscode = STATUSCODE_INVALID;
        strcpybuff(r->msg, "Cache Read Error : Read Header Error");
      }
    } else {
      r->statuscode = STATUSCODE_INVALID;
      strcpybuff(r->msg, "Cache Read Error : Seek Error");
    }

  } else {
    r->statuscode = STATUSCODE_INVALID;
    strcpybuff(r->msg, "File Cache Entry Not Found");
  }
  if (r->location[0] != '\0') {
    r->location = strdupt(r->location);
  } else {
    r->location = NULL;
  }
  return r;
}

typedef struct PT_SaveCache__Arc_t {
  PT_Indexes indexes;
  FILE *fp;
  time_t t;
  char filename[64];
  struct tm buff;
  char headers[8192];
  char md5[32 + 2];
} PT_SaveCache__Arc_t;

/* Append src to an .arc header block of capacity headers.size, clipping what
   does not fit: the values come from a cache entry, so shortening beats
   dropping it. HTS_FALSE when it had to clip. */
static hts_boolean arc_headers_cat(hts_buf headers, const char *src) {
  const size_t used = strlen(headers.p);
  const size_t left = used < headers.size - 1 ? headers.size - used - 1 : 0;

  if (left != 0) {
    strlncatbuff(headers.p, src, headers.size, left);
  }
  return strlen(src) <= left ? HTS_TRUE : HTS_FALSE;
}

/* Copies src into field as one URL-record field, blanks and control bytes as
   %XX. Returns HTS_FALSE, field empty, when the whole value does not fit. */
static hts_boolean arc_field_cpy(hts_buf field, const char *src) {
  static const char hex[] = "0123456789ABCDEF";
  size_t len = 0;

  for (; *src != '\0'; src++) {
    const unsigned char c = (unsigned char) *src;
    const size_t need = (c <= ARC_SP || c == 0x7f) ? 3 : 1;

    /* one byte stays free for the terminator */
    if (need >= field.size - len) {
      field.p[0] = '\0';
      return HTS_FALSE;
    }
    if (need == 3) {
      field.p[len++] = '%';
      field.p[len++] = hex[c >> 4];
      field.p[len++] = hex[c & 15];
    } else {
      field.p[len++] = (char) c;
    }
  }
  field.p[len] = '\0';
  return HTS_TRUE;
}

static int PT_SaveCache__Arc_Fun(void *arg, const char *url, PT_Element element) {
  PT_SaveCache__Arc_t *st = (PT_SaveCache__Arc_t *) arg;
  FILE *const fp = st->fp;
  const size_t body_size = PT_Element_BodySize(element);
  struct tm *tm = convert_time_rfc822(&st->buff, element->lastmodified);
  struct tm unknown_date;
  /* the two strcatbuff calls closing the block rely on these 4 bytes */
  const hts_buf room = HTS_BUF_N(st->headers, sizeof(st->headers) - 4);
  char uri[ARC_WRITE_LINE_MAX + 1], mime[3 * sizeof(element->contenttype)];
  char location[ARC_WRITE_LINE_MAX + 1], line[ARC_WRITE_LINE_MAX + 1];
  const hts_boolean typed = hts_mime_declared(element->contenttype);
  const hts_boolean charset = typed && element->charset[0] != '\0';
  hts_boolean fit;
  int size_headers;

  if (body_size != element->size) {
    fprintf(stderr, "Entry %s stored without its %lu-byte body" LF, url,
            (unsigned long) element->size);
  }

  /* a cached entry with no parseable Last-Modified must not take the writer
     down; the epoch is the conventional "date unknown" */
  if (tm == NULL) {
    memset(&unknown_date, 0, sizeof(unknown_date));
    unknown_date.tm_year = 70;
    unknown_date.tm_mday = 1;
    tm = &unknown_date;
  }

  fit = hts_buf_printf(
      room,
      "HTTP/1.0 %d %s"
      "\r\n"
      "X-Server: ProxyTrack " PROXYTRACK_VERSION "\r\n"
      "%s%s%s%s%s%s"
      "Last-modified: %s"
      "\r\n"
      "Content-length: %d"
      "\r\n",
      element->statuscode, element->msg,
      /**/ (typed ? "Content-type: " : ""), (typed ? element->contenttype : ""),
      (charset ? "; charset=\"" : ""), (charset ? element->charset : ""),
      (charset ? "\"" : ""), (typed ? "\r\n" : ""),
      /**/ element->lastmodified, (int) body_size);
  if (element->location != NULL && element->location[0] != '\0') {
    if (!arc_headers_cat(room, "Location: ") ||
        !arc_headers_cat(room, element->location) ||
        !arc_headers_cat(room, "\r\n")) {
      fit = HTS_FALSE;
    }
  }
  if (element->headers != NULL && !arc_headers_cat(room, element->headers)) {
    fit = HTS_FALSE;
  }
  /* a clip landing mid-line must still end it, or the body reads as a header */
  if (hts_lastchar(st->headers) != '\n') {
    strcatbuff(st->headers, "\r\n");
  }
  strcatbuff(st->headers, "\r\n");
  size_headers = (int) strlen(st->headers);
  if (!fit) {
    fprintf(stderr, "Headers of %s clipped to %d bytes" LF, url, size_headers);
  }

  /* doc == <nl><URL-record><nl><network_doc> */

  /* Format: URL IP date mime result checksum location offset filename length */
  if (body_size != 0) {
    domd5mem(hts_span_at(element->adr, body_size), HTS_BUF(st->md5), HTS_TRUE);
  } else {
    strcpybuff(st->md5, "-");
  }
  /* the loader counts fields to the length, and refuses a line it cuts */
  if (element->location == NULL || element->location[0] == '\0' ||
      !arc_field_cpy(HTS_BUF(location), element->location)) {
    strcpybuff(location, "-");
  }
  fit = arc_field_cpy(HTS_BUF(uri), url) &&
        arc_field_cpy(HTS_BUF(mime), typed ? element->contenttype : "no-type");
  while (fit &&
         !hts_buf_printf(
             HTS_BUF(line),
             "%s%s %s %04d%02d%02d%02d%02d%02d %s %d %s %s %ld %s %ld",
             (hts_shared_link_has_authority(url) ? "" : "http://"), uri,
             "0.0.0.0", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
             tm->tm_hour, tm->tm_min, tm->tm_sec, mime, element->statuscode,
             st->md5, location, (long int) ftell(fp), st->filename,
             (long int) (size_headers + body_size))) {
    /* drop the Location first, as the header block carries it as well */
    fit = strcmp(location, "-") != 0;
    strcpybuff(location, "-");
  }
  if (!fit) {
    /* the loader could not read any line naming this entry in full */
    fprintf(stderr, "Entry %s does not fit an .arc record line, skipped" LF,
            url);
    return 0;
  }
  /* nl, URL-record, nl */
  fprintf(fp, "\n%s\n", line);
  /* network_doc */
  if (!hts_fwrite_exact(st->headers, size_headers, fp) ||
      (body_size != 0 && !hts_fwrite_exact(element->adr, body_size, fp))) {
    return 1;                   /* Error */
  }

  return 0;
}

static int PT_SaveCache__Arc(PT_Indexes indexes, const char *filename) {
  FILE *fp = fopen(filename, "wb");

  if (fp != NULL) {
    PT_SaveCache__Arc_t st;
    int ret;
    time_t t = PT_GetTimeIndex(indexes);
    struct tm tm = PT_GetTime(t);

    /* version-2-block ==
       filedesc://<path><sp><ip_address><sp><date><sp>text/plain<sp>200<sp>-<sp>-<sp>0<sp><filename><sp><length><nl>
       2<sp><reserved><sp><origin-code><nl>
       URL<sp>IP-address<sp>Archive-date<sp>Content-type<sp>Result-code<sp>Checksum<sp>Location<sp> Offset<sp>Filename<sp>Archive-length<nl>
       <nl> */
    const char *prefix = "2 0 HTTrack Website Copier"
                         "\n"
                         "URL IP-address Archive-Date Content-Type Result-code "
                         "Checksum Location Offset Filename Archive-length"
                         "\n";
    hts_buf_printf_clip(HTS_BUF(st.filename), "httrack_%d.arc", (int) t);
    fprintf(fp,
            "filedesc://%s 0.0.0.0 %04d%02d%02d%02d%02d%02d text/plain 200 - - 0 %s %d"
            "\n" "%s", st.filename, tm.tm_year + 1900, tm.tm_mon + 1,
            tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, st.filename,
            (int) strlen(prefix), prefix);
    /* the blank line closing the version block is a separator, outside the
       declared length */
    fputc('\n', fp);
    st.fp = fp;
    st.indexes = indexes;
    st.t = t;
    ret = PT_EnumCache(indexes, PT_SaveCache__Arc_Fun, (void *) &st);
    fclose(fp);
    if (ret != 0)
      (void) unlink(filename);
    return ret;
  }
  return -1;
}
