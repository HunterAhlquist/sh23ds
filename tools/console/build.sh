#!/bin/sh
# Builds what the console tests run (port/TESTING.md, "Hands-free console tests"): the development build
# port/sh23ds-dev.3dsx and the boot agent tools/console/agent/devagent.3dsx, in the devkitARM image.
#   tools/console/build.sh          both
#   tools/console/build.sh game     the game alone
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
IMAGE=${SH23DS_BUILD_IMAGE:-devkitpro/devkitarm:20260610@sha256:116afba8df8453961de2936ffab20dd441edf4d682856c1ec8b0e53d7ed0bbf5}
"$ROOT/port/build.sh" DEVLINK=1
[ "$1" = game ] && exit 0
exec docker run --rm -v "$ROOT":/work -w /work/tools/console/agent \
  -e DEVKITPRO=/opt/devkitpro -e DEVKITARM=/opt/devkitpro/devkitARM -e HOME=/tmp \
  --user "$(id -u):$(id -g)" "$IMAGE" make
