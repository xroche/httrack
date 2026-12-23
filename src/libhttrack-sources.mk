# libhttrack's sources and defines for non-automake builds (ndk-build, plain make).
# Paths are relative to src. Add LIBHTTRACK_SELFTEST_SOURCES only when HTS_NO_SELFTEST is unset.
# Tests 2670 and 2671 keep this file, libhttrack.props and libhttrack-config.h.template in step.

LIBHTTRACK_SOURCES = \
	htsalias.c \
	htsback.c \
	htsbase.c \
	htsbauth.c \
	htsbundle.c \
	htscache.c \
	htscatchurl.c \
	htschanges.c \
	htscharset.c \
	htscmdline.c \
	htscodec.c \
	htsconcat.c \
	htscontrol.c \
	htscookiefile.c \
	htscore.c \
	htscoremain.c \
	htscoucal.c \
	htscrashtest.c \
	htsdate.c \
	htsdns.c \
	htsencoding.c \
	htsescape.c \
	htsevents.c \
	htsfetch.c \
	htsfilters.c \
	htsftp.c \
	htshash.c \
	htshelp.c \
	htsindex.c \
	htslib.c \
	htslines.c \
	htsmanifest.c \
	htsmd5.c \
	htsmhtml.c \
	htsmime.c \
	htsmirror.c \
	htsmodules.c \
	htsname.c \
	htsnet.c \
	htsparse.c \
	htspatterns.c \
	htsproxy.c \
	htspsl.c \
	htspsl_data.c \
	htsrandom.c \
	htsrobots.c \
	htsrun.c \
	htssandbox.c \
	htssecret.c \
	htsshared.c \
	htssinglefile.c \
	htssitemap.c \
	htssniff.c \
	htstag.c \
	htsthread.c \
	htstools.c \
	htsurlport.c \
	htsusercmd.c \
	htswarc.c \
	htswinprofile.c \
	htswizard.c \
	htswrap.c \
	htszlib.c \
	md5.c \
	minizip/ioapi.c \
	minizip/mztools.c \
	minizip/unzip.c \
	minizip/zip.c \
	punycode.c

LIBHTTRACK_SELFTEST_SOURCES = \
	htsback_selftest.c \
	htsbase_selftest.c \
	htsbundle_selftest.c \
	htscache_selftest.c \
	htscharset_selftest.c \
	htsckd_selftest.c \
	htscmdline_selftest.c \
	htscontrol_selftest.c \
	htscookie_selftest.c \
	htsdns_selftest.c \
	htsevents_selftest.c \
	htsfetch_selftest.c \
	htsfilters_selftest.c \
	htsheader_selftest.c \
	htsindex_selftest.c \
	htsio_selftest.c \
	htslib_selftest.c \
	htslines_selftest.c \
	htsmanifest_selftest.c \
	htsmhtml_selftest.c \
	htsmime_selftest.c \
	htsname_selftest.c \
	htsnet_selftest.c \
	htsopt_selftest.c \
	htsparse_selftest.c \
	htspatterns_selftest.c \
	htspsl_selftest.c \
	htsrun_selftest.c \
	htssandbox_selftest.c \
	htsselftest.c \
	htsselftest_util.c \
	htstag_selftest.c \
	htstools_selftest.c \
	htswarc_selftest.c \
	htswinprofile_selftest.c \
	htswizard_selftest.c

# Bare names: add -D or join with ; as your build system needs.
LIBHTTRACK_DEFINES = HTS_INTERNAL_BUILD HTS_INTERNAL_BYTECODE LIBHTTRACK_EXPORTS ZLIB_CONST
# Add these too when config.h sets HTS_LFS.
LIBHTTRACK_LFS_DEFINES = _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE _LARGEFILE64_SOURCE
