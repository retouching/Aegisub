# Packages an already compiled build directory configured with --prefix=/usr:
#   rpmbuild -bb --define "builddir_meson $PWD/build" packages/rpm/aegisub-sakiko.spec
%{!?builddir_meson: %{error:builddir_meson must be the path of the Meson build directory}}
%global debug_package %{nil}

Name:           aegisub-sakiko
Version:        %(meson introspect --projectinfo %{builddir_meson} | python3 -c 'import json, sys; print(json.load(sys.stdin)["version"])')
# The version string is <revision>-<branch>-<commit>, and a release can't contain dashes
Release:        %(awk -F'"' '/BUILD_GIT_VERSION_STRING/ { print $2 }' %{builddir_meson}/git_version.h | tr -- - .)
Summary:        Aegisub Sakiko Edition, a subtitle editor
License:        BSD-3-Clause AND ISC AND MIT
URL:            https://aegisub.org/
Requires:       hicolor-icon-theme
Provides:       aegisub = %{version}-%{release}
# Same files as the regular package
Conflicts:      aegisub

%description
Aegisub is a tool for creating and modifying subtitles. This is a custom build
that replaces the regular Aegisub package.

%install
DESTDIR=%{buildroot} meson install -C %{builddir_meson} --no-rebuild --skip-subprojects
install -Dm644 %{_sourcedir}/LICENCE %{buildroot}%{_licensedir}/%{name}/LICENCE
%find_lang aegisub

%files -f aegisub.lang
%license %{_licensedir}/%{name}/
%{_bindir}/aegisub
%{_bindir}/aegisub-mcp
%{_datadir}/aegisub/
%{_datadir}/applications/org.aegisub.Aegisub.desktop
%{_datadir}/metainfo/org.aegisub.Aegisub.metainfo.xml
%{_datadir}/icons/hicolor/*/apps/org.aegisub.Aegisub.*
