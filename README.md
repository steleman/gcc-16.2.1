# Research documents

This branch holds the documents of the loop optimization work, as LaTeX
source and as PDF. It has no compiler source. The GCC 16.2.1 source with
the changes that the documents describe is on the branch `loop-work` of
this repository; `main` has GCC 16.2.1 with the large code model series
only, which is what the Fedora 44 packages are built from.

| Document | What it covers |
|---|---|
| `research-docs/flags_and_knobs` | Every option, for Clang and for GCC, with what was measured and how to reproduce it |
| `research-docs/loop-unrolling/design` | The remainder of loops unrolled at run time (LLVM) |
| `research-docs/array-remapping/design` | Array remapping: `-farray-remapping` in Clang, `-fremap-arrays` in GCC |
| `research-docs/loop-fusion/design` | Loop fusion at link time: `-flto-loop-fusion` in Clang and in GCC |
| `research-docs/loop-nests/design` | Loop nests of dense linear algebra: loop interchange, tiling through Polly, fusion groups, and the measurements on PolyBench (LLVM, and loop interchange in GCC) |

The GCC options described are `-fremap-arrays`, `-flto-loop-fusion`,
`-fstore-loaded-memory`, `-fruntime-overlap-check=` and `-floop-unfolding`.
Loop interchange of the matrix product at `-O3` needs no option.

The program that loop fusion was measured on, libquantum 0.2.4, is at
https://github.com/steleman/libquantum-0.2.4. The options reference has the
commands to build and run it, before and after, from a clone.

The same documents are in the LLVM repository,
https://github.com/steleman/llvm-23.1.8, in `research-docs/` on the branch
`loop-advisor`.
