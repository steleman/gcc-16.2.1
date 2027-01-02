# GCC 16.2.1 with the large position-independent code model

This is GCC 16.2.1 as packaged for Fedora 44 (`gcc-16.2.1-3.fc44`, the GCC 16
release branch as of 2026-10-29), with support for position-independent code
in the large code model, `-mcmodel=large -fPIC`, on AArch64 and RISC-V64.

The work was done by Stefan Teleman in collaboration with Claude Fable 5.2
(Anthropic). It is research and prototype work on a fork. None of it has been
proposed to the GCC project.

## Branches

| Branch | Contents |
|---|---|
| `main` | The tarball, Fedora's patches, and the nine patches of the large code model series. The first set of RPMs (`lpic1`) was built from it. |
| `loop-work` | `main` plus twenty-three patches for loop optimizations: array remapping, loop fusion at link time, loop unfolding, three supporting options, `#pragma loopopt`, and loop interchange of the matrix product. The current RPMs (`lpic2.loop1`) are built from the first nine. |
| `research-docs` | The documents (LaTeX and PDF) that describe the loop work in GCC and LLVM. No source. |

## How `main` is built up

1. `GCC 16.2.1 initial commit.` The contents of `gcc-16.2.1-20261029.tar.xz`, unmodified.
2. `Apply Fedora 44 patches.` The patches that the Fedora package applies to the GCC tree.
3. Nine commits, one for each patch of the series, in order.
4. The series as patch files in `fpic-mcmodel-large-patches/`, and the packaging files in `rpm/`.

## The large code model series

| Patch | Subject |
|---|---|
| 01 | aarch64: Implement the large position-independent code model |
| 02 | aarch64: Support initial-exec TLS in the large PIC code model |
| 03 | aarch64: Accept `-mcmodel=large` with `-fpic` and `-fPIC` |
| 04 | aarch64: Add tests for the large PIC code model |
| 05 | RISC-V: Implement a position-independent large code model |
| 06 | RISC-V: Accept `-mcmodel=large` with `-fpic` and `-fPIC` |
| 07 | RISC-V: Add tests for the large PIC code model |
| 08 | RISC-V: Use 8-byte EH pointer encodings in the large code model |
| 09 | libgcc: Binary search 64-bit `.eh_frame_hdr` tables |

The code sequences and relocations are those of the LLVM implementation, so
that objects from the two compilers link together. They are not part of a
ratified ABI. Assembling and linking the output needs an assembler and a
linker that implement the same sequences:

- Binutils: https://github.com/steleman/binutils-2.46.1
- LLVM, Clang and lld: https://github.com/steleman/llvm-23.1.8

## Packages

`rpm/` holds the Fedora 44 spec file with the series added and the files
used to build the packages natively under emulation in a container; see
`rpm/README.md`.

Two sets have been built.

**Current (2 January 2027), from the branch `loop-work`:** the large code
model series and the nine loop patches, built with the Binutils that have
the large code model support (`binutils-2.46.1-1.fc44.lpic2`), which the
packages also require. Their spec file and build files are in `rpm/` on
`loop-work`.

- aarch64: release `16.2.1-3.fc44.lpic2.loop1.nolto`, 95 packages.
- riscv64: release `16.2.1-3.fc44.lpic2.loop1.nolto`, 83 packages. There
  are no COBOL, offloading or hardware-assisted address sanitizer packages
  for it.

On both, the compiler was built with a plain bootstrap, without the
profile-guided round and without link-time optimization of the compiler
itself, because the builds run under emulation. The packages were built
and not yet installed or tested.

**First (31 December 2026), from `main`:** the large code model series
only, with Fedora's own Binutils. Their spec file is in `rpm/` on `main`.

- aarch64: release `16.2.1-3.fc44.lpic1`, 95 packages.
- riscv64: release `16.2.1-3.fc44.lpic1.nolto`, 83 packages, plain
  bootstrap as above.

The packages themselves are not in this repository.
