#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The image vivado-env:2024.1 from your own Vivado install (T279.1 D8; docs/upstream/runner-local.md). Vivado is not redistributable: the
# image is built where the install is and never pushed to a registry. About 20 GB.
#
#   vivado/build_image.sh <install dir> [--tag vivado-env:2024.1] [--save FILE.tar.zst]
#
# <install dir>: a finished Vivado 2024.1 install, Artix-7 only (AMD's installer with vivado/install_config_2024.1.txt), the folder that holds
# Vivado/2024.1; it is only read. The build context is that folder; vivado/Dockerfile.dockerignore (BuildKit reads the ignore file beside
# the Dockerfile) leaves out everything but Vivado/2024.1 and its simulation data. --save writes `docker save | zstd --long=27` for the
# rented server's snapshot (ci/ephemeral/snapshot.sh) and prints the image ID it wants.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="${1:?usage: vivado/build_image.sh <install dir> [--tag TAG] [--save FILE.tar.zst]}"; shift
tag="vivado-env:2024.1" save=""
while [ $# -gt 0 ]; do
  case "$1" in
    --tag) tag="$2"; shift 2 ;;
    --save) save="$2"; shift 2 ;;
    *) echo "build_image: unknown option $1" >&2; exit 2 ;;
  esac
done
[ -d "$src/Vivado/2024.1/bin" ] || { echo "build_image: $src holds no Vivado/2024.1/bin (an install made with vivado/install_config_2024.1.txt)" >&2; exit 1; }
[ "$(uname -m)" = x86_64 ] || echo "build_image: NOTE this machine is $(uname -m); Vivado runs on x86-64 only"
DOCKER_BUILDKIT=1 nice -n 15 docker build -t "$tag" -f "$HERE/Dockerfile" "$src"
docker run --rm "$tag" vivado -version | sed -n '/^vivado v/p'
id="$(docker image inspect -f '{{.Id}}' "$tag")"
echo "build_image: $tag $id, $(docker image inspect -f '{{.Size}}' "$tag") bytes"
if [ -n "$save" ]; then
  docker save "$tag" | nice -n 15 zstd -T0 --long=27 -q -o "$save"
  echo "build_image: $save ($(wc -c < "$save" | tr -d ' ') bytes); snapshot: ci/ephemeral/snapshot.sh --archive $save --image-id $id --image-ref $tag"
fi
