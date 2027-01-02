# Building the Fedora 44 packages

| File | What it is |
|---|---|
| `gcc.spec` | The spec file of `gcc-16.2.1-3.fc44` with the series added as `Patch200` to `Patch208`, the loop patches as `Patch300` to `Patch308`, a release suffix, and the changes listed below. |
| `Containerfile.aarch64`, `Containerfile.riscv64` | Container images with the build dependencies of the spec. The riscv64 image is populated from the Fedora RISC-V koji repository. |
| `Containerfile.aarch64-lpic2`, `Containerfile.riscv64-lpic2` | The same images with the Binutils packages that have the large code model support (`binutils-2.46.1-1.fc44.lpic2`, from https://github.com/steleman/binutils-2.46.1) installed. The packages are expected beside the file. |
| `loop-patches/` | The nine loop patches under the names the spec file uses. |
| `build-rpm.sh` | Runs `rpmbuild -ba --nocheck` in the container, under user-mode emulation (qemu) on an x86-64 host. The paths in it are those of the machine it was written on. |

The other sources that the spec names (the GCC tarball, Fedora's patches,
isl, newlib and nvptx-tools) come from the Fedora 44 source package
`gcc-16.2.1-3.fc44.src.rpm` and are not in this repository.

## Changes to Fedora's spec

- `Patch200` to `Patch208`: the series, applied with `-p1` after Fedora's patches.
- `Patch300` to `Patch308`: the loop patches, applied after the series.
- Release suffix `.lpic2.loop1.nolto` on aarch64 and riscv64, and changelog
  entries.
- `BuildRequires` and `Requires` on `binutils >= 2.46.1-1.fc44.lpic2` on
  aarch64 and riscv64: the compiler emits sequences that Fedora's own
  Binutils do not assemble or link.
- nvptx offloading is enabled on aarch64 as well as on x86-64 and ppc64le.
  That is an experiment: it was built and packaged, and not run on a GPU.
- aarch64 and riscv64: a plain bootstrap in the place of the
  profile-guided one, and no link-time optimization of the compiler
  itself, because the builds run under emulation and take days otherwise.

The spec file of the first set of packages (`.lpic1`, the series only,
Fedora's Binutils) is the one on the branch `main`.

The test suite is not run in the package build (`--nocheck`): under
emulation it would take days and be unreliable.
