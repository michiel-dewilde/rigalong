#!/usr/bin/env bash
# Host checks of the instrument nodes: play a node as the graph would, on the
# laptop, and measure what comes out -- pitch, level, tails, cost. The part of
# "does it work" that needs no tablet (Michiel, 2026-12-01: "do what you can
# do already without rig"). Never a substitute for the tablet: cost on the
# laptop is only a guide, and `calibrate` says how far.
#
#   wsl bash tools/hostcheck/run.sh rings [quick]   # Rings: pitch, release, velocity, headroom, cost
#   wsl bash tools/hostcheck/run.sh calibrate       # Plaits as STRESS 30 leaves it, vs the tablet's 0.140 ms
#   wsl bash tools/hostcheck/run.sh obxf [dir]      # OB-Xf: every patch read and played, pitch, cost
#   wsl bash tools/hostcheck/run.sh amsynth [dir]   # amsynth: every preset read and played, pitch, cost
#   wsl bash tools/hostcheck/run.sh aeolus          # Aeolus: the organ built, in tune, level, cost
#
# Runs under WSL (g++), like engine/tests. The sources are mirrored onto WSL's
# own disk first: compiling Plaits over /mnt/c took more than ten minutes, on
# ext4 it takes seconds. Objects are kept in ~/rig/obj, so a rerun after a
# change rebuilds only what changed. Denormals are flushed (FTZ/DAZ) in every
# check, as the device's audio thread runs (Denormals.h): without that, a
# decaying resonator measured five times too slow.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
W="$HOME/rig"
SURGE="$ROOT/third_party/surge/libs"
mkdir -p "$W/mts"
rsync -a --delete "$ROOT/engine/include/" "$W/engine-include/"
rsync -a --delete "$ROOT/app/src/main/cpp/graph/" "$W/graph/"
rsync -a --delete --include='*/' --include='*.h' --include='*.cc' --exclude='*' \
    "$SURGE/eurorack/eurorack/plaits" "$SURGE/eurorack/eurorack/stmlib" "$W/surge-eurorack/"
rsync -a --delete --include='*/' --include='*.h' --include='*.cc' --exclude='*' \
    "$ROOT/third_party/eurorack/rings" "$W/eurorack/"
rsync -a --delete --include='*/' --include='*.h' --include='*.cpp' --exclude='*' \
    "$ROOT/third_party/obxf/src/" "$W/obxf-src/"
rsync -a --delete "$ROOT/app/src/main/cpp/obxf/" "$W/obxf/"
rsync -a "$ROOT/app/src/main/cpp/dexed/libMTSClient.h" "$W/mts/"
rsync -a --delete --include='*/' --include='*.h' --include='*.hpp' --include='*.cpp' --exclude='*'     "$ROOT/third_party/amsynth/src/core" "$W/amsynth-src/"
rsync -a --delete "$ROOT/third_party/amsynth/external/freeverb" "$W/amsynth-external/"
rsync -a --delete "$ROOT/third_party/aeolus/source/" "$W/aeolus-src/"
rsync -a --delete "$ROOT/app/src/main/cpp/aeolus/" "$W/aeolus/"
rsync -a --delete "$SURGE/sst/sst-basic-blocks/include/" "$W/sst-basic-blocks/"
rsync -a --delete "$SURGE/simde/" "$W/simde/"
rsync -a --delete "$HERE/" "$W/host/"
target="${1:?which check: rings | calibrate | obxf | amsynth | aeolus}"; shift
make -s -C "$W/host" -j"$(nproc)" "$target"
case "$target" in
    # OB-Xf's own patches, straight from the submodule.
    obxf) exec "$W/obxf_check" "${1:-$ROOT/third_party/obxf/assets/installer/Surge Synth Team/OB-Xf/Patches}" ;;
    amsynth) exec "$W/amsynth_check" "${1:-$ROOT/third_party/amsynth/data/banks}" "${@:2}" ;;
    # The stops straight from the submodule; the wave cache in WSL's home, so a rerun reads it back.
    aeolus) mkdir -p "$W/aeolus-waves"; exec "$W/aeolus_check" "$ROOT/third_party/aeolus-stops" "$W/aeolus-waves" ;;
    *) exec "$W/$target" "$@" ;;
esac
