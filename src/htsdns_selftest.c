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
/* File: htsdns_selftest.c subroutines:                         */
/*       in-process self-test for the DNS resolver and cache    */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/* Routes the resolver through a scripted getaddrinfo (hts_resolver_backend)
   instead of the network, so resolution and the DNS cache are testable for a
   fixed set of scenarios (IPv4/IPv6/dual-stack, errors, family filter,
   cache reuse) with no live DNS. */

#include "htsselftest_int.h"

#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#if HTS_INET6 != 0

/* One scripted host: either a getaddrinfo error, or an ordered address list. */
typedef struct mock_addr {
  int family;             /* AF_INET / AF_INET6 */
  unsigned char addr[16]; /* 4 (v4) or 16 (v6) meaningful bytes */
} mock_addr;

typedef struct mock_host {
  const char *name;
  int gai_err; /* non-zero: getaddrinfo returns this */
  int naddr;
  mock_addr addr[6];
  int calls;   /* times the backend resolved this host */
  int slow_ms; /* block this long, or until the gate opens if MOCK_GATED */
} mock_host;

/* A loaded build host can stall a thread for seconds, so this only bounds
   waits from below. */
#define MOCK_SLOW_MS 3000
/* A gated host answers on mock_open_gate(). It gives up after MOCK_GATE_MAX_MS,
   so a resolve that never returns fails the test instead of hanging it. */
#define MOCK_GATED (-1)
#define MOCK_GATE_MAX_MS 20000

static mock_host mock_hosts[] = {
    {"v4only.test", 0, 1, {{AF_INET, {1, 2, 3, 4}}}, 0},
    {"v6only.test", 0, 1, {{AF_INET6, {0x20, 0x01, 0x0d, 0xb8, [15] = 1}}}, 0},
    /* dual stack, IPv6 first (RFC 6724 order) then IPv4 */
    {"dual.test",
     0,
     2,
     {{AF_INET6, {0x20, 0x01, 0x0d, 0xb8, [15] = 2}}, {AF_INET, {5, 6, 7, 8}}},
     0},
    /* dual stack, IPv4 first: distinguishes "keep the first address" from
       "prefer a family", so the selection contract is actually pinned. */
    {"dual4.test",
     0,
     2,
     {{AF_INET, {9, 10, 11, 12}},
      {AF_INET6, {0x20, 0x01, 0x0d, 0xb8, [15] = 3}}},
     0},
    /* more addresses than HTS_MAXADDRNUM: the list must clamp to the cap. */
    {"many.test",
     0,
     6,
     {{AF_INET, {10, 0, 0, 1}},
      {AF_INET, {10, 0, 0, 2}},
      {AF_INET, {10, 0, 0, 3}},
      {AF_INET, {10, 0, 0, 4}},
      {AF_INET, {10, 0, 0, 5}},
      {AF_INET, {10, 0, 0, 6}}},
     0},
    {"nodns.test", EAI_NONAME, 0, {{0}}, 0},
    /* the outage case: the resolver cannot answer, until the test says it can
       (EAI_AGAIN, not EAI_NONAME, which is an answer about the name) */
    {"flaky.test", EAI_AGAIN, 1, {{AF_INET, {192, 0, 2, 7}}}, 0},
    /* the control: the resolver answers, and the answer is "no such host" */
    {"dead.test", EAI_NONAME, 0, {{0}}, 0},
    /* the same outage, seen across a backward clock step */
    {"stepped.test", EAI_AGAIN, 1, {{AF_INET, {192, 0, 2, 8}}}, 0},
    /* answers only when the gate opens: the #606 wedge */
    {"slow.test", 0, 1, {{AF_INET, {127, 0, 0, 9}}}, 0, MOCK_GATED},
    /* a second one, so a cancelled resolve cannot cache an answer the next
       case then reads instead of asking for */
    {"slow2.test", 0, 1, {{AF_INET, {127, 0, 0, 10}}}, 0, MOCK_SLOW_MS},
    /* two more for the cached entry point, checked with the mirror running and
       then stopped: neither case may read the other's cached answer */
    {"slow3.test", 0, 1, {{AF_INET, {127, 0, 0, 11}}}, 0, MOCK_SLOW_MS},
    {"slow4.test", 0, 1, {{AF_INET, {127, 0, 0, 12}}}, 0, MOCK_GATED},
    /* answers at once, but the backend below never lets the worker say so */
    {"cut.test", 0, 1, {{AF_INET, {127, 0, 0, 13}}}, 0},
    {"gone.test", EAI_NONAME, 0, {{0}}, 0},
    /* the dnsstatus cases, one host each so none reads another's cache */
    {"st-ok.test", 0, 1, {{AF_INET, {127, 0, 0, 30}}}, 0},
    {"st-noname.test", EAI_NONAME, 0, {{0}}, 0},
    {"st-again.test", EAI_AGAIN, 0, {{0}}, 0},
    {"st-fail.test", EAI_FAIL, 0, {{0}}, 0},
#ifdef EAI_NODATA
    {"st-nodata.test", EAI_NODATA, 0, {{0}}, 0},
#endif
#ifdef EAI_ADDRFAMILY
    {"st-family.test", EAI_ADDRFAMILY, 0, {{0}}, 0},
#endif
#ifdef EAI_MEMORY
    {"st-memory.test", EAI_MEMORY, 0, {{0}}, 0},
#endif
#ifdef EAI_SYSTEM
    {"st-system.test", EAI_SYSTEM, 0, {{0}}, 0},
#endif
    {"st-cut.test", 0, 1, {{AF_INET, {127, 0, 0, 32}}}, 0},
    {"st-job.test", EAI_NONAME, 0, {{0}}, 0},
    {"st-slow.test", 0, 1, {{AF_INET, {127, 0, 0, 31}}}, 0, MOCK_GATED},
    {"pref.test",
     0,
     3,
     {{AF_INET, {127, 0, 0, 20}},
      {AF_INET, {127, 0, 0, 21}},
      {AF_INET, {127, 0, 0, 22}}},
     0},
};

/* Serializes mock_host bookkeeping: a timed-out resolve is abandoned, so its
   worker is still inside the backend while the test reads the counters. */
static htsmutex mock_lock = HTSMUTEX_INIT;
static int mock_finished = 0; /* backend calls that have returned */
/* Counts backend uses done with hts_resolver: the answer was freed or none came
   back. Freeing reads hts_resolver again, so a swap must wait for these. */
static int mock_released = 0;
static hts_boolean mock_gate_open = HTS_FALSE;

static mock_host *mock_find(const char *name) {
  for (size_t i = 0; i < sizeof(mock_hosts) / sizeof(mock_hosts[0]); i++) {
    if (strcmp(mock_hosts[i].name, name) == 0)
      return &mock_hosts[i];
  }
  return NULL;
}

static void mock_reset_calls(void) {
  hts_mutexlock(&mock_lock);
  for (size_t i = 0; i < sizeof(mock_hosts) / sizeof(mock_hosts[0]); i++)
    mock_hosts[i].calls = 0;
  mock_finished = 0;
  mock_released = 0;
  mock_gate_open = HTS_FALSE;
  hts_mutexrelease(&mock_lock);
}

static int mock_read_calls(const char *name) {
  int calls;

  hts_mutexlock(&mock_lock);
  calls = mock_find(name)->calls;
  hts_mutexrelease(&mock_lock);
  return calls;
}

/* Backend calls that have returned, ordering their writes against ours. */
static int mock_read_finished(void) {
  int n;

  hts_mutexlock(&mock_lock);
  n = mock_finished;
  hts_mutexrelease(&mock_lock);
  return n;
}

static void mock_open_gate(void) {
  hts_mutexlock(&mock_lock);
  mock_gate_open = HTS_TRUE;
  hts_mutexrelease(&mock_lock);
}

static void mock_wait_gate(void) {
  const TStamp give_up = mtime_monotonic() + MOCK_GATE_MAX_MS;

  for (;;) {
    hts_boolean open;

    hts_mutexlock(&mock_lock);
    open = mock_gate_open;
    hts_mutexrelease(&mock_lock);
    if (open || mtime_monotonic() >= give_up)
      break;
    Sleep(10);
  }
}

/* Wait for n uses of the backend to be over, ordering their writes against
   ours: what makes installing another backend safe. Returns false after
   MOCK_GATE_MAX_MS, which only a failed check can cause. */
static hts_boolean mock_wait_released(int n) {
  const TStamp give_up = mtime_monotonic() + MOCK_GATE_MAX_MS;

  for (;;) {
    hts_boolean done;

    hts_mutexlock(&mock_lock);
    done = (mock_released >= n) ? HTS_TRUE : HTS_FALSE;
    hts_mutexrelease(&mock_lock);
    if (done)
      return HTS_TRUE;
    if (mtime_monotonic() >= give_up)
      return HTS_FALSE;
    Sleep(10);
  }
}

/* Build one addrinfo node owning its sockaddr (freed by mock_freeaddrinfo). */
static struct addrinfo *mock_mkai(const mock_addr *a) {
  struct addrinfo *ai = calloct(1, sizeof(*ai));

  ai->ai_family = a->family;
  if (a->family == AF_INET) {
    struct sockaddr_in *sin = calloct(1, sizeof(*sin));

    sin->sin_family = AF_INET;
    memcpy(&sin->sin_addr, a->addr, 4);
    ai->ai_addr = (struct sockaddr *) sin;
    ai->ai_addrlen = sizeof(*sin);
  } else {
    struct sockaddr_in6 *sin6 = calloct(1, sizeof(*sin6));

    sin6->sin6_family = AF_INET6;
    memcpy(&sin6->sin6_addr, a->addr, 16);
    ai->ai_addr = (struct sockaddr *) sin6;
    ai->ai_addrlen = sizeof(*sin6);
  }
  return ai;
}

static int HTS_RESOLVER_CALL mock_getaddrinfo_(const char *node,
                                               const char *service,
                                               const struct addrinfo *hints,
                                               struct addrinfo **res) {
  mock_host *const h = mock_find(node);
  const int want = (hints != NULL) ? hints->ai_family : PF_UNSPEC;
  struct addrinfo *head = NULL, *tail = NULL;

  (void) service;
  *res = NULL;
  if (h == NULL)
    return EAI_NONAME;
  hts_mutexlock(&mock_lock);
  h->calls++; /* a real backend hit; a cached host skips this */
  hts_mutexrelease(&mock_lock);
  if (h->slow_ms == MOCK_GATED)
    mock_wait_gate();
  else if (h->slow_ms != 0)
    Sleep(h->slow_ms);
  if (h->gai_err != 0)
    return h->gai_err;
  for (int i = 0; i < h->naddr; i++) {
    if (want != PF_UNSPEC && want != h->addr[i].family)
      continue; /* honor the requested family (v4/v6 only) */
    struct addrinfo *const ai = mock_mkai(&h->addr[i]);

    if (head == NULL)
      head = ai;
    else
      tail->ai_next = ai;
    tail = ai;
  }
  if (head == NULL)
    return EAI_NONAME; /* filtered to empty, as the libc resolver does */
  *res = head;
  return 0;
}

static int HTS_RESOLVER_CALL mock_getaddrinfo(const char *node,
                                              const char *service,
                                              const struct addrinfo *hints,
                                              struct addrinfo **res) {
  const int ret = mock_getaddrinfo_(node, service, hints, res);

  hts_mutexlock(&mock_lock);
  mock_finished++;
  if (*res == NULL) /* nothing to free, so this caller is done with us */
    mock_released++;
  hts_mutexrelease(&mock_lock);
  return ret;
}

static void HTS_RESOLVER_CALL mock_freeaddrinfo(struct addrinfo *res) {
  hts_mutexlock(&mock_lock);
  mock_released++;
  hts_mutexrelease(&mock_lock);
  while (res != NULL) {
    struct addrinfo *const next = res->ai_next;

    freet(res->ai_addr);
    freet(res);
    res = next;
  }
}

static const hts_resolver_backend mock_backend = {mock_getaddrinfo,
                                                  mock_freeaddrinfo};

/* Where a front end's fault recovery lands, see hts_set_thread_runner(). */
static jmp_buf dns_cut_jmp;

/* Counts the call, then leaves the worker body the way a recovered fault does.
   It frees what it asked for, because nothing downstream will. */
static int HTS_RESOLVER_CALL cut_getaddrinfo(const char *node,
                                             const char *service,
                                             const struct addrinfo *hints,
                                             struct addrinfo **res) {
  if (mock_getaddrinfo(node, service, hints, res) == 0)
    mock_freeaddrinfo(*res);
  *res = NULL;
  longjmp(dns_cut_jmp, 1);
  return EAI_NONAME; /* not reached */
}

static const hts_resolver_backend cut_backend = {cut_getaddrinfo,
                                                 mock_freeaddrinfo};

static void dns_cut_runner(void (*fun)(void *arg), void *arg) {
  if (setjmp(dns_cut_jmp) == 0)
    fun(arg);
}

static int failures = 0;

/* Resolve via the uncached entry point; return the address family, or
   AF_UNSPEC if the host did not resolve. */
static int resolve_family_nocache(const char *host) {
  SOCaddr addr;

  if (hts_dns_resolve_nocache(host, &addr) == NULL)
    return AF_UNSPEC;
  return SOCaddr_sinfamily(addr);
}

/* Resolve host with this timeout and cancel, and return the count. */
static int resolve_count(httrackp *opt, const char *host, int timeout,
                         const volatile hts_boolean *cancel) {
  hts_dns_result res;

  (void) hts_dns_resolve(opt, host, timeout, cancel, &res);
  return res.count;
}

/* back_connect_fallback_due() after elapsed_ms of connecting. */
static int fallback_due(int addr_index, int addr_count, TStamp elapsed_ms,
                        int timeout) {
  return back_connect_fallback_due(addr_index, addr_count, hts_mono_from_ms(0),
                                   hts_mono_from_ms(elapsed_ms), timeout);
}

/* Drive the DNS resolver and cache through a scripted (mock) getaddrinfo,
   asserting address family, single-address selection, negative caching, the
   IPv4/IPv6 family filter, and that a cached host is resolved only once.
   Returns the number of failed checks (0 == success). */
static int dns_selftests(httrackp *opt) {
  failures = 0;
  hts_dns_set_resolver_backend(&mock_backend);

  /* IPv4-only / IPv6-only hosts map to the right family. */
  IPV6_resolver = 0;
  ST_CHECK(failures, resolve_family_nocache("v4only.test") == AF_INET);
  ST_CHECK(failures, resolve_family_nocache("v6only.test") == AF_INET6);

  /* Dual-stack: the single-address API returns the *first* resolved address.
     Both orderings pin selection by position, not a family preference. The
     multi-address API (resolve_all, below) exposes the whole list. */
  ST_CHECK(failures, resolve_family_nocache("dual.test") ==
                         AF_INET6); /* v6 listed first */
  ST_CHECK(failures, resolve_family_nocache("dual4.test") ==
                         AF_INET); /* v4 listed first */

  /* Unknown host does not resolve. */
  ST_CHECK(failures, resolve_family_nocache("nodns.test") == AF_UNSPEC);

  /* Family filter (-@i4 / -@i6) selects v4 / v6 out of the dual-stack host. */
  IPV6_resolver = 1;
  ST_CHECK(failures, resolve_family_nocache("dual.test") == AF_INET);
  IPV6_resolver = 2;
  ST_CHECK(failures, resolve_family_nocache("dual.test") == AF_INET6);
  IPV6_resolver = 0;

  /* Cached driver resolves a host once and reuses the *same* address. */
  mock_reset_calls();
  {
    SOCaddr a1, a2;
    char ip1[64], ip2[64];

    ST_CHECK(failures, hts_dns_resolve_all(opt, "v4only.test", &a1, 1) > 0);
    ST_CHECK(failures, hts_dns_resolve_all(opt, "v4only.test", &a2, 1) > 0);
    ST_CHECK(failures, mock_find("v4only.test")->calls == 1);
    /* the cache returns the right address, not merely a hit for the key */
    SOCaddr_inetntoa(ip1, sizeof(ip1), a1);
    SOCaddr_inetntoa(ip2, sizeof(ip2), a2);
    ST_CHECK(failures, strcmp(ip1, "1.2.3.4") == 0);
    ST_CHECK(failures, strcmp(ip1, ip2) == 0);
  }

  /* A negative result is cached too: a second lookup does not re-resolve. */
  {
    SOCaddr a1, a2;

    ST_CHECK(failures, hts_dns_resolve_all(opt, "nodns.test", &a1, 1) == 0);
    ST_CHECK(failures, hts_dns_resolve_all(opt, "nodns.test", &a2, 1) == 0);
    ST_CHECK(failures, mock_find("nodns.test")->calls ==
                           1); /* resolved once, then cached */
  }

  /* An unanswered failure expires, so one outage cannot kill the crawl. */
  mock_reset_calls();
  hts_dns_set_negative_ttl_ms(100000);
  {
    SOCaddr a;

    ST_CHECK(failures, hts_dns_resolve_all(opt, "flaky.test", &a, 1) == 0);
    ST_CHECK(failures, hts_dns_negative_failures(opt, "flaky.test") == 1);
    ST_CHECK(failures, hts_dns_resolve_all(opt, "flaky.test", &a, 1) == 0);
    ST_CHECK(failures,
             mock_read_calls("flaky.test") == 1); /* still inside the wait */
    hts_dns_test_move_clock(opt, "flaky.test", 150000);
    /* asking again after the wait counts, and lengthens the next one */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "flaky.test", &a, 1) == 0);
    ST_CHECK(failures, mock_read_calls("flaky.test") == 2);
    ST_CHECK(failures, hts_dns_negative_failures(opt, "flaky.test") == 2);
    /* that next one is twice as long, so the same move no longer reaches it */
    hts_dns_test_move_clock(opt, "flaky.test", 150000);
    ST_CHECK(failures, hts_dns_resolve_all(opt, "flaky.test", &a, 1) == 0);
    ST_CHECK(failures, mock_read_calls("flaky.test") == 2);
    mock_find("flaky.test")->gai_err = 0; /* the network is back */
    hts_dns_test_move_clock(opt, "flaky.test", 100000); /* now past it */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "flaky.test", &a, 1) > 0);
    ST_CHECK(failures, mock_read_calls("flaky.test") == 3);
    ST_CHECK(failures, hts_dns_negative_failures(opt, "flaky.test") == 0);
    hts_dns_test_move_clock(opt, "flaky.test", 1000000);
    ST_CHECK(failures, hts_dns_resolve_all(opt, "flaky.test", &a, 1) > 0);
    ST_CHECK(failures, mock_read_calls("flaky.test") ==
                           3); /* the answer does not expire */
  }

  /* A backward clock step must expire the wall-clock stamps too. */
  mock_reset_calls();
  {
    SOCaddr a;

    ST_CHECK(failures, hts_dns_resolve_all(opt, "stepped.test", &a, 1) == 0);
    ST_CHECK(failures, hts_dns_resolve_all(opt, "stepped.test", &a, 1) == 0);
    ST_CHECK(failures,
             mock_read_calls("stepped.test") == 1); /* still inside the wait */
    mock_find("stepped.test")->gai_err = 0;      /* the network is back */
    hts_dns_test_move_clock(opt, "stepped.test", -600000); /* NTP steps back */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "stepped.test", &a, 1) > 0);
    ST_CHECK(failures, mock_read_calls("stepped.test") == 2);
    mock_find("stepped.test")->gai_err = EAI_AGAIN; /* leave the row as found */
  }

  /* The wait doubles per failure up to the ceiling, NXDOMAIN included. */
  {
    const int first = 1000;

    hts_dns_set_negative_ttl_ms(first);
    ST_CHECK(failures, hts_dns_negative_wait_ms(1) == first);
    ST_CHECK(failures, hts_dns_negative_wait_ms(2) == 2 * first);
    ST_CHECK(failures, hts_dns_negative_wait_ms(3) == 4 * first);
    ST_CHECK(failures,
             hts_dns_negative_wait_ms(99) == HTS_DNS_NEGATIVE_TTL_MAX_MS);
    hts_dns_set_negative_ttl_ms(500);
  }

  /* "no such host" is an answer about the name, so it stands for the crawl. */
  {
    SOCaddr a;

    hts_dns_set_negative_ttl_ms(200);
    ST_CHECK(failures, hts_dns_resolve_all(opt, "dead.test", &a, 1) == 0);
    Sleep(300);
    ST_CHECK(failures, hts_dns_resolve_all(opt, "dead.test", &a, 1) == 0);
    ST_CHECK(failures, mock_read_calls("dead.test") == 1);
  }
  hts_dns_set_negative_ttl_ms(HTS_DNS_NEGATIVE_TTL_MS);
  mock_find("flaky.test")->gai_err = EAI_AGAIN; /* leave the row as found */

  /* Multi-address resolution: count and order are the connect-fallback
     contract. A dead first address is retried against the next, so both must be
     exact. */
  mock_reset_calls();
  {
    SOCaddr addrs[HTS_MAXADDRNUM];
    char ip[64];

    /* dual-stack, in resolver order: [0]=v6, [1]=v4 */
    ST_CHECK(failures,
             hts_dns_resolve_all(opt, "dual.test", addrs, HTS_MAXADDRNUM) == 2);
    ST_CHECK(failures, SOCaddr_sinfamily(addrs[0]) == AF_INET6);
    ST_CHECK(failures, SOCaddr_sinfamily(addrs[1]) == AF_INET);
    SOCaddr_inetntoa(ip, sizeof(ip), addrs[1]);
    ST_CHECK(failures, strcmp(ip, "5.6.7.8") == 0);
    ST_CHECK(failures, mock_find("dual.test")->calls ==
                           1); /* one backend hit for the list */

    /* single-address host: count 1 */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "v4only.test", addrs,
                                           HTS_MAXADDRNUM) == 1);
    SOCaddr_inetntoa(ip, sizeof(ip), addrs[0]);
    ST_CHECK(failures, strcmp(ip, "1.2.3.4") == 0);

    /* does-not-resolve: count 0 (negative), no addresses */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "nodns.test", addrs,
                                           HTS_MAXADDRNUM) == 0);

    /* more than the cap: the kept list is clamped to HTS_MAXADDRNUM, keeping
       the FIRST addresses in resolver order (not some other window) */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "many.test", addrs,
                                           HTS_MAXADDRNUM) == HTS_MAXADDRNUM);
    SOCaddr_inetntoa(ip, sizeof(ip), addrs[0]);
    ST_CHECK(failures, strcmp(ip, "10.0.0.1") == 0);
    SOCaddr_inetntoa(ip, sizeof(ip), addrs[HTS_MAXADDRNUM - 1]);
    ST_CHECK(failures, strcmp(ip, "10.0.0.4") == 0);

    /* family filter still applies through the list path */
    IPV6_resolver = 1;
    ST_CHECK(failures, hts_dns_resolve_all(opt, "dual4.test", addrs,
                                           HTS_MAXADDRNUM) == 1);
    ST_CHECK(failures, SOCaddr_sinfamily(addrs[0]) == AF_INET);
    IPV6_resolver = 0;
  }

  /* "host:port" resolves as the bare host: the cache/connect path strips
     ":port" before both the backend and the cache key (#181). */
  mock_reset_calls();
  {
    SOCaddr a;
    char ip[64];

    /* cache miss: the backend is hit with the stripped host, not "host:port" */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "v6only.test:8080", &a, 1) > 0);
    ST_CHECK(failures, mock_find("v6only.test")->calls == 1);
    /* the bare host shares that one cache entry (stripped key) */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "v6only.test", &a, 1) > 0);
    ST_CHECK(failures, mock_find("v6only.test")->calls == 1);
    /* a port variant of an already-cached host also hits, right address */
    ST_CHECK(failures, hts_dns_resolve_all(opt, "v4only.test:1234", &a, 1) > 0);
    SOCaddr_inetntoa(ip, sizeof(ip), a);
    ST_CHECK(failures, strcmp(ip, "1.2.3.4") == 0);
  }

  /* back_connect_next needs newhttp_addr() to use the addr_index-th one. */
  {
    htsblk r;
    int count = -1;
    T_SOC s;

    hts_init_htsblk(&r);
    s = newhttp_addr(opt, "dual.test", &r, 80, 0, &count);
    ST_CHECK(failures, count == 2);
    ST_CHECK(failures,
             SOCaddr_sinfamily(r.address) == AF_INET6); /* index 0 = v6 */
    if (s != INVALID_SOCKET)
      deletesoc(s);

    hts_init_htsblk(&r);
    count = -1;
    s = newhttp_addr(opt, "dual.test", &r, 80, 1, &count);
    ST_CHECK(failures, count == 2);
    ST_CHECK(failures,
             SOCaddr_sinfamily(r.address) == AF_INET); /* index 1 = v4 */
    if (s != INVALID_SOCKET)
      deletesoc(s);

    /* out-of-range index: no address selected (address stays unset) */
    hts_init_htsblk(&r);
    s = newhttp_addr(opt, "dual.test", &r, 80, 2, NULL);
    ST_CHECK(failures, s == INVALID_SOCKET);
    if (s != INVALID_SOCKET)
      deletesoc(s);
  }

  /* A URL port outside 1..65535 must refuse the link (#614). */
  {
    /* an empty "dual.test:" means the default port (WHATWG, curl): keep it */
    static const char *const good[] = {"dual.test:1",    "dual.test:80",
                                       "dual.test:8080", "dual.test:65535",
                                       "dual.test:080",  "dual.test:"};
    /* 65616 and 4294967376 both wrap to a plausible 80 */
    static const char *const bad[] = {
        "dual.test:0",          "dual.test:65536",      "dual.test:65616",
        "dual.test:99999",      "dual.test:2147483648", "dual.test:4294967296",
        "dual.test:4294967376", "dual.test:-1",         "dual.test:-23437",
        "dual.test:80x",        "dual.test:+80",        "dual.test: 80",
        "dual.test:0x50"};
    size_t k;

    for (k = 0; k < sizeof(good) / sizeof(good[0]); k++) {
      htsblk r;
      int count = -1;
      T_SOC s;

      hts_init_htsblk(&r);
      s = newhttp_addr(opt, good[k], &r, -1, 0, &count);
      ST_CHECK(failures, count == 2); /* accepted: reached the resolve */
      if (s != INVALID_SOCKET)
        deletesoc(s);
    }

    for (k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
      htsblk r;
      int count = -1;
      T_SOC s;

      hts_init_htsblk(&r);
      s = newhttp_addr(opt, bad[k], &r, -1, 0, &count);
      ST_CHECK(failures, s == INVALID_SOCKET);
      ST_CHECK(failures,
               count == 0); /* refused before resolving, not a failed connect */
      ST_CHECK(failures, strstr(r.msg, "Invalid port") != NULL);
      if (s != INVALID_SOCKET)
        deletesoc(s);
    }
  }

  /* Connect-fallback decision (consumer of the multi-address list): when a
     stuck connect should abandon the current address for the next one. */
  {
    /* no fallback for the last/only candidate, whatever the elapsed time */
    ST_CHECK(failures, fallback_due(0, 1, 9999000, 120) == 0);
    ST_CHECK(failures, fallback_due(1, 2, 9999000, 120) == 0);
    ST_CHECK(failures, fallback_due(3, 4, 9999000, 120) == 0);
    /* fallback available: wait the per-candidate deadline (cap 10s here) */
    ST_CHECK(failures, fallback_due(0, 2, 9999, 120) == 0);
    ST_CHECK(failures, fallback_due(0, 2, 10000, 120) == 1);
    ST_CHECK(failures, fallback_due(2, 4, 10000, 120) == 1);
    /* a shorter slot timeout shortens the deadline (min(timeout, cap)) */
    ST_CHECK(failures, fallback_due(0, 2, 4999, 5) == 0);
    ST_CHECK(failures, fallback_due(0, 2, 5000, 5) == 1);
    /* no timeout management: never force a fallback */
    ST_CHECK(failures, fallback_due(0, 2, 9999000, 0) == 0);
  }

  hts_dns_set_resolver_backend(NULL);
  return failures;
}

/* Takes opt->state.lock while a resolve is in flight, then cancels that
   resolve. hts_has_stopped() takes that same lock and mutates nothing, and the
   API promises it stays callable from another thread during a mirror. */
typedef struct lock_probe {
  httrackp *opt;
  hts_boolean got_lock; /* the resolve's cancel flag */
} lock_probe;

static void lock_probe_thread(void *arg) {
  lock_probe *const p = (lock_probe *) arg;

  Sleep(MOCK_SLOW_MS / 10); /* let the resolve get under way first */
  (void) hts_has_stopped(p->opt);
  hts_store_release_int(&p->got_lock, HTS_TRUE); /* last access to p */
}

/* Drive a deliberately slow (mock) resolver, asserting that a resolve is
   bounded by opt->timeout, does not hold opt->state.lock while it runs, and
   does not cache a timeout as an answer (#606). Takes about 8 seconds.
   Returns the number of failed checks (0 == success). */
static int dns_timeout_selftests(httrackp *opt) {
  SOCaddr addrs[HTS_MAXADDRNUM];
  static lock_probe probe; /* outlives this call if the probe is late */
  TStamp start, elapsed;
  int count, finished;

  failures = 0;
  hts_dns_set_resolver_backend(&mock_backend);
  IPV6_resolver = 0;
  mock_reset_calls();
  opt->timeout = 1; /* the bound under test */

  start = mtime_monotonic();
  count = hts_dns_resolve_all(opt, "slow.test", addrs, HTS_MAXADDRNUM);
  elapsed = mtime_monotonic() - start;
  finished = mock_read_finished();

  /* the resolve returns on opt->timeout, so --max-time fires (#606) */
  ST_CHECK(failures, finished == 0);
  ST_CHECK(failures, elapsed >= (TStamp) opt->timeout * 1000);
  ST_CHECK(failures,
           count == 0); /* a timeout is reported as "does not resolve" */

  /* a timeout is not an answer, so it must not be negative-cached: the host is
     resolved again rather than written off for the rest of the crawl */
  ST_CHECK(failures, mock_read_calls("slow.test") == 1);
  count = hts_dns_resolve_all(opt, "slow.test", addrs, HTS_MAXADDRNUM);
  ST_CHECK(failures, count == 0);
  ST_CHECK(failures,
           mock_read_calls("slow.test") == 2); /* re-resolved, not cached */

  /* A stop query, which the mirror API keeps live, takes state.lock and cancels
     this unbounded resolve. If the resolve held the lock, the gate would answer
     instead. */
  memset(&probe, 0, sizeof(probe));
  probe.opt = opt;
  ST_CHECK(failures, hts_newthread_checked(lock_probe_thread, &probe) == 0);
  count = resolve_count(opt, "slow.test", 0, &probe.got_lock);
  ST_CHECK(failures, count == 0);
  {
    const TStamp give_up = mtime_monotonic() + MOCK_GATE_MAX_MS;

    /* the probe reads opt->state.stop, which a later case writes */
    while (!hts_load_acquire_int(&probe.got_lock) &&
           mtime_monotonic() < give_up)
      Sleep(10);
    ST_CHECK(failures, hts_load_acquire_int(&probe.got_lock));
    if (failures != 0)
      return failures;
  }

  /* A raised cancel flag ends the wait for a stopped FTP worker (#1059). */
  {
    hts_boolean cancel = HTS_TRUE;

    count = resolve_count(opt, "slow.test", 0, &cancel);
    ST_CHECK(failures, count == 0);
  }

  /* And an unbounded resolve nobody cancels still waits for its answer: a
     timeout of 0 must not be read back as a deadline of "now". */
  {
    hts_boolean cancel = HTS_FALSE;

    start = mtime_monotonic();
    count = resolve_count(opt, "slow2.test", 0, &cancel);
    elapsed = mtime_monotonic() - start;
    ST_CHECK(failures, count == 1);
    ST_CHECK(failures, elapsed >= MOCK_SLOW_MS / 2);
  }

  /* The cached entry point takes the mirror's own stop flag as its cancel, so
     a ^C ends a resolve nothing else would bound (#1073). Unbounded here, to
     tell the stop apart from a deadline. */
  opt->timeout = 0;
  {
    /* control first: with the mirror running, the same call still waits */
    start = mtime_monotonic();
    count = hts_dns_resolve_all(opt, "slow3.test", addrs, HTS_MAXADDRNUM);
    elapsed = mtime_monotonic() - start;
    ST_CHECK(failures, count == 1);
    ST_CHECK(failures, elapsed >= MOCK_SLOW_MS / 2);

    opt->state.stop = 1; /* the flag, not hts_request_stop's log line */
    count = hts_dns_resolve_all(opt, "slow4.test", addrs, HTS_MAXADDRNUM);
    opt->state.stop = 0;
    ST_CHECK(failures, count == 0);
  }

  /* Seven resolves reached the backend: slow.test four times, slow2-4 once
     each. Wait for all of them to leave it before swapping it. */
  mock_open_gate();
  ST_CHECK(failures, mock_wait_released(7));
  if (failures != 0)
    return failures; /* a worker may still be in the backend */

  /* A worker a recovered fault cut short hands its verdict back at once. Left
     to the caller, the wait runs to the deadline, and an unbounded one runs
     until the user stops the mirror. */
  {
    hts_boolean cancel = HTS_FALSE;

    mock_reset_calls();
    hts_dns_set_resolver_backend(&cut_backend);
    ST_CHECK(failures, hts_set_thread_runner(dns_cut_runner) == NULL);
    start = mtime_monotonic();
    count = resolve_count(opt, "cut.test", MOCK_GATE_MAX_MS / 1000, &cancel);
    elapsed = mtime_monotonic() - start;
    /* the cut worker longjmps out of the backend after freeing its answer, so
       it too has to be out before the swaps below */
    ST_CHECK(failures, mock_wait_released(1));
    if (failures != 0)
      return failures;
    hts_set_thread_runner(NULL);
    hts_dns_set_resolver_backend(&mock_backend);
    ST_CHECK(failures, count == 0);
    /* the tail answered first */
    ST_CHECK(failures, elapsed < MOCK_GATE_MAX_MS / 2);
    ST_CHECK(failures, mock_read_calls("cut.test") == 1);
    /* no answer was had, so nothing may be cached in its place */
    count = resolve_count(opt, "cut.test", 0, &cancel);
    ST_CHECK(failures, count == 1);
    ST_CHECK(failures, mock_read_calls("cut.test") == 2);
    /* and the mirror gives up on it, see back_checkmirror() */
    ST_CHECK(failures, hts_worker_faulted());
    hts_worker_fault_clear();
  }
  return failures;
}

/* The address a fallback connected to is tried first by the next connect, and
   a negative-cache hit says why it failed. */
static int dns_addr_selftests(httrackp *opt) {
  SOCaddr addrs[HTS_MAXADDRNUM], other;
  hts_dns_result res;
  htsblk r;
  T_SOC s;
  int count;

  failures = 0;
  hts_dns_set_resolver_backend(&mock_backend);
  IPV6_resolver = 0;

  ST_CHECK(failures,
           hts_dns_resolve(opt, "gone.test", 0, NULL, &res) == HTS_DNS_NONAME);
  ST_CHECK(failures, !res.cached);
  ST_CHECK(failures,
           hts_dns_resolve(opt, "gone.test", 0, NULL, &res) == HTS_DNS_NONAME);
  ST_CHECK(failures, mock_find("gone.test")->calls == 1);
  ST_CHECK(failures, strstr(hts_dns_strerror(&res), "cached") != NULL);

  count = hts_dns_resolve_all(opt, "pref.test:8080", addrs, HTS_MAXADDRNUM);
  ST_CHECK(failures, count == 3);
  if (count != 3)
    return failures;
  ST_CHECK(failures, hts_dns_preferred(opt, "pref.test") == 0);
  ST_CHECK(failures, hts_dns_addr_index(addrs, count, &addrs[2]) == 2);
  /* the port and the login are not part of the key */
  hts_dns_set_preferred(opt, "user@pref.test:81", &addrs[2]);
  ST_CHECK(failures, hts_dns_preferred(opt, "pref.test") == 2);
  /* an address the list does not hold changes nothing */
  SOCaddr_copy_SOCaddr(other, addrs[1]);
  SOCaddr_initport(other, 1);
  ST_CHECK(failures, hts_dns_addr_index(addrs, count, &other) == -1);
  hts_dns_set_preferred(opt, "pref.test", &other);
  ST_CHECK(failures, hts_dns_preferred(opt, "pref.test") == 2);
  /* the order the resolver gave is kept, so a fallback in flight keeps its
     sequence */
  ST_CHECK(failures,
           hts_dns_resolve_all(opt, "pref.test", addrs, HTS_MAXADDRNUM) == 3);
  {
    char ip[64];

    SOCaddr_inetntoa(ip, sizeof(ip), addrs[0]);
    ST_CHECK(failures, strcmp(ip, "127.0.0.20") == 0);
  }

  /* a fresh connect takes the preferred address, an explicit index its own */
  hts_init_htsblk(&r);
  s = newhttp(opt, "pref.test:9", &r, -1);
  /* where every address fails at once (FreeBSD), the walk ends one before */
  ST_CHECK(failures,
           hts_dns_addr_index(addrs, 3, &r.address) ==
               (s == INVALID_SOCKET && strncmp(r.msg, "Connect error", 13) == 0
                    ? 1
                    : 2));
  if (s != INVALID_SOCKET)
    deletesoc(s);
  hts_init_htsblk(&r);
  s = newhttp_addr(opt, "pref.test:9", &r, -1, 1, &count);
  ST_CHECK(failures, count == 3);
  ST_CHECK(failures, hts_dns_addr_index(addrs, 3, &r.address) == 1);
  if (s != INVALID_SOCKET)
    deletesoc(s);

  /* behind a login or a scheme, "ftp:name" is host "ftp" with a bad port */
  ST_CHECK(failures, !hts_dns_cached(opt, "x@ftp:pref.test"));
  ST_CHECK(failures,
           hts_dns_resolve(opt, "ftp", 0, NULL, &res) == HTS_DNS_NONAME);
  ST_CHECK(failures, hts_dns_cached(opt, "x@ftp:pref.test"));
  ST_CHECK(failures, hts_dns_cached(opt, "https://ftp:pref.test"));
  hts_init_htsblk(&r);
  s = newhttp(opt, "x@ftp:pref.test", &r, -1);
  ST_CHECK(failures, s == INVALID_SOCKET &&
                         strcmp(r.msg, "Invalid port: pref.test") == 0);
  if (s != INVALID_SOCKET)
    deletesoc(s);
  return failures;
}

/* Does every message, cached or not, fit htsblk.msg after the longer of the two
   log prefixes? */
static hts_boolean st_texts_fit(void) {
  static const int codes[] = {
      0,
      -12345,
#ifdef EAI_AGAIN
      EAI_AGAIN,
#endif
#ifdef EAI_FAIL
      EAI_FAIL,
#endif
#ifdef EAI_NODATA
      EAI_NODATA,
#endif
#ifdef EAI_ADDRFAMILY
      EAI_ADDRFAMILY,
#endif
#ifdef EAI_MEMORY
      EAI_MEMORY,
#endif
#ifdef EAI_SYSTEM
      EAI_SYSTEM,
#endif
  };
  const size_t fail = strlen(HTS_DNS_FAIL_PREFIX);
  const size_t bindp = strlen(HTS_DNS_BIND_PREFIX);
  const size_t room =
      sizeof(((htsblk *) NULL)->msg) - 1 - (fail > bindp ? fail : bindp);
  hts_dns_result res;
  size_t i;
  int st, cached;

  memset(&res, 0, sizeof(res));
  for (st = HTS_DNS_OK; st <= HTS_DNS_CANCELLED; st++)
    for (cached = 0; cached < 2; cached++)
      for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        res.status = (hts_dns_status) st;
        res.cached = cached ? HTS_TRUE : HTS_FALSE;
        res.gai_code = codes[i];
        if (strlen(hts_dns_strerror(&res)) > room)
          return HTS_FALSE;
      }
  return HTS_TRUE;
}

/* How many backend calls since mock_reset_calls()? Each releases once. */
static int mock_total_calls(void) {
  int n = 0;

  hts_mutexlock(&mock_lock);
  for (size_t i = 0; i < sizeof(mock_hosts) / sizeof(mock_hosts[0]); i++)
    n += mock_hosts[i].calls;
  hts_mutexrelease(&mock_lock);
  return n;
}

/* Is res an empty answer with, in this order, status st, cached flag, gai
   code and message msg? */
static hts_boolean st_is(const hts_dns_result *res, hts_dns_status st,
                         hts_boolean cached, int gai, const char *msg) {
  return res->status == st && res->count == 0 && res->cached == cached &&
                 res->gai_code == gai && strcmp(hts_dns_strerror(res), msg) == 0
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Check that host fails with gai code and msg, then again from the negative
   cache with msg plus " (cached)"; set *failures and name the case if not. */
static void st_fails_twice(httrackp *opt, const char *host, int gai,
                           const char *msg, int *failures) {
  const size_t n = strlen(msg);
  hts_dns_result res;
  const char *text;

  (void) hts_dns_resolve(opt, host, 0, NULL, &res);
  if (!st_is(&res, HTS_DNS_TEMPFAIL, HTS_FALSE, gai, msg)) {
    printf("  FAIL %s (gai %d): fresh text is not \"%s\"\n", host, gai, msg);
    *failures = 1;
    return;
  }
  (void) hts_dns_resolve(opt, host, 0, NULL, &res);
  text = hts_dns_strerror(&res);
  if (res.status != HTS_DNS_TEMPFAIL || !res.cached ||
      strncmp(text, msg, n) != 0 || strcmp(text + n, " (cached)") != 0) {
    printf("  FAIL %s (gai %d): cached text is \"%s\"\n", host, gai, text);
    *failures = 1;
  }
}

/* Poll job until it answers, then drop it; returns the poll's count. */
static int st_poll(httrackp *opt, hts_dns_job *job, hts_dns_result *res) {
  const TStamp give_up = mtime_monotonic() + MOCK_GATE_MAX_MS;
  int count;

  while ((count = hts_dns_poll(opt, job, res)) == HTS_DNS_PENDING &&
         mtime_monotonic() < give_up)
    Sleep(10);
  hts_dns_job_release(job);
  return count;
}

/* Each resolve outcome carries its own status and message, fresh and from the
   negative cache, through the cached entry point and an async job. */
static int dns_status_selftests(httrackp *opt) {
  hts_dns_result res;
  hts_dns_job *job;
  int calls;

  failures = 0;
  hts_dns_set_resolver_backend(&mock_backend);
  IPV6_resolver = 0;
  mock_reset_calls();

  ST_CHECK(failures,
           hts_dns_resolve(opt, "st-ok.test:81", 0, NULL, &res) == HTS_DNS_OK);
  ST_CHECK(failures, res.count == 1 && !res.cached && res.gai_code == 0);
  ST_CHECK(failures, strcmp(hts_dns_strerror(&res), "no error") == 0);
  ST_CHECK(failures,
           hts_dns_resolve(opt, "st-ok.test", 0, NULL, &res) == HTS_DNS_OK);
  ST_CHECK(failures, res.count == 1 && res.cached);
  ST_CHECK(failures, hts_dns_resolve_all(opt, "st-ok.test", res.addr, 0) == 0);

  (void) hts_dns_resolve(opt, "", 0, NULL, &res);
  ST_CHECK(failures, st_is(&res, HTS_DNS_NONAME, HTS_FALSE, 0,
                           "host name does not exist"));

  (void) hts_dns_resolve(opt, "st-noname.test", 0, NULL, &res);
  ST_CHECK(failures, st_is(&res, HTS_DNS_NONAME, HTS_FALSE, EAI_NONAME,
                           "host name does not exist"));
  (void) hts_dns_resolve(opt, "st-noname.test", 0, NULL, &res);
  ST_CHECK(failures, st_is(&res, HTS_DNS_NONAME, HTS_TRUE, EAI_NONAME,
                           "host name does not exist (cached)"));
  ST_CHECK(failures, mock_read_calls("st-noname.test") == 1);

  /* a resolver failure keeps its own reason, fresh and cached */
  (void) hts_dns_resolve(opt, "st-again.test", 0, NULL, &res);
  ST_CHECK(failures, st_is(&res, HTS_DNS_TEMPFAIL, HTS_FALSE, EAI_AGAIN,
                           "temporary DNS failure"));
  (void) hts_dns_resolve(opt, "st-again.test", 0, NULL, &res);
  ST_CHECK(failures, st_is(&res, HTS_DNS_TEMPFAIL, HTS_TRUE, EAI_AGAIN,
                           "temporary DNS failure (cached)"));
  ST_CHECK(failures, mock_read_calls("st-again.test") == 1);
  st_fails_twice(opt, "st-fail.test", EAI_FAIL, "permanent DNS failure",
                 &failures);
/* Windows defines EAI_NODATA as EAI_NONAME */
#if defined(EAI_NODATA) && EAI_NODATA != EAI_NONAME
  st_fails_twice(opt, "st-nodata.test", EAI_NODATA, "no address for host name",
                 &failures);
#endif
#ifdef EAI_ADDRFAMILY
  st_fails_twice(opt, "st-family.test", EAI_ADDRFAMILY,
                 "no address in this family", &failures);
#endif
#ifdef EAI_MEMORY
  st_fails_twice(opt, "st-memory.test", EAI_MEMORY, "resolver out of memory",
                 &failures);
#endif
#ifdef EAI_SYSTEM
  st_fails_twice(opt, "st-system.test", EAI_SYSTEM, "resolver system error",
                 &failures);
#endif
  /* a code with no text of its own */
  res.status = HTS_DNS_TEMPFAIL;
  res.gai_code = -12345;
  res.cached = HTS_FALSE;
  ST_CHECK(failures,
           strcmp(hts_dns_strerror(&res), "host name resolution failed") == 0);
  res.cached = HTS_TRUE;
  ST_CHECK(failures, strcmp(hts_dns_strerror(&res),
                            "host name resolution failed (cached)") == 0);
  ST_CHECK(failures, st_texts_fit());

  /* the async job reports the worker's status, and caches it */
  job = hts_dns_start(opt, "st-job.test");
  ST_CHECK(failures, job != NULL);
  if (job == NULL)
    return failures;
  ST_CHECK(failures, st_poll(opt, job, &res) == 0);
  ST_CHECK(failures, st_is(&res, HTS_DNS_NONAME, HTS_FALSE, EAI_NONAME,
                           "host name does not exist"));
  (void) hts_dns_resolve(opt, "st-job.test", 0, NULL, &res);
  ST_CHECK(failures, res.status == HTS_DNS_NONAME && res.cached);

  /* a cancel and a deadline are not answers: neither is cached */
  {
    const hts_boolean cancel = HTS_TRUE;

    (void) hts_dns_resolve(opt, "st-slow.test", 0, &cancel, &res);
    ST_CHECK(failures, st_is(&res, HTS_DNS_CANCELLED, HTS_FALSE, 0,
                             "host name resolution cancelled"));
  }
  (void) hts_dns_resolve(opt, "st-slow.test", 1, NULL, &res);
  ST_CHECK(failures, st_is(&res, HTS_DNS_TIMEOUT, HTS_FALSE, 0,
                           "host name resolution timed out"));
  ST_CHECK(failures, !hts_dns_cached(opt, "st-slow.test"));

  /* every backend call, the two abandoned ones included, must be out of the
     backend before it is swapped */
  mock_open_gate();
  calls = mock_total_calls();
  ST_CHECK(failures, mock_wait_released(calls));
  ST_CHECK(failures, mock_read_calls("st-slow.test") == 2);
  if (failures != 0)
    return failures;

  /* a job whose worker was cut short polls -1, with an empty uncached answer */
  hts_dns_set_resolver_backend(&cut_backend);
  ST_CHECK(failures, hts_set_thread_runner(dns_cut_runner) == NULL);
  job = hts_dns_start(opt, "st-cut.test");
  ST_CHECK(failures, job != NULL);
  if (job != NULL) {
    ST_CHECK(failures, st_poll(opt, job, &res) == -1);
    ST_CHECK(failures, st_is(&res, HTS_DNS_TEMPFAIL, HTS_FALSE, 0,
                             "host name resolution failed"));
  }
  ST_CHECK(failures, mock_wait_released(calls + 1));
  hts_set_thread_runner(NULL);
  hts_dns_set_resolver_backend(&mock_backend);
  ST_CHECK(failures, !hts_dns_cached(opt, "st-cut.test"));
  ST_CHECK(failures, hts_worker_faulted());
  hts_worker_fault_clear();
  return failures;
}

#else

static int dns_addr_selftests(httrackp *opt) { return 0; }

static int dns_status_selftests(httrackp *opt) { return 0; }

static int dns_selftests(httrackp *opt) {
  return 0; /* resolver seam only exists in the IPv6 build */
}

static int dns_timeout_selftests(httrackp *opt) { return 0; }

#endif

/* Parse text, a dotted IPv4 or (IPv6 builds) an IPv6 address, into raw. */
static hts_boolean addr_parse(const char *text, unsigned char raw[16],
                              size_t *len) {
  unsigned int q[4];
  char end;

  if (sscanf(text, "%u.%u.%u.%u%c", &q[0], &q[1], &q[2], &q[3], &end) == 4 &&
      q[0] < 256 && q[1] < 256 && q[2] < 256 && q[3] < 256) {
    raw[0] = (unsigned char) q[0];
    raw[1] = (unsigned char) q[1];
    raw[2] = (unsigned char) q[2];
    raw[3] = (unsigned char) q[3];
    *len = 4;
    return HTS_TRUE;
  }
#if HTS_INET6 != 0
  if (inet_pton(AF_INET6, text, raw) == 1) {
    *len = 16;
    return HTS_TRUE;
  }
#endif
  return HTS_FALSE;
}

/* Each range's first and last address, and its neighbours outside. */
static int addr_class_selftests(void) {
  static const struct {
    const char *addr;
    hts_boolean private_;
  } cases[] = {
      {"0.0.0.0", HTS_TRUE},
      {"0.255.255.255", HTS_TRUE},
      {"1.0.0.0", HTS_FALSE},
      {"9.255.255.255", HTS_FALSE},
      {"10.0.0.0", HTS_TRUE},
      {"10.255.255.255", HTS_TRUE},
      {"11.0.0.0", HTS_FALSE},
      {"100.63.255.255", HTS_FALSE},
      {"100.64.0.0", HTS_TRUE},
      {"100.127.255.255", HTS_TRUE},
      {"100.128.0.0", HTS_FALSE},
      {"126.255.255.255", HTS_FALSE},
      {"127.0.0.0", HTS_TRUE},
      {"127.0.0.2", HTS_TRUE},
      {"127.255.255.255", HTS_TRUE},
      {"128.0.0.0", HTS_FALSE},
      {"169.253.255.255", HTS_FALSE},
      {"169.254.0.0", HTS_TRUE},
      {"169.254.169.254", HTS_TRUE},
      {"169.254.255.255", HTS_TRUE},
      {"169.255.0.0", HTS_FALSE},
      {"172.15.255.255", HTS_FALSE},
      {"172.16.0.0", HTS_TRUE},
      {"172.31.255.255", HTS_TRUE},
      {"172.32.0.0", HTS_FALSE},
      {"192.167.255.255", HTS_FALSE},
      {"192.168.0.0", HTS_TRUE},
      {"192.168.255.255", HTS_TRUE},
      {"192.169.0.0", HTS_FALSE},
      {"191.255.255.255", HTS_FALSE},
      {"192.0.0.0", HTS_TRUE},
      {"192.0.0.255", HTS_TRUE},
      {"192.0.1.0", HTS_FALSE},
      {"198.17.255.255", HTS_FALSE},
      {"198.18.0.0", HTS_TRUE},
      {"198.19.255.255", HTS_TRUE},
      {"198.20.0.0", HTS_FALSE},
      {"223.255.255.255", HTS_FALSE},
      {"224.0.0.0", HTS_TRUE},
      {"239.255.255.255", HTS_TRUE},
      {"240.0.0.0", HTS_TRUE},
      {"255.255.255.255", HTS_TRUE},
      {"8.8.8.8", HTS_FALSE},
#if HTS_INET6 != 0
      {"::", HTS_TRUE},
      {"::1", HTS_TRUE},
      {"::2", HTS_TRUE}, /* IPv4-compatible 0.0.0.2 */
      {"fe7f:ffff:ffff:ffff::", HTS_FALSE},
      {"fe80::", HTS_TRUE},
      {"fe80::1", HTS_TRUE},
      {"febf:ffff:ffff:ffff:ffff:ffff:ffff:ffff", HTS_TRUE},
      {"fec0::", HTS_TRUE},
      {"feff:ffff:ffff:ffff:ffff:ffff:ffff:ffff", HTS_TRUE},
      {"ff00::", HTS_TRUE},
      {"ff02::1", HTS_TRUE},
      {"ffff::", HTS_TRUE},
      {"fbff:ffff::", HTS_FALSE},
      {"fc00::", HTS_TRUE},
      {"fdff:ffff:ffff:ffff:ffff:ffff:ffff:ffff", HTS_TRUE},
      {"fe00::", HTS_FALSE},
      {"2001:db8::1", HTS_FALSE},
      {"::ffff:127.0.0.1", HTS_TRUE},
      {"::ffff:10.1.2.3", HTS_TRUE},
      {"::ffff:169.254.169.254", HTS_TRUE},
      {"::ffff:8.8.8.8", HTS_FALSE},
      {"::fffe:127.0.0.1", HTS_FALSE},
      /* IPv4 inside IPv6: judged as the IPv4 address */
      {"::127.0.0.2", HTS_TRUE},
      {"::10.0.0.1", HTS_TRUE},
      {"::8.8.8.8", HTS_FALSE},
      {"::1:7f00:2", HTS_FALSE},
      {"::ffff:0:127.0.0.2", HTS_TRUE},
      {"::ffff:0:8.8.8.8", HTS_FALSE},
      {"::ffff:1:127.0.0.2", HTS_FALSE},
      {"64:ff9b::127.0.0.2", HTS_TRUE},
      {"64:ff9b::10.0.0.1", HTS_TRUE},
      {"64:ff9b::8.8.8.8", HTS_FALSE},
      {"64:ff9b:0:0:0:1:7f00:2", HTS_FALSE},
      {"64:ff9a::127.0.0.2", HTS_FALSE},
      {"64:ff9b:1::", HTS_TRUE},
      {"64:ff9b:1:ffff:ffff:ffff:ffff:ffff", HTS_TRUE},
      {"64:ff9b:2::", HTS_FALSE},
      {"2002:7f00:2::1", HTS_TRUE},
      {"2002:a00:1::", HTS_TRUE},
      {"2002:a9fe:a9fe::", HTS_TRUE},
      {"2002:a08:808::", HTS_TRUE}, /* 10.8.8.8 */
      {"2002:808:808::", HTS_FALSE},
      {"2003:7f00:2::", HTS_FALSE},
#endif
  };
  int failures = 0;
  size_t i;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    unsigned char raw[16];
    size_t len = 0;

    if (!addr_parse(cases[i].addr, raw, &len) ||
        hts_addr_is_local(hts_span_at((const char *) raw, len)) !=
            cases[i].private_) {
      printf("  FAIL addrclass: %s\n", cases[i].addr);
      failures = 1;
    }
  }
  /* an address of unknown length is refused */
  ST_CHECK(failures, hts_addr_is_local(hts_span_at("", 0)));
  ST_CHECK(failures, hts_addr_is_local(hts_span_at("\x08\x08\x08\x08\x08", 5)));
  {
    SOCaddr a;
    hts_span raw;

    SOCaddr_clear(a);
    ST_CHECK(failures, hts_addr_raw(&a).len == 0);
    a.m_addr.in.sin_family = AF_INET;
    memcpy(&a.m_addr.in.sin_addr, "\x0a\x01\x02\x03", 4);
    raw = hts_addr_raw(&a);
    ST_CHECK(failures,
             raw.len == 4 && memcmp(raw.p, "\x0a\x01\x02\x03", 4) == 0);
#if HTS_INET6 != 0
    /* a mapped address compares as its IPv4 form */
    SOCaddr_clear(a);
    a.m_addr.in6.sin6_family = AF_INET6;
    ST_CHECK(failures, inet_pton(AF_INET6, "::ffff:10.1.2.3",
                                 &a.m_addr.in6.sin6_addr) == 1);
    raw = hts_addr_raw(&a);
    ST_CHECK(failures,
             raw.len == 4 && memcmp(raw.p, "\x0a\x01\x02\x03", 4) == 0);
    ST_CHECK(failures,
             inet_pton(AF_INET6, "fe80::1", &a.m_addr.in6.sin6_addr) == 1);
    ST_CHECK(failures, hts_addr_raw(&a).len == 16);
#endif
  }
  return failures;
}

static int st_addrclass(httrackp *opt, int argc, char **argv) {
  return st_verdict("addr-class-selftest", addr_class_selftests());
}

static int st_dns(httrackp *opt, int argc, char **argv) {
  const int err = dns_selftests(opt);

  return st_verdict("dns-selftest", err);
}

static int st_dnsaddr(httrackp *opt, int argc, char **argv) {
  return st_verdict("dns-addr-selftest", dns_addr_selftests(opt));
}

static int st_dnsstatus(httrackp *opt, int argc, char **argv) {
  return st_verdict("dns-status-selftest", dns_status_selftests(opt));
}

static int st_dnstimeout(httrackp *opt, int argc, char **argv) {
  const int err = dns_timeout_selftests(opt);

  return st_verdict("dns-timeout-selftest", err);
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

const struct selftest_entry selftests_dns[] = {
    {"dns", "", "DNS resolver/cache self-test", st_dns},
    {"dnsaddr", "",
     "a fallback's working address is tried first next time, and a cached "
     "failure says so",
     st_dnsaddr},
    {"dnstimeout", "", "a slow DNS resolve is bounded and holds no lock",
     st_dnstimeout},
    {"dnsstatus", "", "each DNS outcome reports its own status and message",
     st_dnsstatus},
    {"addrclass", "",
     "private, loopback and link-local addresses are told from public ones",
     st_addrclass},
    {NULL, NULL, NULL, NULL},
};
