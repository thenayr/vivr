#!/bin/bash
# The ring's size in the generators (mvfg.inc fg_spv_sized; upstream #250's identity check, for VIVR's two generators).
# For each pass of mvfg.comp and mvfg_classic.comp and each size: (a) the source with the ring's specialization
# constants written as plain constants of that size (at 2560x1440: the source as it was before), (b) the source as
# built, sized by fg_spv_sized itself (extracted from mvfg.inc); both through the same spirv-opt passes, compared as
# disassembly. Needs glslangValidator, spirv-opt, spirv-dis and a C compiler (the vivr-replay image has them):
#   docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -v "$PWD":/w vivr-replay:latest \
#     bash /w/native/m3b3/tests/run_ring_spv_test.sh
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
CC="${CC:-cc}"

# fg_spv_sized, as the module has it
sed -n '/fg-spv-sized-begin/,/fg-spv-sized-end/p' "$HERE/mvfg.inc" > "$T/sized.inc"
grep -q 'static const uint32_t \*fg_spv_sized' "$T/sized.inc" || { echo "FAIL: fg_spv_sized not found in mvfg.inc"; exit 1; }
cat > "$T/sized.c" <<'C'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sized.inc"
int main(int argc, char **argv) /* in.spv w h out.spv: exit 2 = refused, 3 = src returned unchanged */
{
    FILE *f = fopen(argv[1], "rb");
    static uint32_t src[1 << 20];
    const uint32_t words = (uint32_t)(fread(src, 4, 1 << 20, f));
    fclose(f);
    uint32_t *copy = NULL;
    const uint32_t *out = fg_spv_sized(src, words, (uint32_t)atoi(argv[2]), (uint32_t)atoi(argv[3]), &copy);
    if (!out)
        return 2;
    f = fopen(argv[4], "wb");
    fwrite(out, 4, words, f);
    fclose(f);
    free(copy);
    return out == src ? 3 : 0;
}
C
"$CC" -O1 -o "$T/sized" "$T/sized.c"

# frozen, folded, optimised; then each constant's id replaced by its value (the constants' order follows how
# they were declared, which differs between the two) and the other ids numbered in the order they appear
opt() {
    spirv-opt --target-env=vulkan1.1 --freeze-spec-const --fold-spec-const-op-composite --strip-debug -O \
        --unify-const --compact-ids "$1" -o "$1.o"
    spirv-dis --raw-id "$1.o" | python3 -c '
import re, sys
lines = [l for l in sys.stdin.read().splitlines() if "SpecId" not in l]
CONST = r"\s*(%\d+) = (OpConstant|OpConstantComposite|OpConstantTrue|OpConstantFalse|OpConstantNull) (.*)$"
const = {}
for l in lines:  # by value: scalars and composites of them, their types numbered as the rest
    m = re.match(CONST, l)
    if m:
        const[m.group(1)] = "#" + m.group(2) + "(" + m.group(3) + ")"
ids = {}
def ren(m):
    t = m.group(0)
    if t in const:
        return re.sub(r"%\d+", ren, const[t])
    return ids.setdefault(t, "%%%d" % len(ids))
for l in lines:
    if not re.match(CONST, l):
        print(re.sub(r"%\d+", ren, l).strip())
' > "$1.dis"
}
# <source> <passes> <width const> <height const>
check() {
    local src=$1 npass=$2 cw=$3 ch=$4 fail=0
    for size in 2560x1440 1728x972 1344x760 1920x1080 1288x720 1984x1116 1728x1680 640x360; do
        local w=${size%x*} h=${size#*x}
        sed -e "s/^layout(constant_id = 0) const uint $cw = 2560u;/const uint $cw = ${w}u;/" \
            -e "s/^layout(constant_id = 1) const uint $ch = 1440u;/const uint $ch = ${h}u;/" "$HERE/$src" > "$T/a.comp"
        grep -q "^const uint $cw = ${w}u;" "$T/a.comp" && grep -q "^const uint $ch = ${h}u;" "$T/a.comp" ||
            { echo "FAIL: $src has no specialization constants $cw / $ch"; exit 1; }
        for p in $(seq 0 $((npass - 1))); do
            glslangValidator -V --target-env vulkan1.1 -DPASS=$p -o "$T/a.spv" "$T/a.comp" > "$T/log" || { cat "$T/log"; exit 1; }
            glslangValidator -V --target-env vulkan1.1 -DPASS=$p -o "$T/b0.spv" "$HERE/$src" > "$T/log" || { cat "$T/log"; exit 1; }
            local rc=0
            "$T/sized" "$T/b0.spv" "$w" "$h" "$T/b.spv" || rc=$?
            if [ "$size" = 2560x1440 ]; then
                [ $rc = 3 ] || { echo "FAIL: $src pass $p: 2560x1440 not left unchanged (rc $rc)"; fail=1; continue; }
            elif [ $rc != 0 ]; then
                echo "FAIL: $src pass $p $size: fg_spv_sized rc $rc"; fail=1; continue
            fi
            spirv-val --target-env vulkan1.1 "$T/b.spv"
            opt "$T/a.spv"
            opt "$T/b.spv"
            if cmp -s "$T/a.spv.dis" "$T/b.spv.dis"; then :; else
                echo "FAIL: $src pass $p $size: the sized module differs from the source at that size"
                diff "$T/a.spv.dis" "$T/b.spv.dis" | head -20
                fail=1
            fi
        done
        [ $fail = 0 ] && echo "OK: $src, $npass passes at $size"
    done
    return $fail
}
rc=0
check mvfg.comp 10 RW RH || rc=1
check mvfg_classic.comp 8 MAX_RW MAX_RH || rc=1
exit $rc
