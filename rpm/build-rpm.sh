#!/bin/bash
# usage: build-rpm.sh aarch64|riscv64
# Native (qemu-user emulated) Fedora 44 rpmbuild of the patched GCC in a rootless
# podman container.  --nocheck: the testsuite is not run (its output is not
# packaged, and under emulation it would take days and be unreliable).
a=$1
TOP=/src/steleman/programming/gcc-claude/16.2.1/claude
# TOPSUFFIX and IMG choose another output directory and builder image:
#   TOPSUFFIX=-lpic2 IMG=gcc-builder-lpic2:f44-$a   built with the lpic2 binutils
T=$TOP/build/rpm/topdir-$a${TOPSUFFIX}
mkdir -p $T/SOURCES $T/SPECS
cp -p $TOP/*.patch $TOP/fpic-mcmodel-large-patches/*.patch $TOP/loop-patches/*.patch $T/SOURCES/
ln -f $TOP/*.tar.xz $TOP/*.tar.bz2 $T/SOURCES/ 2>/dev/null || cp -p $TOP/*.tar.xz $TOP/*.tar.bz2 $T/SOURCES/
cp -p $TOP/gcc.spec $T/SPECS/
exec podman run --rm --arch $a --name gcc-rpm-$a --security-opt label=disable \
  -v $T:/root/rpmbuild ${IMG:-gcc-builder:f44-$a} \
  rpmbuild -ba --nocheck --define "_smp_build_ncpus ${JOBS:-16}" /root/rpmbuild/SPECS/gcc.spec
