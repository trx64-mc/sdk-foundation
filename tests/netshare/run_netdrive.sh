#!/bin/sh
# T367: tests/netshare/test_netdrive.cc against netdrive.cc, the FileManager and vfs.cc, hosted (pthreads), with a fake server. No container needed.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SW="$ROOT/host-app/software"
. "$ROOT/tests/hostgen.sh"     # the I/O bases on CPATH, as every host test
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
printf '#pragma once\n#include <unistd.h>\n#define taskENTER_CRITICAL() do { } while (0)\n#define taskEXIT_CRITICAL() do { } while (0)\n#define pdMS_TO_TICKS(x) (x)\nstatic inline void vTaskDelay(unsigned ms) { usleep(ms * 1000); }\n' > "$T/FreeRTOS.h"
echo '#include "FreeRTOS.h"' > "$T/task.h"
INC="-I$T -I$ROOT/coreapp/src -I$SW/netshare -I$SW/network -I$SW/filemanager -I$SW/filesystem -I$SW/components -I$SW/infra -I$SW/system -I$SW/api"
${CXX:-c++} -std=gnu++17 -O1 -g -w -DRUNS_ON_PC -DFM_HOSTED_LOCK $INC -o "$T/t" "$ROOT/tests/netshare/test_netdrive.cc" \
  "$SW/netshare/netdrive.cc" "$SW/netshare/netshare.cc" "$SW/netshare/netshare_posix.cc" "$SW/network/vfs.cc" \
  "$SW/filemanager/filemanager.cc" "$SW/filemanager/path.cc" "$SW/filesystem/file_system.cc" "$SW/filesystem/filesystem_root.cc" "$SW/filesystem/directory.cc" "$SW/filesystem/file.cc" \
  "$SW/components/mystring.cc" "$SW/components/pattern.cc" -lpthread 2>"$T/err" || { head -30 "$T/err"; exit 1; }
"$T/t"
