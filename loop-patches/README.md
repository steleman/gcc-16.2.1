# The loop work, as patch files

The twenty-three patches of the loop work for GCC 16.2.1, in `-p1` form. They are
the same changes as the commits on this branch that follow `main`, written
out with `git format-patch`, and they apply in order to the tree of `main`
(`git am`, or `patch -p1`).

| Patch | Subject |
|---|---|
| 0001 | ipa: Add `-fremap-arrays`, heap arrays of records laid out as records of arrays |
| 0002 | ipa-inline: Add `-flto-loop-fusion`: keep routines that are a loop inlinable |
| 0003 | ipa: Flag versioning for `-flto-loop-fusion`, and inlining of loop routines |
| 0004 | tree-optimization: Add a loop fusion pass for `-flto-loop-fusion` |
| 0005 | tree-if-conv: Add `-fstore-loaded-memory` |
| 0006 | vect: Add `-fruntime-overlap-check=<n>` |
| 0007 | tree-optimization: Add loop unfolding, `-floop-unfolding` |
| 0008 | c: Add `#pragma loopopt`, the loop options for one loop, function or array |
| 0009 | c: `#pragma loopopt interchange` and `nointerchange` |
| 0010 | tree-optimization: Interchange loops with a simple FP reduction |
| 0011 | c: `#pragma loopopt`: accept `polyhedral` and `nopolyhedral` |
| 0012 | c: `#pragma loopopt`: accept `fuse_group(N)` |
| 0013 | tree-optimization: `#pragma loopopt fuse_group(N)`, and fusion of loop nests |
| 0014 | tree-optimization: Interchange loops behind a run-time test for overlap |
| 0015 | tree-optimization: Interchange loops with a reduction whose start is computed |
| 0016 | tree-optimization: Do not interchange into a floating-point sum for few pages |
| 0017 | testsuite: `vect-alias-check-4.c` expects the message of `-fruntime-overlap-check` |
| 0018 | tree-optimization: Fuse loop nests whose arrays are reached through pointers (needs 0019 and 0020) |
| 0019 | tree-optimization: Fusing nests through one pointer: measure the whole row (corrects wrong results of 0018) |
| 0020 | tree-optimization: Fusing through pointers: a loop that is not taken leaves no tests (corrects an internal error of 0018) |
| 0021 | contrib: `fuse-group-search.py`, to measure every grouping of loop nests |
| 0022 | tree-optimization: Interchange: the TLB rule takes the page size and the TLB of the machine |
| 0023 | tree-optimization: Interchange: the TLB rule is for one column |

Each patch begins with its description and its ChangeLog entries. The
patches of the large code model series, which `main` already has, are in
`../fpic-mcmodel-large-patches/`.
