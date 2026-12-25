# Zstandard for the Windows client

Source only, under the upstream BSD option. Linux always uses system libzstd.
Upstream [zstd 1.5.7](https://github.com/facebook/zstd/releases/tag/v1.5.7),
archive `zstd-1.5.7.tar.gz`, SHA-256
`eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3`.

From the extracted release, with OUT set to this directory (absolute path):

    cp LICENSE lib/zstd.h lib/zstd_errors.h "$OUT/"
    cd build/single_file_libs
    python3 combine.py -r ../../lib -x legacy/zstd_legacy.h -k zstd.h -o zstd.c zstd-in.c
    sed 's|"../zstd.h"|"zstd.h"|g' zstd.c > "$OUT/zstd.c"

The include path adjustment lets the generated file sit next to its header.
On updates review the embedded notices (including libdivsufsort-lite) and
refresh THIRD-PARTY-NOTICES.txt at the project root.
