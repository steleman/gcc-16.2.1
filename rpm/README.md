# Building the Fedora 44 packages

| File | What it is |
|---|---|
| `gcc.spec` | The spec file of `gcc-16.2.1-3.fc44` with the series added as `Patch200` to `Patch208`, a release suffix, and the changes listed below. |
| `Containerfile.aarch64`, `Containerfile.riscv64` | Container images with the build dependencies of the spec. The riscv64 image is populated from the Fedora RISC-V koji repository. |
| `build-rpm.sh` | Runs `rpmbuild -ba --nocheck` in the container, under user-mode emulation (qemu) on an x86-64 host. The paths in it are those of the machine it was written on. |

The other sources that the spec names (the GCC tarball, Fedora's patches,
isl, newlib and nvptx-tools) come from the Fedora 44 source package
`gcc-16.2.1-3.fc44.src.rpm` and are not in this repository.

## Changes to Fedora's spec

- `Patch200` to `Patch208`: the series, applied with `-p1` after Fedora's patches.
- Release suffix `.lpic1`, and a changelog entry.
- nvptx offloading is enabled on aarch64 as well as on x86-64 and ppc64le.
  That is an experiment: it was built and packaged, and not run on a GPU.
- riscv64 only: a plain bootstrap in the place of the profile-guided one,
  and no link-time optimization of the compiler itself, because the build
  runs under emulation and takes days otherwise. Its release suffix is
  `.lpic1.nolto`.

The test suite is not run in the package build (`--nocheck`): under
emulation it would take days and be unreliable.
