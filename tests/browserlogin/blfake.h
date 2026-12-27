/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The fake in-process backend the suite runs when no backend is given. */
#ifndef BLFAKE_H
#define BLFAKE_H

#include "htsbrowserlogin.h"
#include "htsbrowserlogin_test.h"

#ifndef _WIN32
/* The entry points, as an in-process backend hands them over. Each reads
   BLFAKE_MUTANT, the name of the one defect to plant. */
const hts_browser_login_api *HTS_BL_CALL blfake_get(uint32_t abi);
const hts_browser_login_test_api *HTS_BL_CALL blfake_get_test(uint32_t abi);

/* One turn of the fake's message loop, for the host loop. GUI thread only. */
void blfake_pump(void);
#endif

#endif
