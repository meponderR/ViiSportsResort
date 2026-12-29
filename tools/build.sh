#!/usr/bin/env bash
# The Linux counterpart of tools/build.ps1: regenerates the build shards, builds the game, stages it to build/out and
# (optionally) smoke tests it.
#
#   tools/build.sh [--smoke-test] [--jobs 8] [--out <folder>] [--build <folder>]
#
# The output folder is self-contained: the game, the extracted disc (disc/) and the user's data (UserData/). It can be
# moved or renamed as a whole. The desktop builder does the same in src/builder/core/src/stage.rs: change both.
#
# Run translate-recursive first after a fresh clone or a change to projects/wsr/recomp.yml, and configure
# build/linux-vulkan with CMake once (see docs/guide/building.md). This stops a game running from the output folder.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
jobs=8; out="$root/build/out"; bin="$root/build/linux-vulkan"; smoke=
while (($#)); do
    case $1 in
        --smoke-test) smoke=1; shift ;;
        --jobs) jobs=$2; shift 2 ;;
        --out) out=$(realpath -m "$2"); shift 2 ;;
        --build) bin=$(realpath -m "$2"); shift 2 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done
tools="$root/tools/portable-tools"
export PATH="$tools/llvm-mingw/bin:$tools/Ninja:$tools/CMake/bin:$PATH"

echo '== emit-build-shards'
src/translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli emit-build-shards --project projects/wsr/recomp.yml \
    --base-metadata build/generated/base_translation_output.json --base-functions-dir build/generated/functions \
    --native-source-dir src/runtime/src --out build/generated/build_shards

echo '== build'
cmake --build "$bin" --target WiiCompiled -j "$jobs" # the target outputs ViiSportsResort

echo '== stage'
for pid in $(pgrep -x ViiSportsResort || true); do
    if [[ $(readlink "/proc/$pid/exe") == "$out/ViiSportsResort"* ]]; then kill -KILL "$pid"; fi
done
mkdir -p "$out/UserData/vr_callouts"
cp --remove-destination "$bin/ViiSportsResort" "$bin/dsp_coef.bin" "$bin/initial_pipeline_cache.db" "$out/"
cp -r "$bin/wii_bootstrap" "$out/"
cp src/runtime/assets/certs/cacert.pem "$out/"
cp src/runtime/assets/vr_callouts/*.png "$out/UserData/vr_callouts/"
[[ -e $out/portable.txt ]] || touch "$out/portable.txt"

# The disc: hard links take no extra space and become real files when the folder is copied elsewhere. A drive that
# cannot link gets copies.
echo '== stage the disc'
mkdir -p "$out/disc"
cp -rlu build/extracted/. "$out/disc/" 2>/dev/null || cp -rpu build/extracted/. "$out/disc/"

if [[ $smoke ]]; then
    echo '== smoke test'
    (cd "$out" && exec ./ViiSportsResort --smoke-test) > /dev/null 2>&1 &
    pid=$!
    sleep 10
    alive=False
    if kill -0 "$pid" 2>/dev/null; then alive=True; kill -KILL "$pid"; fi
    wait "$pid" 2>/dev/null || true
    log=$(ls -t "$out"/UserData/Logs/base_*/console.log | head -n 1)
    echo "ALIVE_AT_10S=$alive LOG=$log"
    tail -n 30 "$log"
    [[ $alive == True ]] || { echo 'The game exited during the smoke test' >&2; exit 1; }
fi
