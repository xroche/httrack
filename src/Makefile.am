DevIncludesdir = $(includedir)/httrack
DevIncludes_DATA = \
	httrack-library.h \
	htsglobal.h \
	htsopt.h \
	htswrap.h \
	htsconfig.h \
	../htsfeatures.h \
	htsmodules.h \
	htsbasenet.h \
	htsnet.h \
	htsbauth.h \
	htsdefines.h \
	htsstrings.h \
	htsarrays.h \
	htssafe.h \
	htsbrowserlogin.h

# What hands a consumer the include path and the rpath the @rpath id needs (#978).
pkgconfigdir = $(libdir)/pkgconfig
pkgconfig_DATA = libhttrack.pc

AM_CPPFLAGS = \
	-DHTS_INTERNAL_BUILD \
	@DEFAULT_CFLAGS@ \
	@THREADS_CFLAGS@ \
	@V6_FLAG@ \
	@LFS_FLAG@ \
	-DPREFIX=\""$(prefix)"\" \
	-DSYSCONFDIR=\""$(sysconfdir)"\" \
	-DBINDIR=\""$(bindir)"\" \
	-DDATADIR=\""$(datadir)"\" \
	-DLIBDIR=\""$(libdir)"\" \
	-I"$(abs_srcdir)" \
	-I"$(abs_srcdir)/coucal"

AM_LDFLAGS = \
	@DEFAULT_LDFLAGS@

bin_PROGRAMS = proxytrack httrack htsserver

httrack_SOURCES = httrack.c htsbacktrace.c htsbacktrace.h
# $(DL_LIBS): dladdr() in the crash handler, still in libdl on pre-2.34 glibc.
httrack_LDADD = $(THREADS_LIBS) $(DL_LIBS) $(BACKTRACE_LIBS) libhttrack.la
htsserver_LDADD = $(THREADS_LIBS) $(SOCKET_LIBS) libhttrack.la
proxytrack_LDADD = $(THREADS_LIBS) $(SOCKET_LIBS)

httrack_CFLAGS = $(AM_CFLAGS) $(CFLAGS_PIE)
# -DHTS_NO_LIBHTTRACK: see htsnet.h's HTSNET_API guard.
proxytrack_CFLAGS = $(AM_CFLAGS) $(CFLAGS_PIE) -DZLIB_CONST -DHTS_INTHASH_USES_MD5 -DHTS_NO_LIBHTTRACK
htsserver_CFLAGS = $(AM_CFLAGS) $(CFLAGS_PIE) -DZLIB_CONST -DHTS_INTHASH_USES_MD5

# @RPATH_ORIGIN_LDFLAGS@ makes a copied tree find libhttrack next to it (#906),
# pairing on Darwin with the dylib's @rpath id (#978); proxytrack needs none of it.
httrack_LDFLAGS = $(AM_LDFLAGS) $(LDFLAGS_PIE) @RPATH_ORIGIN_LDFLAGS@
proxytrack_LDFLAGS = $(AM_LDFLAGS) $(LDFLAGS_PIE)
htsserver_LDFLAGS = $(AM_LDFLAGS) $(LDFLAGS_PIE) @RPATH_ORIGIN_LDFLAGS@

lib_LTLIBRARIES = libhttrack.la

htsserver_SOURCES = htsserver.c htsserver.h htsweb.c htsweb.h htsstats.h \
	htsrandom.c htsrandom.h \
	htscmdline.c htscmdline.h \
	htslines.c htslines.h htsbuf.h \
	htsurlport.c htsurlport.h htsescape.c htsescape.h \
	htsshared.c htsshared.h
proxytrack_SOURCES = proxy/main.c \
	proxy/proxytrack.c proxy/store.c \
	htsurlport.c htsurlport.h htsdate.c htsdate.h htsctype.h htsnet.c htscachecodec.h \
	htsshared.c htsshared.h \
	coucal/coucal.c htsmd5.c md5.c \
	minizip/ioapi.c minizip/mztools.c minizip/unzip.c minizip/zip.c

whttrackrundir = $(bindir)
whttrackrun_SCRIPTS = webhttrack

# $(datadir) only expands at make time, so substitute here rather than through
# AC_CONFIG_FILES (#887). The version is the dashed one --version prints.
webhttrack: webhttrack.in htsglobal.h Makefile
	$(AM_V_GEN)v=`$(SED) -n 's/^#define HTTRACK_VERSION "\(.*\)"$$/\1/p' $(srcdir)/htsglobal.h` \
		&& test -n "$$v" \
		&& $(SED) -e 's|@datadir[@]|$(datadir)|g' -e "s|@HTTRACK_VERSION[@]|$$v|g" \
		$(srcdir)/webhttrack.in >$@.tmp \
		&& chmod +x $@.tmp && mv -f $@.tmp $@
CLEANFILES = webhttrack

libhttrack_la_SOURCES =  htscore.c htsusercmd.c htsmhtml.c htsparse.c htsmirror.c htsback.c htscache.c \
	htscatchurl.c htsfetch.c htspsl.c htspsl_data.c htsfilters.c htsftp.c htshash.c htscoucal.c \
	htscmdline.c htshelp.c htsbase.c htsdns.c htslib.c htsmime.c htssecret.c htslines.c htsurlport.c htsdate.c htscoremain.c htsshared.c \
	htsname.c htsrobots.c htstools.c htsrandom.c htswizard.c \
	htsalias.c htsthread.c htsindex.c htsbauth.c htscookiefile.c htsbundle.c \
	htscrashtest.c \
	htsmd5.c htsnet.c htscodec.c htswarc.c htschanges.c htsmanifest.c htsevents.c htspatterns.c htscontrol.c htstag.c htsrun.c htssinglefile.c htssitemap.c htsproxy.c htszlib.c htswrap.c htsconcat.c \
	htsmodules.c htscharset.c punycode.c htsencoding.c htsescape.c htssniff.c \
	htssandbox.c htswinprofile.c \
	md5.c \
	minizip/ioapi.c minizip/mztools.c minizip/unzip.c minizip/zip.c \
	hts-indextmpl.h htsalias.h htsback.h htsbase.h htsctype.h htssafe.h htsdate.h \
	htsbasenet.h htsbauth.h htscookiefile.h htsbundle.h htscache.h htscachecodec.h htscookie_selftest.h \
	htsselftest.h htsselftest_int.h htsselftest_util.h htscatchurl.h  \
	htscmdline.h htsconfig.h htscore.h htsparse.h htsmirror.h htscoremain.h htsdefines.h  \
	htsfilters.h htsftp.h htsglobal.h htshash.h coucal/coucal.h \
	htshelp.h htsindex.h htsio.h htslib.h htslines.h htsbuf.h htsurlport.h htsmd5.h \
	htsmodules.h htsname.h htsnet.h htsshared.h htssniff.h \
	htsopt.h htsrobots.h htsthread.h htswin32.h  \
	htscrashtest.h htstools.h htsrandom.h htswizard.h htswrap.h htscodec.h htswarc.h htschanges.h htsmanifest.h htsevents.h htspatterns.h htsengine.h htscontrol.h htstag.h htsrun.h htssinglefile.h htsfetch.h htspsl.h htssitemap.h htsproxy.h htszlib.h  \
	htsstrings.h htsarrays.h htsarena.h htsckd.h htsmono.h httrack-library.h \
	htssandbox.h htswinprofile.h \
	htscharset.h punycode.h htsencoding.h htsescape.h \
	htsentities.h htsentities.sh htsbasiccharsets.sh htscodepages.h \
	winprofile-keys.h \
	md5.h coucal/murmurhash3.h \
	minizip/crypt.h minizip/ints.h minizip/ioapi.h minizip/mztools.h \
	minizip/skipset.h minizip/unzip.h minizip/zip.h
libhttrack_la_LIBADD = $(THREADS_LIBS) $(ZLIB_LIBS) $(BROTLI_LIBS) $(ZSTD_LIBS) $(OPENSSL_LIBS) $(DL_LIBS) $(SOCKET_LIBS) $(ICONV_LIBS)
# HTS_INTERNAL_BYTECODE shows the engine-only half of the headers to the library.
libhttrack_la_CFLAGS = $(AM_CFLAGS) -DLIBHTTRACK_EXPORTS -DZLIB_CONST -DHTS_INTERNAL_BYTECODE
libhttrack_la_LDFLAGS = $(AM_LDFLAGS) -version-info $(VERSION_INFO)

# --disable-selftests leaves these out and defines HTS_NO_SELFTEST.
if SELFTESTS
libhttrack_la_SOURCES += htsselftest.c htsselftest_util.c \
	htsback_selftest.c htsbase_selftest.c htscache_selftest.c htsckd_selftest.c htscharset_selftest.c \
	htscmdline_selftest.c \
	htscookie_selftest.c htsdns_selftest.c htsfetch_selftest.c htspsl_selftest.c htsmanifest_selftest.c htsevents_selftest.c htspatterns_selftest.c htscontrol_selftest.c htstag_selftest.c htsrun_selftest.c \
	htssandbox_selftest.c \
	htsindex_selftest.c \
	htsbundle_selftest.c \
	htsfilters_selftest.c \
	htsheader_selftest.c htsio_selftest.c htslib_selftest.c \
	htslines_selftest.c \
	htsmhtml_selftest.c \
	htsmime_selftest.c htsname_selftest.c htsnet_selftest.c \
	htsopt_selftest.c htsparse_selftest.c htstools_selftest.c \
	htswarc_selftest.c \
	htswizard_selftest.c htswinprofile_selftest.c
endif

EXTRA_DIST = htsstats.h htsbrowserlogin.h webhttrack.in \
		version.rc \
		libhttrack.rc \
		httrack.rc \
		coucal/murmurhash3.h.diff \
		coucal/murmurhash3.h.orig \
		minizip/ioapi.c.diff \
		minizip/ioapi.h.diff \
		minizip/zip.c.diff \
		minizip/zip.h.diff \
		minizip/mztools.c.diff \
		minizip/unzip.c.diff \
		minizip/ioapi.c.orig \
		minizip/ioapi.h.orig \
		minizip/mztools.c.orig \
		minizip/unzip.c.orig \
		minizip/zip.c.orig \
		minizip/zip.h.orig \
		minizip/MiniZip64_Changes.txt \
		minizip/MiniZip64_info.txt \
		proxy/AUTHORS \
		proxy/COPYING \
		proxy/changelog.txt \
		proxy/proxystrings.h \
		proxy/proxytrack.h \
		proxy/store.h \
		coucal/LICENSE \
		coucal/Makefile \
		coucal/README.md \
		coucal/sample.c \
		coucal/tests.c \
		vcpkg.json \
		httrack.vcxproj \
		libhttrack.vcxproj \
		libhttrack.props \
		libhttrack-sources.mk \
		libhttrack-config.h.template \
		proxytrack.vcxproj \
		webhttrack.vcxproj
