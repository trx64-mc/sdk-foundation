#!/usr/bin/env bash
# T239.6 D17: the host application of two trees is the same on screen and in its UI service, step for step (tools/menusim/same_host.py has the whole
# description; host_coverage.md says which screens the key files reach).
#
#   tools/menusim/same_host.sh --before TREE --after TREE [--mode M]... [--keys-file F]... [--run NAME]... [--all-modes] [--redraw-each]
#                              [--jobs N] [--no-cache] [--keep DIR] [--list]
# The tools are this tree's (hostsim.cc, run.sh); only the application sources and the bench's rig come from TREE (run.sh --tree). Exit 1 on any
# difference, 2 when a tree does not build or a key file is wrong.
set -euo pipefail
exec python3 -I "$(cd "$(dirname "$0")" && pwd)/same_host.py" "$@"
