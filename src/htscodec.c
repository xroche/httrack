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

Ethical use: we kindly ask that you NOT use this software to harvest email
addresses or to collect any other private information about people. Doing so
would dishonor our work and waste the many hours we have spent on it.

Please visit our Website: http://www.httrack.com
*/

/* ------------------------------------------------------------ */
/* File: HTTP content codings (gzip/deflate, brotli, zstd)      */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsbase.h"
#include "htscore.h"
#include "htsckd.h"
#include "htscodec.h"
#include "htsio.h"
#include "htszlib.h"

#include <limits.h>

#if HTS_USEBROTLI
#include <brotli/decode.h>
#endif

#if HTS_USEZSTD
#include <zstd.h>
/* 8 MB, the window an HTTP zstd decoder must honor (RFC 9659); libzstd
   defaults to 128 MB. */
#define HTS_ZSTD_WINDOWLOG_MAX 23
#endif

/* Decoded-size ratio cap: deflate tops out at 1032x, but brotli and zstd
   reach a million to one. */
#define HTS_CODEC_MAX_RATIO 4096
#define HTS_CODEC_MIN_MAXOUT (1024 * 1024)
/* A transfer coding over a content coding: compressed data barely shrinks
   twice, and the next decoder's work follows this layer's output. */
#define HTS_CODEC_LAYER_MAX_RATIO 4
#define HTS_CODEC_LAYER_MIN_MAXOUT (64 * 1024)

LLint hts_codec_maxout(LLint in_size) {
  LLint maxout;

  if (in_size <= 0 || in_size > INT_MAX / HTS_CODEC_MAX_RATIO)
    maxout = INT_MAX;
  else
    maxout = in_size * HTS_CODEC_MAX_RATIO;
  if (maxout < HTS_CODEC_MIN_MAXOUT)
    maxout = HTS_CODEC_MIN_MAXOUT;
  return maxout;
}

LLint hts_codec_budget(LLint in_size, LLint cap) {
  const LLint maxout = hts_codec_maxout(in_size);

  return (cap > 0 && cap < maxout) ? cap : maxout;
}

LLint hts_codec_layer_budget(LLint in_size, LLint cap) {
  LLint maxout;

  if (in_size > INT_MAX / HTS_CODEC_LAYER_MAX_RATIO)
    maxout = INT_MAX;
  else
    maxout = in_size * HTS_CODEC_LAYER_MAX_RATIO;
  if (maxout < HTS_CODEC_LAYER_MIN_MAXOUT)
    maxout = HTS_CODEC_LAYER_MIN_MAXOUT;
  return (cap > 0 && cap < maxout) ? cap : maxout;
}

hts_boolean hts_codec_cap_binds(LLint in_size, LLint cap) {
  return (cap > 0 && cap < hts_codec_maxout(in_size)) ? HTS_TRUE : HTS_FALSE;
}

/* Every content coding whose name we know, spelled as we store it. */
static const struct {
  const char *name;
  hts_codec codec;
} codings[] = {
    {"gzip", HTS_CODEC_DEFLATE},
    {"x-gzip", HTS_CODEC_DEFLATE},
    {"deflate", HTS_CODEC_DEFLATE},
    {"x-deflate", HTS_CODEC_DEFLATE},
    {"br", HTS_USEBROTLI ? HTS_CODEC_BROTLI : HTS_CODEC_UNSUPPORTED},
    {"zstd", HTS_USEZSTD ? HTS_CODEC_ZSTD : HTS_CODEC_UNSUPPORTED},
    /* LZW: never advertised, no decoder here */
    {"compress", HTS_CODEC_UNSUPPORTED},
    {"x-compress", HTS_CODEC_UNSUPPORTED},
};

/* Between two words of a Content-Encoding value: the list's commas, blanks,
   and the ';' of a parameter. */
#define HTS_CODING_SEPS ",;" HTS_REALSPACES

/* Consume *rest up to and including its next word that names a coding, and
   return our spelling of it, its codec in *codec; NULL when none is left. */
static const char *codec_next(hts_span *rest, hts_codec *codec) {
  for (;;) {
    hts_span word;
    size_t i;

    *rest = hts_span_trim(*rest, HTS_CODING_SEPS, "");
    word = hts_span_take_until(rest, HTS_CODING_SEPS);
    if (hts_span_empty(word))
      return NULL;
    for (i = 0; i < sizeof(codings) / sizeof(codings[0]); i++) {
      if (hts_span_eq_ci(word, hts_span_of(codings[i].name))) {
        *codec = codings[i].codec;
        return codings[i].name;
      }
    }
    /* identity, or junk such as a charset: the plain body must survive it */
  }
}

hts_codec hts_codec_parse(const char *encoding) {
  hts_span rest = hts_span_of(encoding);
  hts_codec codec = HTS_CODEC_IDENTITY;
  hts_codec layer;

  /* RFC 9110 8.4 lists every coding applied, and we undo only one */
  while (codec_next(&rest, &layer) != NULL)
    codec = codec == HTS_CODEC_IDENTITY ? layer : HTS_CODEC_UNSUPPORTED;
  return codec;
}

void hts_codec_list_add(hts_buf list, const char *value) {
  const char *names[2] = {NULL, NULL};
  size_t n = 0;
  hts_span rest = hts_span_of(list.p);
  hts_codec codec;
  const char *name;

  while (n < 2 && (name = codec_next(&rest, &codec)) != NULL)
    names[n++] = name;
  rest = hts_span_of(value);
  while (n < 2 && (name = codec_next(&rest, &codec)) != NULL)
    names[n++] = name;
  hts_buf_cpy(list, n != 0 ? names[0] : "");
  if (n == 2) {
    hts_buf_cat(list, ", ");
    hts_buf_cat(list, names[1]);
  }
}

#if HTS_USEBROTLI
#define HTS_AE_BROTLI ", br"
#else
#define HTS_AE_BROTLI ""
#endif
#if HTS_USEZSTD
#define HTS_AE_ZSTD ", zstd"
#else
#define HTS_AE_ZSTD ""
#endif

const char *hts_acceptencoding(hts_boolean compressible, hts_boolean secure) {
  if (!compressible)
    return "identity";
  /* br and zstd over TLS only, as browsers do: a cleartext intermediary that
     rewrites a coding it can not read would corrupt the mirror. */
  if (secure)
    return "gzip, deflate" HTS_AE_BROTLI HTS_AE_ZSTD ", identity;q=0.9";
  return "gzip, deflate, identity;q=0.9";
}

hts_boolean hts_codec_is_archive_ext(hts_codec codec, hts_span ext) {
  static const char *const gz[] = {HTS_SPAN_WORDS("gz", "tgz")};
  static const char *const br[] = {HTS_SPAN_WORDS("br")};
  static const char *const zst[] = {HTS_SPAN_WORDS("zst", "tzst")};

  switch (codec) {
  case HTS_CODEC_DEFLATE:
    return hts_span_index_ci(ext, gz) >= 0;
  case HTS_CODEC_BROTLI:
    return hts_span_index_ci(ext, br) >= 0;
  case HTS_CODEC_ZSTD:
    return hts_span_index_ci(ext, zst) >= 0;
  default:
    return HTS_FALSE;
  }
}

#if HTS_USEBROTLI || HTS_USEZSTD
/* Append produced bytes to out and advance *total. Return HTS_FALSE on a short
   write (errno in *io_errno), or past the budget without writing them. */
static hts_boolean codec_sink(FILE *out, const void *buf, size_t produced,
                              LLint *total, LLint maxout, int *io_errno) {
  if (produced == 0)
    return HTS_TRUE;
  *total += (LLint) produced;
  if (*total > maxout)
    return HTS_FALSE;
  if (hts_fwrite_exact(buf, produced, out))
    return HTS_TRUE;
  *io_errno = errno;
  return HTS_FALSE;
}
#endif

#if HTS_USEBROTLI
static int codec_unpack_brotli(FILE *in, FILE *out, LLint maxout,
                               int *io_errno) {
  BrotliDecoderState *const state =
      BrotliDecoderCreateInstance(NULL, NULL, NULL);
  hts_boolean ok = HTS_TRUE, done = HTS_FALSE, last = HTS_FALSE;
  LLint total = 0;
  int n;

  if (state == NULL)
    return -1;
  while (ok && !done && !last) {
    unsigned char BIGSTK inbuf[8192];
    size_t avail_in = fread(inbuf, 1, sizeof(inbuf), in);
    const uint8_t *next_in = inbuf;

    if (avail_in == 0)
      break; /* EOF; a stream still hungry for input is truncated */
    last = avail_in < sizeof(inbuf);
    for (;;) {
      unsigned char BIGSTK outbuf[8192];
      uint8_t *next_out = outbuf;
      size_t avail_out = sizeof(outbuf);
      size_t produced;
      BrotliDecoderResult res;

      res = BrotliDecoderDecompressStream(state, &avail_in, &next_in,
                                          &avail_out, &next_out, NULL);
      produced = sizeof(outbuf) - avail_out;
      if (!codec_sink(out, outbuf, produced, &total, maxout, io_errno)) {
        ok = HTS_FALSE;
        break;
      }
      if (res == BROTLI_DECODER_RESULT_ERROR) {
        ok = HTS_FALSE;
        break;
      }
      if (res == BROTLI_DECODER_RESULT_SUCCESS) {
        done = HTS_TRUE;
        break;
      }
      if (res == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT)
        break;
    }
    if (ferror(in))
      ok = HTS_FALSE;
  }
  BrotliDecoderDestroyInstance(state);
  if (ok && done && !ferror(in) && !hts_ckd_int(&n, total))
    return n;
  return total > maxout ? HTS_CODEC_TOOBIG : -1;
}

static size_t codec_head_brotli(hts_span in, hts_buf out) {
  BrotliDecoderState *const state =
      BrotliDecoderCreateInstance(NULL, NULL, NULL);
  const uint8_t *next_in = (const uint8_t *) in.p;
  uint8_t *next_out = (uint8_t *) out.p;
  size_t avail_in = in.len, avail_out = out.size;
  BrotliDecoderResult res;

  if (state == NULL)
    return 0;
  res = BrotliDecoderDecompressStream(state, &avail_in, &next_in, &avail_out,
                                      &next_out, NULL);
  BrotliDecoderDestroyInstance(state);
  return (res != BROTLI_DECODER_RESULT_ERROR) ? out.size - avail_out : 0;
}
#endif

#if HTS_USEZSTD
static int codec_unpack_zstd(FILE *in, FILE *out, LLint maxout, int *io_errno) {
  ZSTD_DStream *const zds = ZSTD_createDStream();
  hts_boolean ok = HTS_TRUE, eof = HTS_FALSE;
  size_t zret = 1; /* 0 once a frame is fully flushed */
  LLint total = 0;
  int n;

  if (zds == NULL)
    return -1;
  if (ZSTD_isError(ZSTD_DCtx_setParameter(zds, ZSTD_d_windowLogMax,
                                          HTS_ZSTD_WINDOWLOG_MAX))) {
    ZSTD_freeDStream(zds);
    return -1;
  }
  while (ok && !eof) {
    unsigned char BIGSTK inbuf[8192];
    ZSTD_inBuffer input;

    input.src = inbuf;
    input.size = fread(inbuf, 1, sizeof(inbuf), in);
    input.pos = 0;
    if (input.size == 0)
      break;
    eof = input.size < sizeof(inbuf);
    while (input.pos < input.size) {
      unsigned char BIGSTK outbuf[8192];
      ZSTD_outBuffer output;

      output.dst = outbuf;
      output.size = sizeof(outbuf);
      output.pos = 0;
      zret = ZSTD_decompressStream(zds, &output, &input);
      if (ZSTD_isError(zret)) {
        ok = HTS_FALSE;
        break;
      }
      if (!codec_sink(out, outbuf, output.pos, &total, maxout, io_errno)) {
        ok = HTS_FALSE;
        break;
      }
    }
    if (ferror(in))
      ok = HTS_FALSE;
  }
  ZSTD_freeDStream(zds);
  /* zret != 0 at EOF: the last frame never completed */
  if (ok && zret == 0 && !ferror(in) && !hts_ckd_int(&n, total))
    return n;
  return total > maxout ? HTS_CODEC_TOOBIG : -1;
}

static size_t codec_head_zstd(hts_span in, hts_buf out) {
  ZSTD_DStream *const zds = ZSTD_createDStream();
  ZSTD_inBuffer input;
  ZSTD_outBuffer output;
  size_t zret;

  if (zds == NULL)
    return 0;
  if (ZSTD_isError(ZSTD_DCtx_setParameter(zds, ZSTD_d_windowLogMax,
                                          HTS_ZSTD_WINDOWLOG_MAX))) {
    ZSTD_freeDStream(zds);
    return 0;
  }
  input.src = in.p;
  input.size = in.len;
  input.pos = 0;
  output.dst = out.p;
  output.size = out.size;
  output.pos = 0;
  zret = ZSTD_decompressStream(zds, &output, &input);
  ZSTD_freeDStream(zds);
  return ZSTD_isError(zret) ? 0 : output.pos;
}
#endif

LLint hts_codec_coded_size(FILE *in) {
  long size;

  if (fseek(in, 0, SEEK_END) != 0)
    return -1;
  size = ftell(in);
  if (size < 0 || fseek(in, 0, SEEK_SET) != 0)
    return -1;
  return (LLint) size;
}

int hts_codec_unpack(hts_codec codec, const char *filename,
                     const char *newfile) {
  return hts_codec_unpack_max(codec, filename, newfile, 0);
}

int hts_codec_unpack_max(hts_codec codec, const char *filename,
                         const char *newfile, LLint cap) {
  errno = 0; /* nothing local failed: see the contract in htscodec.h */
  if (filename == NULL || newfile == NULL || !filename[0] || !newfile[0])
    return -1;
  switch (codec) {
  case HTS_CODEC_DEFLATE:
    return hts_zunpack_max(filename, newfile, cap);
  case HTS_CODEC_BROTLI:
  case HTS_CODEC_ZSTD:
    break;
  default: /* IDENTITY never reaches the unpacker; UNSUPPORTED must fail */
    return -1;
  }
#if HTS_USEBROTLI || HTS_USEZSTD
  {
    char catbuff[CATBUFF_SIZE];
    FILE *out, *in = FOPEN(fconv(catbuff, sizeof(catbuff), filename), "rb");
    LLint maxout, coded;
    int ret = -1, io_errno = 0;

    if (in == NULL)
      return -1;
    coded = hts_codec_coded_size(in);
    maxout = hts_codec_budget(coded, cap);
    out = FOPEN(fconv(catbuff, sizeof(catbuff), newfile), "wb");
    if (out == NULL) {
      io_errno = errno;
      fclose(in);
      errno = io_errno;
      return -1;
    }
#if HTS_USEBROTLI
    if (codec == HTS_CODEC_BROTLI)
      ret = codec_unpack_brotli(in, out, maxout, &io_errno);
#endif
#if HTS_USEZSTD
    if (codec == HTS_CODEC_ZSTD)
      ret = codec_unpack_zstd(in, out, maxout, &io_errno);
#endif
    /* only a cap the caller set is a verdict; the built-in limit stays a bomb
     */
    if (ret == HTS_CODEC_TOOBIG && !hts_codec_cap_binds(coded, cap))
      ret = -1;
    /* stdio may still hold the tail, so the close is a write of its own */
    if (fclose(out) != 0) {
      io_errno = errno;
      ret = -1;
    }
    fclose(in);
    /* A successful fclose() may still set errno, so restore the failure's. */
    errno = io_errno;
    return ret;
  }
#else
  return -1;
#endif
}

size_t hts_codec_head(hts_codec codec, hts_span in, hts_buf out) {
  if (in.p == NULL || in.len == 0 || out.p == NULL || out.size == 0)
    return 0;
  switch (codec) {
  case HTS_CODEC_DEFLATE:
    return hts_zhead(in, out);
#if HTS_USEBROTLI
  case HTS_CODEC_BROTLI:
    return codec_head_brotli(in, out);
#endif
#if HTS_USEZSTD
  case HTS_CODEC_ZSTD:
    return codec_head_zstd(in, out);
#endif
  default:
    return 0;
  }
}
