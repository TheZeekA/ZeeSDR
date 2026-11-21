ZeeSDR {Version} - the source code in this folder

This folder holds the complete corresponding source code of ZeeSDR {Version}, as the GNU General Public License,
version 3, section 6(a) asks. It is part of the same download as the program, at no extra charge.

  {SourceZip}
      ZeeSDR's own source code: the app, the engine, the SDR++ code it is built from, LICENSE, the build scripts
      (scripts\, installer\), the recipes for the libraries and the third-party notices (licenses\). COMMIT.txt inside
      names the exact commit.

  {DepsZip}
      The source of the third-party libraries built into ZeeSDR (FFTW, zstd, RtAudio, VOLK, librtlsdr, libusb,
      pthreads4w, cpu_features and nlohmann/json), the recipes used to build them, and SOURCES-MANIFEST.txt with the
      checksum of each archive.

This version was built from this commit:
  {CommitFull}

How to rebuild it
  1. Unzip {SourceZip}. Unzip {DepsZip} next to it.
  2. Install Visual Studio Build Tools (C++), the .NET SDK named in app\global.json, CMake and Git. The README and
     docs\INSTALL.md in the source zip list the versions; scripts\bootstrap.ps1 sets up vcpkg.
  3. Check out vcpkg at the commit in vcpkg\VCPKG-VERSION.txt (third-party zip), and point it at the overlay ports in
     engine\vcpkg-ports. The archives in the third-party zip's downloads\ folder are the exact sources it used.
  4. Run scripts\package.ps1 -Version {Version} to build, test and package.

ZeeSDR project page: https://github.com/TheZeekA/ZeeSDR (it may not be reachable until the repository is made public)

Credit
  ZeeSDR is built on SDR++ by Alexandre Rouma (AlexandreRouma) and its contributors: https://github.com/AlexandreRouma/SDRPlusPlus
  (SDR++ is GPLv3; its copyright and licence notice are in THIRD-PARTY-NOTICES.txt.)

Licence
  ZeeSDR is licensed under the GNU GPL, version 3 or (at your option) any later version: see LICENSE.txt in the program
  folder (LICENSE in the source zip). An additional permission under GPLv3 section 7, about the Microsoft WinUI, Windows
  App SDK and .NET runtime components, is in ADDITIONAL-PERMISSIONS.txt in the program folder
  (docs\ADDITIONAL-PERMISSIONS.md in the source zip). The licences of every other component are in
  THIRD-PARTY-NOTICES.txt.

The Microsoft .NET runtime, the Windows App SDK and the Visual C++ runtime are not in these zips; their versions and
where their source can be found are in THIRD-PARTY-NOTICES.txt.

Contact: teddyjones@outlook.co.nz
