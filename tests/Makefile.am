# configure globs tests/[0-9]*_*.test into this, so adding a test edits no shared
# file. Not a make $(wildcard): automake word-splits TESTS at automake time and
# emits a broken per-word rule for each.
TESTS = @TESTS_LIST@

# Committed binary fixture read by 01_zlib-cache-golden.test. List it
# explicitly: automake does not expand wildcards in EXTRA_DIST, so a glob would
# silently drop it from the dist tarball and break "make distcheck".
EXTRA_DIST = $(TESTS) renamefail.c threadattrfail.c gaistall.c nobacktrace.c altstackprobe.c nopieprobe.c printnumprobe.c closetrack.c ftpcancel.c stopresume.c seekfail.c pubheaderlayout.c chainplug.c sendheadrefuse.c preprocessnopage.c refuseprobe.c refuselink.c skiptest.c mirrorverdict.c transferpoll.c browserlogin-consumer.c browserlogin/README.md browserlogin/COVERAGE.md browserlogin/automation.js browserlogin/htsbrowserlogin_test.h browserlogin/blserver.py browserlogin/selftest.py browserlogin/selftest.sh browserlogin/testcert.pem browserlogin/testkey.pem run-all-tests.sh check-test-names.sh \
	proxy-https-server.py socks5-server.py proxy-connect-server.py \
	proxytestlib.py testserverlib.py tls-stall-server.py warc-validate.py wacz-validate.py \
	header-injection-server.py header-injection-check.py \
	postfile-server.py bundle-server.py \
	status-line-server.py retry-after-server.py challenge-server.py \
	clean-urls-redirect-server.py clean-urls-site-server.py clean-urls-serve.py \
	pty-resize.py ttyrun.py test-timeout.sh png-colors.py \
	local-crawl.sh local-server.py ftp-server.py testlib.sh proclib.sh \
	webhttracklib.sh httpclient.py webtestlib.py crawllib.sh arclib.sh \
	guide-image-check.py check-subshell-errexit.py check-log-logins.py \
	ci-windows-suite.sh ci-suite-stage.sh ci-windows-watchdog.ps1 install-headers-sweep.sh \
	wsl2-exe-shim.sh \
	server.crt server.key other.crt other.key \
	server-root/simple/basic.html server-root/simple/link.html \
	server-root/stripquery/index.html server-root/stripquery/a.html \
	server-root/stripname/index.html server-root/stripname/old.html \
	server-root/stripname/style.css \
	server-root/hostalias/index.html server-root/hostalias/a.html \
	server-root/hostalias/b.html server-root/hostalias/c.html \
	server-root/hostalias/e.html \
	server-root/fraglink/index.html server-root/fraglink/target.html \
	server-root/extplaceholder/index.html \
	server-root/quoteurl/index.html server-root/quoteurl/page.html \
	server-root/appletscheme/index.html \
	server-root/abslogin/index.html \
	server-root/entfrag/index.html server-root/entfrag/a.txt server-root/entfrag/b.txt server-root/entfrag/c.txt \
	server-root/entfrag/d.txt server-root/entfrag/e.txt server-root/entfrag/f-1.txt server-root/entfrag/g.txt \
	server-root/entfrag/h.txt server-root/entfrag/i.txt server-root/entfrag/j.txt server-root/entfrag/k.txt \
	server-root/entfrag/l.txt \
	fixtures/cache-golden/hts-cache/new.zip \
	install-manifest.txt \
	3157_installed-header-macros.txt \
	2423_export-list.txt \
	tag-read-cases.txt \
	tag-read-attrwalk.txt \
	tag-read-corpus.txt \
	tag-read-hand.txt \
	tag-read-probes.txt \
	tag-html5lib-cases.txt \
	62_lang-identical-ok.tsv \
	62_lang-linebreaks.counts \
	62_lang-list-keys.txt \
	834_engine-entities-sweep.pairs \
	topindex.golden

TESTS_ENVIRONMENT =
TESTS_ENVIRONMENT += PATH=$(top_builddir)/src$(PATH_SEPARATOR)$$PATH
# note: libtool should handle that
### TESTS_ENVIRONMENT += $(SHLIBPATH_VAR)="$(top_builddir)/src/$(LT_CV_OBJDIR)$${$(SHLIBPATH_VAR):+$(PATH_SEPARATOR)}$$$(SHLIBPATH_VAR)"
TESTS_ENVIRONMENT += HTTPS_SUPPORT=$(HTTPS_SUPPORT)
TESTS_ENVIRONMENT += BROTLI_ENABLED=$(BROTLI_ENABLED)
TESTS_ENVIRONMENT += ZSTD_ENABLED=$(ZSTD_ENABLED)
TESTS_ENVIRONMENT += V6_SUPPORT=$(V6_SUPPORT)
# Asserted by 146_bash-shell.test.
TESTS_ENVIRONMENT += BASH_SHELL=$(BASH_SHELL)
TESTS_ENVIRONMENT += top_srcdir=$(top_srcdir)
TESTS_ENVIRONMENT += abs_top_srcdir=$(abs_top_srcdir)
TESTS_ENVIRONMENT += abs_top_builddir=$(abs_top_builddir)
TESTS_ENVIRONMENT += CONFIGURED_DATADIR=$(datadir)
TESTS_ENVIRONMENT += CONFIGURED_LIBDIR=$(libdir)
TESTS_ENVIRONMENT += CONFIGURED_BINDIR=$(bindir)
TESTS_ENVIRONMENT += CONFIGURED_SYSCONFDIR=$(sysconfdir)
# 225_install-manifest.test folds these back out of the staged paths.
TESTS_ENVIRONMENT += CONFIGURED_MANDIR=$(mandir)
TESTS_ENVIRONMENT += CONFIGURED_DOCDIR=$(docdir)
TESTS_ENVIRONMENT += CONFIGURED_HTMLDIR=$(htmldir)
TESTS_ENVIRONMENT += ORIGIN_RPATH=$(ORIGIN_RPATH)
# 225 and 376 both read what --disable-example-libs did to the install.
TESTS_ENVIRONMENT += EXAMPLE_LIBS=$(EXAMPLE_LIBS)
TESTS_ENVIRONMENT += SELFTESTS=$(SELFTESTS)
# 222_pkgconfig-consumer.test asserts the staged .pc against these, and both
# sides of the gate deciding whether it hands a consumer an rpath.
TESTS_ENVIRONMENT += CONFIGURED_PREFIX=$(prefix)
TESTS_ENVIRONMENT += CONFIGURED_INCLUDEDIR=$(includedir)
TESTS_ENVIRONMENT += PKGCONFIG_RPATH=$(PKGCONFIG_RPATH)
TESTS_ENVIRONMENT += MAKE="$(MAKE)"
# 205_install-headers.test compiles the installed headers with the build's compiler.
# CPPFLAGS carries the dependency include paths a consumer needs too: brew's
# openssl is keg-only, so htsbasenet.h finds <openssl/ssl.h> only through it.
TESTS_ENVIRONMENT += CC="$(CC)"
TESTS_ENVIRONMENT += TEST_CPPFLAGS="$(CPPFLAGS)"
# 331_fortify-source.test rebuilds a fortifiable probe with the build's own
# flags, and skips when configure found no usable level.
TESTS_ENVIRONMENT += TEST_CFLAGS="$(CFLAGS)"
TESTS_ENVIRONMENT += FORTIFY_SOURCE_LEVEL=$(FORTIFY_SOURCE_LEVEL)
# 218_crash-nopie-frames.test and 372_crash-signal-number.test link the crash
# printer standalone, which calls dladdr() and, where backtrace() itself needs
# a library (Termux's -landroid-execinfo), BACKTRACE_LIBS too.
TESTS_ENVIRONMENT += DL_LIBS="$(DL_LIBS)"
TESTS_ENVIRONMENT += BACKTRACE_LIBS="$(BACKTRACE_LIBS)"
# 207_install-headers-symbols.test links a consumer probe against it; absent on a
# static-only build and named .dylib on macOS, where that ELF-only test skips.
TESTS_ENVIRONMENT += HTTRACK_SHLIB=$(abs_top_builddir)/src/$(LT_CV_OBJDIR)/libhttrack.so
# 449_plugin-postprocess-example.test dlopen()s this shipped example, suffix
# included by the test since libtool names it .dylib on macOS.
TESTS_ENVIRONMENT += CHANGECONTENT_LIB=$(abs_top_builddir)/libtest/$(LT_CV_OBJDIR)/libchangecontent
# 506_example-libs-bounds.test plugs these two to check they refuse arguments
# that used to overflow their fields.
TESTS_ENVIRONMENT += FILENAME2_LIB=$(abs_top_builddir)/libtest/$(LT_CV_OBJDIR)/libfilename2
TESTS_ENVIRONMENT += CONTENTFILTER_LIB=$(abs_top_builddir)/libtest/$(LT_CV_OBJDIR)/libcontentfilter
TESTS_ENVIRONMENT += BASELINKS_LIB=$(abs_top_builddir)/libtest/$(LT_CV_OBJDIR)/libbaselinks
TESTS_ENVIRONMENT += LISTLINKS_LIB=$(abs_top_builddir)/libtest/$(LT_CV_OBJDIR)/liblistlinks
TESTS_ENVIRONMENT += RENAMEFAIL_LA=$(abs_builddir)/librenamefail.la
TESTS_ENVIRONMENT += RENAMEFAIL_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/librenamefail.so
TESTS_ENVIRONMENT += THREADATTRFAIL_LA=$(abs_builddir)/libthreadattrfail.la
TESTS_ENVIRONMENT += THREADATTRFAIL_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libthreadattrfail.so
TESTS_ENVIRONMENT += GAISTALL_LA=$(abs_builddir)/libgaistall.la
TESTS_ENVIRONMENT += GAISTALL_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libgaistall.so
TESTS_ENVIRONMENT += NOBACKTRACE_LA=$(abs_builddir)/libnobacktrace.la
TESTS_ENVIRONMENT += NOBACKTRACE_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libnobacktrace.so
TESTS_ENVIRONMENT += ALTSTACKPROBE_LA=$(abs_builddir)/libaltstackprobe.la
TESTS_ENVIRONMENT += ALTSTACKPROBE_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libaltstackprobe.so
TESTS_ENVIRONMENT += CLOSETRACK_LA=$(abs_builddir)/libclosetrack.la
TESTS_ENVIRONMENT += CLOSETRACK_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libclosetrack.so
TESTS_ENVIRONMENT += FTPCANCEL_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libftpcancel.so
TESTS_ENVIRONMENT += STOPRESUME_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libstopresume.so
# 522_plugin-sendhead-refused.test loads this through --wrapper.
TESTS_ENVIRONMENT += SENDHEADREFUSE_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libsendheadrefuse.so
# 2406_plugin-preprocess-nopage.test loads this through --wrapper.
TESTS_ENVIRONMENT += PREPROCESSNOPAGE_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libpreprocessnopage.so
# 2585_plugin-probe-abort-no-empty-name.test loads this through --wrapper.
TESTS_ENVIRONMENT += REFUSEPROBE_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/librefuseprobe.so
# 2838_testlinks.test loads this through --wrapper.
TESTS_ENVIRONMENT += REFUSELINK_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/librefuselink.so
# Skip-pressing wrapper for 3057.
TESTS_ENVIRONMENT += SKIPTEST_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libskiptest.so
TESTS_ENVIRONMENT += SEEKFAIL_LA=$(abs_builddir)/libseekfail.la
TESTS_ENVIRONMENT += SEEKFAIL_LIB=$(abs_builddir)/$(LT_CV_OBJDIR)/libseekfail.so
TESTS_ENVIRONMENT += STRINGOOM_BIN=$(abs_builddir)/stringoom$(EXEEXT)
# 465_local-mirror-completed.test drives a real mirror through libhttrack;
# libtool names this a wrapper script, which is what has to be run.
TESTS_ENVIRONMENT += MIRRORVERDICT_BIN=$(abs_builddir)/mirrorverdict$(EXEEXT)
TESTS_ENVIRONMENT += TRANSFERPOLL_BIN=$(abs_builddir)/transferpoll$(EXEEXT)
TESTS_ENVIRONMENT += BLSUITE_BIN=$(abs_builddir)/blsuite$(EXEEXT)
# 215_engine-datadir-ospath.test runs the engine from a copy, so it needs the
# real binary rather than the libtool wrapper script, plus the loader variable
# libtool picked for this platform.
TESTS_ENVIRONMENT += HTTRACK_BIN=$(abs_top_builddir)/src/$(LT_CV_OBJDIR)/httrack$(EXEEXT)
# Where libtool puts the real binary when no shared library is built, since a
# --disable-shared tree has no $(LT_CV_OBJDIR) at all (#1744). In a shared tree
# this path is the wrapper script, so engine_binary() prefers the one above.
TESTS_ENVIRONMENT += HTTRACK_BIN_STATIC=$(abs_top_builddir)/src/httrack$(EXEEXT)
TESTS_ENVIRONMENT += HTTRACK_LIBDIR=$(abs_top_builddir)/src/$(LT_CV_OBJDIR)
TESTS_ENVIRONMENT += SHLIBPATH_VAR=$(SHLIBPATH_VAR)
# The shim directory test-timeout.sh puts on PATH under a sanitizer.
TESTS_ENVIRONMENT += HTTRACK_STDERR_WRAP_DIR=$(abs_builddir)/$(STDERR_WRAP_DIR)
TESTS_ENVIRONMENT += HTTRACK_STDERR_WRAP_EXE=$(abs_builddir)/stderrwrap$(EXEEXT)

# rename() interposer for 01_engine-renameover.test; -rpath is what makes
# libtool build a shared module rather than a static-only convenience library.
check_LTLIBRARIES = librenamefail.la libthreadattrfail.la \
	libnobacktrace.la libaltstackprobe.la libclosetrack.la libftpcancel.la \
	libstopresume.la \
	libseekfail.la libsendheadrefuse.la libpreprocessnopage.la libgaistall.la \
	librefuseprobe.la librefuselink.la libskiptest.la
librenamefail_la_SOURCES = renamefail.c
librenamefail_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
librenamefail_la_LIBADD = $(DL_LIBS)

# pthread_create() interposer for 113_engine-threadattr-leak.test
libthreadattrfail_la_SOURCES = threadattrfail.c
libthreadattrfail_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
libthreadattrfail_la_LIBADD = $(DL_LIBS)

# getaddrinfo() staller for 527_local-maxtime-dns-stall.test
libgaistall_la_SOURCES = gaistall.c
libgaistall_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
libgaistall_la_LIBADD = $(DL_LIBS)

# backtrace() interposer for 143_engine-backtrace-empty.test
libnobacktrace_la_SOURCES = nobacktrace.c
libnobacktrace_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)

# alt-stack observer for 181_altstack-honoured.test and 183_altstack-worker.test
libaltstackprobe_la_SOURCES = altstackprobe.c
libaltstackprobe_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
libaltstackprobe_la_LIBADD = $(DL_LIBS)

# close() observer for 253_local-ftp-close-once.test
libclosetrack_la_SOURCES = closetrack.c
libclosetrack_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
libclosetrack_la_LIBADD = $(DL_LIBS)

# per-link cancel driver for 253_local-ftp-close-once.test
libftpcancel_la_SOURCES = ftpcancel.c
libftpcancel_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
libftpcancel_la_LIBADD = $(DL_LIBS) -lpthread

# stop driver for 444_local-stop-keeps-resume.test
libstopresume_la_SOURCES = stopresume.c
libstopresume_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
libstopresume_la_LIBADD = $(DL_LIBS) -lpthread

# fseeko() ceiling for 351_engine-warc-cache-io.test
libseekfail_la_SOURCES = seekfail.c
libseekfail_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
libseekfail_la_LIBADD = $(DL_LIBS)

# sendhead hook that refuses the request, for
# 522_plugin-sendhead-refused.test. A plugin, not an interposer, so it needs
# the engine headers and hts_malloc() out of libhttrack.
libsendheadrefuse_la_SOURCES = sendheadrefuse.c
libsendheadrefuse_la_CPPFLAGS = -I$(top_srcdir)/src @DEFAULT_CFLAGS@ \
	@THREADS_CFLAGS@ @V6_FLAG@ @LFS_FLAG@
libsendheadrefuse_la_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)
libsendheadrefuse_la_LIBADD = $(top_builddir)/src/libhttrack.la \
	$(THREADS_LIBS) $(SOCKET_LIBS)

# preprocess hook storing no page, for 2406_plugin-preprocess-nopage.test.
libpreprocessnopage_la_SOURCES = preprocessnopage.c
libpreprocessnopage_la_CPPFLAGS = $(libsendheadrefuse_la_CPPFLAGS)
libpreprocessnopage_la_LDFLAGS = $(libsendheadrefuse_la_LDFLAGS)
libpreprocessnopage_la_LIBADD = $(libsendheadrefuse_la_LIBADD)

# loop callback aborting a post-stop type probe, for 2585.
librefuseprobe_la_SOURCES = refuseprobe.c
librefuseprobe_la_CPPFLAGS = $(libsendheadrefuse_la_CPPFLAGS)
librefuseprobe_la_LDFLAGS = $(libsendheadrefuse_la_LDFLAGS)
librefuseprobe_la_LIBADD = $(libsendheadrefuse_la_LIBADD)

# check_link callback refusing chosen links, for 2838.
librefuselink_la_SOURCES = refuselink.c
librefuselink_la_CPPFLAGS = $(libsendheadrefuse_la_CPPFLAGS)
librefuselink_la_LDFLAGS = $(libsendheadrefuse_la_LDFLAGS)
librefuselink_la_LIBADD = $(libsendheadrefuse_la_LIBADD)

# Skip-pressing wrapper for 3057.
libskiptest_la_SOURCES = skiptest.c
libskiptest_la_CPPFLAGS = $(libsendheadrefuse_la_CPPFLAGS)
libskiptest_la_LDFLAGS = $(libsendheadrefuse_la_LDFLAGS)
libskiptest_la_LIBADD = $(libsendheadrefuse_la_LIBADD)

# realloc stub for 152_engine-string-oom.test; links nothing, so it stays a
# plain binary rather than a libtool wrapper script.
check_PROGRAMS = stringoom stderrwrap mirrorverdict transferpoll blsuite
stringoom_SOURCES = stringoom.c
stringoom_CPPFLAGS = -I$(top_srcdir)/src

# Embedder's view of the mirror verdict, for 465_local-mirror-completed.test:
# links libhttrack and reads it through the installed headers only.
mirrorverdict_SOURCES = mirrorverdict.c
mirrorverdict_CPPFLAGS = -I$(top_srcdir)/src @DEFAULT_CFLAGS@ @THREADS_CFLAGS@ \
	@V6_FLAG@ @LFS_FLAG@
mirrorverdict_LDADD = $(top_builddir)/src/libhttrack.la $(THREADS_LIBS) \
	$(SOCKET_LIBS)

# A GUI's poll of hts_get_transfers() from its own thread, for
# 2676_local-transfer-poll.test.
transferpoll_SOURCES = transferpoll.c
transferpoll_CPPFLAGS = $(mirrorverdict_CPPFLAGS)
transferpoll_LDADD = $(mirrorverdict_LDADD)

# Browser login conformance suite with its built-in fake backend, for
# 3125_browser-login-conformance.test.
blsuite_SOURCES = browserlogin/blsuite_main.c browserlogin/blsuite.c \
	browserlogin/blsuite.h browserlogin/blfake.c browserlogin/blfake.h \
	browserlogin/blhttp.c browserlogin/blhttp.h
blsuite_CPPFLAGS = -I$(top_srcdir)/src -I$(srcdir)/browserlogin \
	-DBLSUITE_WITH_FAKE @DEFAULT_CFLAGS@ @THREADS_CFLAGS@ @V6_FLAG@ @LFS_FLAG@
blsuite_LDADD = $(THREADS_LIBS) $(OPENSSL_LIBS) $(SOCKET_LIBS) $(DL_LIBS)

# Body of the PATH shims below.
stderrwrap_SOURCES = stderrwrap.c

# PATH shims the sanitizer legs run the engine through, so a UBSan report only
# its stderr carries survives a test that redirects it. Built always, prepended
# only when HTTRACK_STDERR_CAPTURE_DIR names a directory (test-timeout.sh).
STDERR_WRAP_DIR = stderr-wrap
check_SCRIPTS = $(STDERR_WRAP_DIR)/httrack $(STDERR_WRAP_DIR)/htsserver \
	$(STDERR_WRAP_DIR)/proxytrack

$(check_SCRIPTS): Makefile stderrwrap$(EXEEXT)
	$(AM_V_GEN)$(MKDIR_P) $(STDERR_WRAP_DIR) && \
	  prog=`echo $@ | sed 's|.*/||'` && \
	  { echo '#!/bin/sh'; \
	    echo "exec $(abs_builddir)/stderrwrap$(EXEEXT) $(abs_top_builddir)/src/$$prog$(EXEEXT) \"\$$@\""; \
	  } >$@ && chmod +x $@

clean-local:
	-rm -rf $(STDERR_WRAP_DIR) root-bin

TEST_EXTENSIONS = .test
# Run tests through bash, so they work on a noexec tree without an exec bit.
# test-timeout.sh fails a wedged test by name, unless HTTRACK_TEST_TIMEOUT=0.
TEST_LOG_COMPILER = $(BASH_SHELL) $(srcdir)/test-timeout.sh
