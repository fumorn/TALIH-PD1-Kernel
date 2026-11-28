#!/bin/sh
# Build the SUSFS userspace tool for this kernel tree.
#
# Upstream ships ksu_susfs as an NDK project and expects ndk-build on PATH.
# This uses the AOSP clang prebuilt the kernel is built with instead, and the
# -D flags below stand in for bionic details that glibc spells differently:
#   *_nsec / *timensec   glibc exposes these as st_atim.tv_nsec and friends
#   PATH_MAX             not visible without _GNU_SOURCE's full limits.h
#
# The source in jni/main.c is upstream v1.5.5 with three local changes,
# all documented inline:
#   - commands are dispatched through sys_reboot(), not prctl(), because that
#     is the only entry point KernelSU Nova exposes (ksu_handle_sys_reboot)
#   - the argument structs match the kernel's v2.4.0 ABI, not v1.5.x
#   - command status is read from the struct err field, not the syscall return
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-clang}
TC=${TC:-/home/fumor/work/flash_boom/pad1/boot/toolchain/linux-x86/clang-r383902/bin}

[ -x "$TC/$CC" ] && CC="$TC/$CC"
[ -x "$TC/aarch64-linux-gnu-gcc" ] && CC="$TC/aarch64-linux-gnu-gcc"

# The prebuilt is a gcc-style cross compiler; a plain host clang needs --target.
case "$(basename "$CC")" in
	*clang*) TARGET="--target=aarch64-linux-gnu" ;;
	*)       TARGET="" ;;
esac

$CC $TARGET -static -O2 \
	-I"$HERE/stub" \
	-DPATH_MAX=4096 \
	-Dst_atime_nsec=st_atim.tv_nsec \
	-Dst_mtime_nsec=st_mtim.tv_nsec \
	-Dst_ctime_nsec=st_ctim.tv_nsec \
	-Dst_atimensec=st_atim.tv_nsec \
	-Dst_mtimensec=st_mtim.tv_nsec \
	-Dst_ctimensec=st_ctim.tv_nsec \
	-o "$HERE/ksu_susfs" "$HERE/jni/main.c"

echo "built: $HERE/ksu_susfs"
