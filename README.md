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
| `main` | The source that the RPMs are built from: the tarball, Fedora's patches, and the nine patches of the large code model series. |
| `loop-work` | `main` plus seven patches for loop optimizations: array remapping, loop fusion at link time, loop unfolding and three supporting options. Not in the RPMs. |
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

## The loop work on this branch

This branch, `loop-work`, is `main` plus nine commits. They are not in the
RPMs.

| Option | What it does |
|---|---|
| `-fremap-arrays` | At link time, lays a heap array of records out as a record of arrays, without a change to the source. |
| `-flto-loop-fusion` | At link time, runs the loops of routines that are called in a row as one loop. Three commits: inlining, flag versioning, and a loop fusion pass, which GCC did not have. |
| `-fstore-loaded-memory` | Lets if-conversion store back what was loaded, so that the fused loops can be vectorized. Not safe in general. |
| `-fruntime-overlap-check=`*n* | The number of run-time overlap tests the vectorizer may make for a loop. |
| `-floop-unfolding` | Peels the first iterations of a loop whose variables are irregular only at the start. |

`#pragma loopopt` says the same in the source, for one loop, one function
or one array: `unfold`, `nounfold`, `interchange`, `nointerchange`,
`unconditional_stores`,
`overlap_checks(N)`, `fuse`, `nofuse`, `remap`, `noremap`, in front of a
loop or a function, or for a region between `push` and `pop`. It is
implemented for C, and its spelling is shared with Clang.

The nine commits are also in `loop-patches/` as patch files.

The options are off by default. They are described, with measurements and
with the cases in which they must not be used, in the documents on the
branch `research-docs` (`flags_and_knobs.pdf` first).

**These are prototypes and have had far less testing than the code model
series.** Array remapping and loop fusion were each developed on one
program (519.lbm_r and libquantum 0.2.4) and have a few tests of their
own. GCC's execution tests were run with `-floop-unfolding` only. The full
GCC test suite was not run with any of them.

## Packages

`rpm/` holds the Fedora 44 spec file with the series added and the files
used to build the packages natively under emulation in a container; see
`rpm/README.md`.

Both are built (31 December 2026):

- aarch64: release `16.2.1-3.fc44.lpic1`, 95 packages.
- riscv64: release `16.2.1-3.fc44.lpic1.nolto`, 83 packages. The compiler
  was built with a plain bootstrap, without the profile-guided round and
  without link-time optimization of the compiler itself. There are no
  COBOL, offloading or hardware-assisted address sanitizer packages for
  it.
