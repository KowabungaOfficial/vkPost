`librashader.h` is the C header of [librashader](https://github.com/SnowflakePowered/librashader) (MIT, see its
header), from commit 9d0116f86aadb866b0275b19a9fe48ee29b165e7 (librashader 0.12.1, API version 5, ABI 2). vkPost
only uses its types: it loads `librashader.so` at run time (see `src/retroarch_common.cpp`), so neither building nor
running vkPost needs librashader unless RetroArch shaders are used.
