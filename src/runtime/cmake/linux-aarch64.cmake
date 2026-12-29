# Cross-compiles for 64-bit ARM Linux with the build computer's own clang and lld.
#
# The libraries come from an arm64 root folder named in the MKW_LINUX_SYSROOT environment variable, such as one that
# debootstrap made, with g++ and the X11, Wayland and sound development packages in it. Without it they come from the
# distribution's cross GCC (g++-aarch64-linux-gnu) and its arm64 multiarch packages.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_ASM_COMPILER clang)
foreach(language C CXX ASM)
    set(CMAKE_${language}_COMPILER_TARGET aarch64-linux-gnu)
endforeach()
# libpng runs the C compiler itself, with only these flags.
set(CMAKE_C_FLAGS_INIT "--target=aarch64-linux-gnu")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld")

set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
if(DEFINED ENV{MKW_LINUX_SYSROOT})
    set(CMAKE_SYSROOT "$ENV{MKW_LINUX_SYSROOT}")
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
    # Dawn's package is not in the root folder.
    set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
    set(ENV{PKG_CONFIG_SYSROOT_DIR} "${CMAKE_SYSROOT}")
endif()
set(ENV{PKG_CONFIG_LIBDIR}
    "${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig")
