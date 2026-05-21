#!/bin/bash
export PATH=/c/devkitPro/tools/bin:/usr/bin:/bin
npdmtool /c/Tools/NXSimpleDownloader/NXSimpleDownloader.json /tmp/test.npdm
echo "exit: $?"
