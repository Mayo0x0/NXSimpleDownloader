#!/bin/bash
export DEVKITPRO=/c/devkitPro
export DEVKITA64=/c/devkitPro/devkitA64
export PATH=/c/devkitPro/tools/bin:/c/devkitPro/devkitA64/bin:/usr/bin:/bin
export TMPDIR=/tmp; export TEMP=/tmp; export TMP=/tmp
cd /c/Tools/NXSimpleDownloader
# Show the exact npdmtool command line
make V=1 2>&1 | grep -A1 "npdmtool"
