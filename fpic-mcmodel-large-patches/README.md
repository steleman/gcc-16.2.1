# The large code model series, as patch files

The nine patches of the `-mcmodel=large -fPIC` series for GCC 16.2.1, in
`-p1` form. They apply with `patch -p1 --fuzz=0` to the unpacked tarball
`gcc-16.2.1-20261029.tar.xz`, with or without Fedora's patches, and are the
same changes as the nine commits on `main` that follow `Apply Fedora 44
patches.`

The Fedora spec file in `../rpm/` lists them as `Patch200` to `Patch208`.
Each patch begins with its description and its ChangeLog entries.
