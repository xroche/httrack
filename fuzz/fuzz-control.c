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

/* Fuzz the --control reader (htscontrol.c): the line splitter and the strict
   JSON request parser, over text an agent writes after reading hostile pages.
   The first byte sets the size of the chunks the reader is fed, so a line can
   break at any byte. */
#include "fuzz.h"

#include "htscontrol.h"

static unsigned long control_sink;

static void on_line(void *arg, hts_span line, hts_boolean too_long) {
  hts_control_request req;
  String fields = STRING_EMPTY;

  (void) arg;
  if (line.len > HTS_CONTROL_LINE_MAX || (too_long && line.len != 0))
    abort();
  if (too_long)
    return;
  hts_control_parse(line, &req);
  if (req.error != HTS_CONTROL_OK)
    hts_control_reply_error(&req, &fields);
  control_sink += (unsigned long) StringLength(fields) + req.error;
  hts_control_request_free(&req);
  StringFree(fields);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  hts_control_reader r;
  hts_span rest;
  size_t chunk;

  if (size < 1)
    return 0;
  chunk = (size_t) data[0] + 1;
  rest = fuzz_span(data + 1, size - 1);
  memset(&r, 0, sizeof(r));
  while (!hts_span_empty(rest)) {
    const size_t n = chunk < rest.len ? chunk : rest.len;

    hts_control_reader_feed(&r, hts_span_at(rest.p, n), on_line, NULL);
    rest = hts_span_skip(rest, n);
  }
  /* the reader counts every byte it was fed */
  if (r.offset != (LLint) (size - 1))
    abort();
  hts_control_reader_free(&r);
  return 0;
}
