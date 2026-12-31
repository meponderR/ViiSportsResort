#!/usr/bin/env bash
# Builds the pinned Dawn for desktop Linux with Aurora's patches: pure Vulkan, static, X11 and Wayland.
#
#   tools/build_dawn_linux.sh [--arch x86_64|aarch64] [--jobs N] [--work <folder>] [--force]
#
# Output: tools/dawn-linux-<arch> (lib/libwebgpu_dawn.a, include, lib/cmake, licenses, aurora-dawn.json), the layout
# AuroraDawnProvider.cmake expects of a dawn_prebuilt package. The revision and flags follow
# build_dawn_vulkan.ps1 and build_dawn_quest.ps1: change them together.
#
# Needs clang, lld, llvm, cmake, ninja, python3, curl and the X11, xcb and Wayland headers. For the other
# architecture see src/runtime/cmake/linux-aarch64.cmake.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
arch=$(uname -m); jobs=$(nproc); work="$root/build/dawn-linux-work"; force=
while (($#)); do
    case $1 in
        --arch) arch=$2; shift 2 ;;
        --jobs) jobs=$2; shift 2 ;;
        --work) work=$2; shift 2 ;;
        --force) force=1; shift ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done
case $arch in x86_64|aarch64) ;; *) echo "Unsupported architecture: $arch" >&2; exit 2 ;; esac

revision=13abc3bc8ea2d3c2050f9e77a12d012108ceee24
archive_hash=713bea5b92d4f6c5175752fd7cbf1c3c5ce36598ff5dd98685d8a1216614ebba
package="$root/tools/dawn-linux-$arch"
library="$package/lib/libwebgpu_dawn.a"
if [[ -z $force && -f $library && -f $package/aurora-dawn.json ]]; then
    echo "Linux Dawn already built: $package (use --force to rebuild)"
    exit 0
fi

mkdir -p "$work"
archive="$work/dawn-source.tar.gz"
if [[ ! -f $archive ]]; then
    echo "Downloading Dawn $revision..."
    curl -fL --retry 3 -o "$archive.part" "https://github.com/google/dawn/archive/$revision.tar.gz"
    mv "$archive.part" "$archive"
fi
echo "$archive_hash  $archive" | sha256sum --check --quiet
source="$work/dawn-$revision"
if [[ ! -d $source ]]; then
    rm -rf "$work/extract"
    mkdir "$work/extract"
    tar -xzf "$archive" -C "$work/extract"
    mv "$work/extract/dawn-$revision" "$source"
    rmdir "$work/extract"
fi
python3 "$root/src/aurora-main/patches/dawn/apply.py" "$source"

toolchain=()
if [[ $arch != "$(uname -m)" ]]; then
    toolchain=("-DCMAKE_TOOLCHAIN_FILE=$root/src/runtime/cmake/linux-$arch.cmake")
fi
flags=(
    -DCMAKE_BUILD_TYPE=Release
    -DDAWN_FETCH_DEPENDENCIES=ON
    -DDAWN_BUILD_MONOLITHIC_LIBRARY=STATIC
    -DBUILD_SHARED_LIBS=OFF
    -DDAWN_ENABLE_INSTALL=ON
    -DDAWN_BUILD_SAMPLES=OFF
    -DDAWN_BUILD_TESTS=OFF
    -DDAWN_BUILD_BENCHMARKS=OFF
    -DDAWN_USE_GLFW=OFF
    -DDAWN_USE_X11=ON
    -DDAWN_USE_WAYLAND=ON
    -DDAWN_ENABLE_VULKAN=ON
    -DDAWN_ENABLE_OPENGLES=OFF
    -DDAWN_ENABLE_DESKTOP_GL=OFF
    -DTINT_BUILD_TESTS=OFF
    -DTINT_BUILD_CMD_TOOLS=OFF
    -DTINT_BUILD_IR_BINARY=OFF
    -DTINT_BUILD_HLSL_WRITER=OFF
    # Only the IR binary format needs protobuf, and a cross build could not run its protoc.
    -DDAWN_BUILD_PROTOBUF=OFF
)
# Asserts name their source file: without this computer's folders.
map="-ffile-prefix-map=$source=dawn -ffile-prefix-map=$work=dawn"
build="$work/build-$arch"
cmake -S "$source" -B "$build" -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    "${toolchain[@]}" "${flags[@]}" "-DCMAKE_C_FLAGS=$map" "-DCMAKE_CXX_FLAGS=$map" "-DCMAKE_INSTALL_PREFIX=$package"
cmake --build "$build" --parallel "$jobs"
rm -rf "$package"
cmake --install "$build"
[[ -f $library ]] || { echo "Dawn archive missing: $library" >&2; exit 1; }
llvm-strip --strip-debug "$library"

# Dawn and what is linked into it require their licences to go along (as in tools/package_builder.py).
mkdir "$package/licenses"
cp "$source/LICENSE" "$package/licenses/dawn.txt"
for part in abseil-cpp spirv-tools/src spirv-headers/src vulkan-headers/src vulkan-utility-libraries/src; do
    licences=("$source/third_party/$part"/LICENSE*)
    cp "${licences[0]}" "$package/licenses/${part%%/*}.txt"
done

cat > "$package/aurora-dawn.json" <<EOF
{
  "SourceRevision": "$revision",
  "AuroraVulkanAbi": 1,
  "AuroraFdmAbi": 0,
  "Flags": "${flags[*]}",
  "ArchiveSha256": "$(sha256sum "$library" | cut -d' ' -f1)"
}
EOF
echo "Linux Dawn ready: $package"
