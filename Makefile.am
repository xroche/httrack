
SUBDIRS = src man m4 libtest templates lang html tests fuzz

ACLOCAL_AMFLAGS = -I m4

EXTRA_DIST = INSTALL.Linux \
		gpl-fr.txt license.txt license-psl.txt greetings.txt history.txt \
		httrack-doc.html lang.def README.md PACKAGING.md tools/mkdeb.sh \
		tools/macos-app.sh tools/macos-bundle.sh tools/macos-release.sh \
		tools/httrack-launcher.c \
		tools/Info.plist.in tools/HTTrack.icns \
		bootstrap build.sh doc/winprofile-ini.md \
		data/winprofile-escapes.tsv \
		tools/gen-winprofile-keys.py \
		lang/lang-symbols.tsv tools/gen-lang-def.py \
		tools/psl-gen.py \
		tools/doc-chrome.py \
		tools/check-includes.py \
		tools/check-comments.py \
		tools/check-api-lint.py \
		tools/tagtok.py tools/tag-read-diff.py tools/html5lib-tag-cases.py \
		tools/check-config-h.py \
		tools/ci-sanitizer-report.sh \
		tools/ci-test-log.sh \
		tools/tsan-suppressions.txt \
		tools/downstream-drift.sh \
		tools/windows-kill-grade.sh \
		tools/windows-install.ps1 \
		tools/ci-scope.sh \
		tools/ci-scope-pr.sh \
		tools/hurd-vm.sh \
		tools/parser-diff.sh \
		$(PARSER_CORPUS_LIST)

# The winprofile.ini key table, for front ends that map the keys themselves.
winprofiledir = $(datadir)/httrack
dist_winprofile_DATA = data/winprofile-keys.tsv

# The licenses of the code built into libhttrack, for front ends that bundle it.
# tools/windows-install.ps1 writes the same file on Windows.
noticesdir = $(docdir)
notices_DATA = THIRD-PARTY-NOTICES.txt
CLEANFILES = THIRD-PARTY-NOTICES.txt
# The tarball carries no debian/, so it ships debian/copyright under this name.
DEBIAN_COPYRIGHT = copyright-debian.txt
find_copyright = c=$(srcdir)/debian/copyright; test -r $$c || c=$(srcdir)/$(DEBIAN_COPYRIGHT)
THIRD-PARTY-NOTICES.txt: $(srcdir)/license.txt $(srcdir)/license-psl.txt
	$(AM_V_GEN)$(find_copyright); rule=`printf '%078d' 0 | tr 0 =`; \
	section() { printf '%s\n%s\n%s\n\n' "$$rule" "$$1" "$$rule" && cat "$$2" && echo; }; \
	{ section "httrack (libhttrack, httrack)" $$c && \
	  section "httrack: GNU General Public License, version 3" $(srcdir)/license.txt && \
	  section "httrack: Public Suffix List" $(srcdir)/license-psl.txt; } >$@-t && mv $@-t $@

dist-hook:
	$(find_copyright); cp $$c $(distdir)/$(DEBIAN_COPYRIGHT)

# The suite's staged installs serialise on this; a killed holder leaves it behind.
clean-local:
	-rm -f $(builddir)/.install-lock

# Build the signed Debian packages from a clean source export. Pass the signing
# key and other options through DEB_FLAGS, e.g.:
#   make deb DEB_FLAGS="--key BB71C7E6CB1AD8FAF53FE42A60C3AA7180598EFB"
# See tools/mkdeb.sh --help for all options. Not $(SHELL): mkdeb.sh is bash, and dash chokes (#891).
DEB_FLAGS =
deb:
	$(BASH_SHELL) $(top_srcdir)/tools/mkdeb.sh $(DEB_FLAGS)
.PHONY: deb

# Assemble the macOS application bundle from an installed prefix, e.g.
#   make macos-app APP_FLAGS="--prefix /tmp/inst --out /tmp"
APP_FLAGS =
macos-app:
	$(SHELL) $(top_srcdir)/tools/macos-app.sh --plist tools/Info.plist \
		--icon $(top_srcdir)/tools/HTTrack.icns $(APP_FLAGS)
.PHONY: macos-app

# Sign, notarize and pack that bundle into the DMG we publish, e.g.
#   make macos-release RELEASE_FLAGS="--app /tmp/HTTrack.app --identity ABCD1234 \
#       --notary-key AuthKey.p8 --notary-key-id KEYID --notary-issuer ISSUERID"
# See tools/macos-release.sh for the rest; .github/workflows/macos-release.yml runs it.
RELEASE_FLAGS =
macos-release:
	$(SHELL) $(top_srcdir)/tools/macos-release.sh $(RELEASE_FLAGS)
.PHONY: macos-release
