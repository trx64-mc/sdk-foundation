#!/bin/sh
# T352 D2, D3: tests/netshare/test_filemanager_remote.cc against the real filemanager.cc, hosted (pthreads), on the Mac or Linux. No container needed.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SW="$ROOT/host-app/software"
V="$ROOT/vendor/gideon/software"
. "$ROOT/tests/hostgen.sh"     # the I/O bases on CPATH, as every host test
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
INC="-I$ROOT/coreapp/src -I$SW/filemanager -I$SW/filesystem -I$SW/components -I$SW/infra -I$SW/system -I$SW/api -I$V/network -I$V/filesystem"
${CXX:-c++} -std=gnu++17 -O1 -g -w -DRUNS_ON_PC -DFM_HOSTED_LOCK $INC -o "$T/t" "$ROOT/tests/netshare/test_filemanager_remote.cc" \
  "$SW/filemanager/filemanager.cc" "$SW/filemanager/path.cc" "$SW/filesystem/file_system.cc" "$SW/filesystem/filesystem_root.cc" "$SW/filesystem/directory.cc" "$SW/filesystem/file.cc" \
  "$SW/components/mystring.cc" "$SW/components/pattern.cc" -lpthread 2>"$T/err" || { head -30 "$T/err"; exit 1; }
[ -z "${KEEP:-}" ] || cp "$T/t" "$KEEP"
"$T/t"
