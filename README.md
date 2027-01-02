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

## The loop work on this branch

This branch, `loop-work`, is `main` plus twenty-three commits. The current RPMs
are built from the first nine; the last fourteen (2 to 5 January 2027)
are not in them.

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
implemented for C, and its spelling is shared with Clang; Clang's own
items, such as `polyhedral`, are accepted and do nothing.

`#pragma loopopt fuse_group(N)` (patch 0013) in front of loop nests of
one function that follow one another: those with the same number are
fused, without an option. The fusion pass now takes loop nests, for
declared arrays whose rows the nests go through alike. Three nests of
3000 x 3000 doubles: 0.50 s apart, 0.29 s fused. Nests whose arrays are
reached through pointers (patch 0018) get a second version each and one
test at run time in front of the group, and the copies run if two arrays
overlap: 0.59 s apart, 0.41 s fused. Patch 0018 alone gives wrong
results where one nest reads the row above the row that the next nest
writes through the same pointer; patch 0019 corrects that, and patch 0020 an internal error where a
further loop of the group is tried and not taken, so take all three.
The nests can be inside another loop: 0.59 s to 0.41 s inside 20 time
steps. `contrib/fuse-group-search.py` (patch 0021) builds and runs a
program once for every grouping of a row of nests and prints them from
the fastest to the slowest.

**Loop interchange of the matrix product** (patch 0010) needs no option:
it changes the interchange pass that `-O3` already runs. The pass refused
every floating-point sum of the inner loop without `-fassociative-math`;
for a sum that is stored to an element of an array nothing is
reassociated, and it is now taken. 1024 x 1024 doubles: 0.78 s to 0.17 s,
with the results of `-O0` to the last bit. Unlike the options above, this
changes what `-O3` does for every program.

**Arrays that may overlap** (patch 0014): a loop nest whose arrays are
reached through pointers is interchanged in a version that runs if a test
at run time finds the arrays apart; a copy of the nest as it was runs
otherwise. `--param loop-interchange-max-overlap-checks=0` turns the test
off. PolyBench 3mm: 1.90 s to 0.42 s.

**A start that is computed** (patch 0015): the sum that begins with
`d[i][j] *= beta` in front of the inner loop is interchanged as well.
PolyBench 2mm: 1.28 s to 0.28 s.

**Not into a floating-point sum for few pages** (patch 0016): an
interchange after which the inner loop adds up one element in order,
where it can be vectorized now, is refused unless the inner loop touches
more pages than `--param loop-interchange-tlb-entries` (1536). Without
this rule PolyBench's syrk was 11 per cent slower; with it no kernel of
the 30 is slower than without interchange.

The twenty-three commits are also in `loop-patches/` as patch files. The first
nine are in `rpm/loop-patches/` under the names that the spec file gives
them.

The options are off by default. They are described, with measurements and
with the cases in which they must not be used, in the documents on the
branch `research-docs` (`flags_and_knobs.pdf` first).

**These are prototypes and have had far less testing than the code model
series.** Array remapping and loop fusion were each developed on one
program (519.lbm_r and libquantum 0.2.4) and have a few tests of their
own. GCC's execution tests were run with `-floop-unfolding` only. All of GCC's C
test suite (`make check-gcc`) was run on this branch on 5 January 2027
and compared with `main`: 216,398 passes, and no failure that `main`
does not have. That says the options do no harm when they are off; it
says little about them when they are on.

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
