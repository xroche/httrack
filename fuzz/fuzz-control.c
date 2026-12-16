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

/* Fuzz the --control reader (htscontrol.c): the line splitter, the strict
   JSON request parser and the once-per-line rule, over text an agent writes
   after reading hostile pages. The input is the whole command file, read twice
   as the engine re-reads a changed file. */
#include "fuzz.h"

#include "htscontrol.h"

static unsigned long control_sink;

static void on_line(void *arg, hts_span line, hts_control_request *req) {
  String fields = STRING_EMPTY;
  size_t *const calls = (size_t *) arg;

  if (line.len == 0 || hts_span_find(line, '\n') < line.len)
    abort();
  if ((line.len > HTS_CONTROL_LINE_MAX) != (req->error == HTS_CONTROL_TOO_LONG))
    abort();
  if (req->error != HTS_CONTROL_OK)
    hts_control_reply_error(req, &fields);
  /* the agent's globs reach the matcher */
  if (req->error == HTS_CONTROL_OK && req->verb == HTS_CONTROL_BREAKPOINT) {
    static const hts_break_event events[] = {
        {HTS_BREAK_FETCHED, "example.com", "/a/b.pdf", NULL, 404, "text/html",
         -1},
        {HTS_BREAK_QUEUED, "u:p@example.com", "/calendar/2026", NULL, 0, NULL,
         -1},
        {HTS_BREAK_REFUSED, NULL, NULL, "http://x/y?z", 0, NULL, 11}};
    size_t i;

    for (i = 0; i < sizeof(events) / sizeof(events[0]); i++)
      control_sink += hts_breakpoint_hit(&req->brk, &events[i]) ? 1 : 0;
  }
  control_sink += (unsigned long) StringLength(fields) + req->error;
  StringFree(fields);
  (*calls)++;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  hts_control_reader r;
  size_t calls = 0;

  if (size > HTS_CONTROL_FILE_MAX)
    return 0;
  memset(&r, 0, sizeof(r));
  hts_control_reader_feed(&r, fuzz_span(data, size), on_line, &calls);
  /* a line runs once, however often the file is read */
  calls = 0;
  hts_control_reader_feed(&r, fuzz_span(data, size), on_line, &calls);
  if (calls != 0)
    abort();
  hts_control_reader_free(&r);
  return 0;
}
