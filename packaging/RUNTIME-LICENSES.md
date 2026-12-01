# Runtime licenses and corresponding source

The automation interpreter includes the CPython license at `runtime/LICENSE.txt` and the Tcl/Tk notices in `runtime/tcl`. Python packages, including CyberBeast's MIT-licensed robotmc, ship their notices with the distributions in `runtime/Lib/site-packages`. The package versions are listed in `automation/requirements.txt`.

CBA03Studio's own code is under MIT. The notice beside this file identifies each shipped library, its MSYS2 package version and the applicable upstream license files. Qt is used under the LGPL where applicable. The version-matched third-party source archive is downloadable alongside each installer and portable ZIP from the same GitHub Release. The archive includes MSYS2 build recipes and patches, plus the pinned gsusb-canfd sources and Inno Setup sources.

Qt and libusb are dynamically linked. To use modified compatible libraries, unpack the portable ZIP into a writable directory, close Studio, build the matching source for Windows x64 / MSYS2 UCRT64 with the recorded recipes, and replace the corresponding DLLs and plugins in that directory. Relaunch CBA03Studio.exe. The same replacement is possible in a writable installation directory. Reverse engineering needed to debug changes to the LGPL libraries is permitted. The installer uses Inno Setup by Jordan Russell and Martijn Laan.
