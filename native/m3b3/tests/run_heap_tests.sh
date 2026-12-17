#!/bin/bash
# heap.cpp on the host: the large-block reuse (heap_reuse_test.cpp) and the compile arena with its extra arenas
# (heap_arena_test.cpp). heap.cpp's allocator is renamed (lsfg_malloc, ...) so the test program keeps glibc's.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
CXX="${CXX:-g++}"
"$CXX" -O1 -std=c++17 -I"$HERE/.." -c -Dmalloc=lsfg_malloc -Dfree=lsfg_free -Dcalloc=lsfg_calloc -Drealloc=lsfg_realloc \
    -Dposix_memalign=lsfg_posix_memalign -Daligned_alloc=lsfg_aligned_alloc -Dmemalign=lsfg_memalign \
    "$HERE/heap.cpp" -o "$T/heap.o"
for t in heap_reuse_test heap_arena_test; do
    "$CXX" -O1 -std=c++17 "$HERE/tests/$t.cpp" "$T/heap.o" -o "$T/$t"
    "$T/$t"
done
