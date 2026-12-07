Name:		freej
Summary:	FreeJ video mixer for live composition, mixing and titling
Version:	2.0.0
Release:	1%{?dist}
Source:		freej-%{version}.tar.gz
URL:		https://dyne.org/freej/
License:	GPLv3
Group:		Applications/Multimedia
BuildRequires:  cmake >= 3.24
BuildRequires:  gcc-c++
BuildRequires:  perl-interpreter
BuildRequires:  python3
BuildRequires:  pkgconfig(sdl3) >= 3.4.20
BuildRequires:  pkgconfig(sdl3-image) >= 3.4.8
BuildRequires:  pkgconfig(sdl3-ttf) >= 3.2.2
BuildRequires:  pkgconfig(ogg)
BuildRequires:  pkgconfig(vorbis)
BuildRequires:  pkgconfig(vorbisenc)
BuildRequires:  pkgconfig(theora)
BuildRequires:  pkgconfig(libavcodec)
BuildRequires:  pkgconfig(libavformat)
BuildRequires:  pkgconfig(libavutil)
BuildRequires:  pkgconfig(libswscale)
BuildRequires:  pkgconfig(libswresample)
BuildRequires:  pkgconfig(libpipewire-0.3)
BuildRequires:  pkgconfig(fftw3)
BuildRequires:  pkgconfig(samplerate)
BuildRequires:  pkgconfig(liblo)
BuildRequires:  pkgconfig(shout)
BuildRequires:  pkgconfig(freetype2)
BuildRequires:  pkgconfig(fontconfig)
BuildRequires:  pkgconfig(x11)
BuildRequires:  pkgconfig(cairo)
BuildRequires:  pkgconfig(alsa)



%description
FreeJ is a digital instrument for video livesets, featuring realtime
rendering of multilayered video and chained effect filtering directly
on the screen. It supports Video4Linux devices and images and can apply
a chain of effect plugins to each layer.

%package devel
Summary: Headers for developing programs that will use freej
Group: Development/Libraries
Requires: %{name} = %{version}-%{release}

%description devel
This package contains the headers that programmers will need to develop
applications which will use libraries from freej.

%prep
%setup -q -n %{name}-%{version}%{?alphatag:.%{alphatag}}


%build
%cmake
%cmake_build

%install
%cmake_install

%check
%ctest

%files
%license COPYING
%{_bindir}/freej
%{_libdir}/libfreej.so.0*
%{_datadir}/doc/%{name}
%{_mandir}/man1/freej.1*

%files devel
%{_libdir}/libfreej.so
%{_includedir}/freej.h
%{_includedir}/freej_plugin.h
%{_includedir}/freej/
%{_libdir}/pkgconfig/freej.pc

%changelog
* Sat Aug 29 2009 Yaakov M. Nemoy <ynemoy@fedoraproject.org> - 1.0-3
- added ruby to %%files

* Sat Aug 29 2009 Yaakov M. Nemoy <ynemoy@fedoraproject.org> - 1.0-2
- updates %%files to go from lib dir to lib file

* Sat Aug 29 2009 Yaakov M. Nemoy <ynemoy@fedoraproject.org> - 1.0-1
- updates upstream and BRs

* Mon Apr  6 2009 Yaakov M. Nemoy <ynemoy@fedoraproject.org> - 0.10-12.20090406git.6ab131da4f54
- disables perl
- enables dynamic mmpeg and theora

* Mon Apr  6 2009 Yaakov M. Nemoy <ynemoy@fedoraproject.org> - 0.10-11.20090406git.4eb509638e9f
- fixes %%files section

* Sun Apr  5 2009 Yaakov M. Nemoy <ynemoy@fedoraproject.org> - 0.10-10.20090327git.8c19e5fadf51
- removes patches
- updates to git checkout
- enables python and perl bindings

* Tue Sep 23 2008 Yaakov M. Nemoy <loup@hexago.nl> - 0.10-9.20080726
- escaped macro in the changelog
- added patch to remove erros about nonexecutables with #!
- added (non-working) patch to remove warning about executable stack (more work needed upstream)

* Sun Sep 21 2008 Yaakov M. Nemoy <loup@hexago.nl> - 0.10-8.20080726
- removed explicit requires
- changed -devel's group to Dev/Libs
- Fixed the license to GPLv3 from GPL
- Removed a trailing . in the Summary.
- filled in a comment to explain the -j1 flag
- added docs to -devel package
- made BuildRoot compliant with Guidelines

* Sun Jul 26 2008 jeff <moe@blagblagblag.org> 0.10-7.20080726.blag.f9
- Requires: ffmpeg-libs
- BuildRequires: ffmpeg-devel

* Sun Jul 26 2008 jeff <moe@blagblagblag.org> 0.10-6.20080726.blag.f9
- Update to 20080726 which has ffmpeg fixes

* Sun Jul 20 2008 jeff <moe@blagblagblag.org> 0.10-5.20080720.blag.f9
- freej-20080720-with_skeleton.patch disables skeleton

* Sun Jul 20 2008 jeff <moe@blagblagblag.org> 0.10-4.20080720.blag.f9
- Update to 20080720 snapshot
- Requires: unicap
- BuildRequires: add gcc-c++ byacc flex bison unicap
- BuildRequires: remove libgoom2-devel
- Requires: remove SDL_goom libgoom2
- configure --without-goom
- %%{__make} -j1

* Sun Jun  1 2008 jeff <moe@blagblagblag.org> 0.10-0blag.f9
- Update to 0.10
- Add Requires: and BuildRequires:

* Mon Jan  1 2006 jeff <moe@blagblagblag.org> 0.8-0blag.fc6
- Update to 0.8
- Clean up spec

* Fri Mar 05 2004 jeff <moe@blagblagblag.org> 0.6-1blag.rh9
- Rebuild

* Wed Feb 04 2004 moe <moe@blagblagblag.org> 0.6-1blag.fc1
- Update to 0.6

* Fri Dec 19 2003 moe <moe@blagblagblag.org> 0.5.1-2blag.fc1
- Rebuild for fc1

* Tue Dec 02 2003 moe <moe@blagblagblag.org> 0.5.1-1blag
- Update to 0.5.1
- Remove pluggerpath patch

* Fri Oct 11 2003 moe <moe@blagblagblag.org> 0.5-3blag
- Rebuild
- Added pluggerpath patch so plugins can be in /usr/lib/freej instead
  of /usr/local

* Thu Feb 27 2003 Austin Acton <aacton@yorku.ca> 0.4.1-1plf
- 0.4.1
- buildrequires libnas

* Sat Jan 18 2003 Götz Waschk <waschk@linux-mandrake.com> 0.4-2plf
- fix installation
- drop lib* packages
- move plugins to the right dir
- autoconf 2.5 macro
- force regeneration of Makefiles with automake

* Fri Jan 17 2003 Austin Acton <aacton@yorku.ca> 0.4-1plf
- initial package (depends on divx4linux)
