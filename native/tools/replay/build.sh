#!/bin/bash
# In the vivr-replay image (replay.py build / run runs it): compile what the VR stereo replay runs, from the live
# sources, with the console's commands, and the host:
#   vrstereo.comp      -> vrstereo.spv        (gen_vrstereo_spv_h.sh: glslangValidator -V --target-env vulkan1.1, spirv-val)
#   the same + a probe -> vrstereo_probe.spv  (binding 13: the eye pixels taking the hole branch; replay only)
#   mvfg_classic.comp  -> mvfgc1.spv          (gen_mvfg_spv_h.sh, -DPASS=1: the VR generator's prep, for synthetic sets)
#   vrhist.comp        -> vrhist.spv          (gen_vrhist_spv_h.sh: the history fill's pass, phase1 bit 2)
#   vrgapaa.comp       -> vrgapaa.spv         (gen_vrgapaa_spv_h.sh: Gap AA / Gap rows, eye_geom bits 28-29)
#   replay_vrstereo.cpp -> replay_vrstereo
# VRSTEREO_COMP=<file> compiles that vrstereo.comp instead of the tree's, into VRSTEREO_OUT (replay.py --comp).
# REPLAY_ROOT: the repository (default /work, the image's mount); VULKAN_INC: Vulkan headers if the host has none.
set -euo pipefail
cd "${REPLAY_ROOT:-/work}"
O=native/tools/replay/build
mkdir -p "$O"
glsl() { # <out.spv> <source> [defines]
  local out=$1 src=$2
  shift 2
  glslangValidator -V --target-env vulkan1.1 "$@" -o "$out" "$src" > "$out.log" || { cat "$out.log"; exit 1; }
  spirv-val --target-env vulkan1.1 "$out"
}
SO="${VRSTEREO_OUT:-$O}"
SRC="${VRSTEREO_COMP:-native/m3b3/vrstereo.comp}"
mkdir -p "$SO"
glsl "$SO/vrstereo.spv" "$SRC"
rm -f "$SO/vrstereo_probe.comp" "$SO/vrstereo_probe.spv"
# the probe: the same source with a side write where the hole branch is taken (its eye images must stay the module's:
# replay_vrstereo compares them word for word). A source without the anchors gets none: no hole mask
python3 - "$SRC" "$SO/vrstereo_probe.comp" <<'EOF'
import sys
s = open(sys.argv[1]).read()
decl = """
// replay only (native/tools/replay/build.sh): the eye pixels that take the hole branch
layout(std430, set = 0, binding = 13) buffer ReplayHoles { uint w[]; } replay_holes;
void replay_hole(uvec2 o, bool blk, vec2 q) // q: where the eye pixel looks into the frame (4K px), the far side
{
    for (uint j = 0u; j < (blk ? 4u : 1u); j++)
    {
        const uvec2 p = o + uvec2(j & 1u, j >> 1u);
        if (p.x < 2u * ew() && p.y < eh())
            replay_holes.w[p.y * 2u * ew() + p.x] = 0x80000000u | (uint(q.y) << 16u) | uint(q.x);
    }
}
"""
main, branch = "\nvoid main()\n", "    vec4 c;\n    if (hole != 0.0"
if s.count(main) != 1 or s.count(branch) != 1:
    print("probe: the anchors are not in this vrstereo.comp - no hole mask")
    sys.exit(0)
s = s.replace(main, decl + main).replace(branch, "    if (hole != 0.0)\n        replay_hole(o, blk, q);\n" + branch)
open(sys.argv[2], "w").write(s)
EOF
[ -f "$SO/vrstereo_probe.comp" ] && glsl "$SO/vrstereo_probe.spv" "$SO/vrstereo_probe.comp"
glsl "$O/mvfgc1.spv" native/m3b3/mvfg_classic.comp -DPASS=1
glsl "$O/vrhist.spv" native/m3b3/vrhist.comp
glsl "$O/vrgapaa.spv" native/m3b3/vrgapaa.comp
[ "$SO" = "$O" ] || cp "$O/mvfgc1.spv" "$O/vrhist.spv" "$O/vrgapaa.spv" "$SO/" # replay_vrstereo takes them from the vrstereo.spv's folder
# the console's modules? (the tree's sources only: the committed headers are compiled from them)
python3 - "$SO/vrstereo.spv" "$SRC" "$O/mvfgc1.spv" "$O/vrhist.spv" "$O/vrgapaa.spv" <<'PY'
import re, struct, sys
def words(path):
    b = open(path, "rb").read()
    return list(struct.unpack("<%dI" % (len(b) // 4), b))
def header(path, name):
    m = re.search(r"static const uint32_t %s\[\] = \{(.*?)\};" % name, open(path).read(), re.S)
    return [int(x, 16) for x in re.findall(r"0x[0-9a-f]{8}", m.group(1))]
checks = [(sys.argv[3], "native/m3b3/mvfg_classic_spv.h", "g_mvfgc_spv1"),
          (sys.argv[4], "native/m3b3/vrhist_spv.h", "g_vrhist_spv"),
          (sys.argv[5], "native/m3b3/vrgapaa_spv.h", "g_vrgapaa_spv")]
if sys.argv[2] == "native/m3b3/vrstereo.comp":
    checks.insert(0, (sys.argv[1], "native/m3b3/vrstereo_spv.h", "g_vrstereo_spv"))
for spv, h, name in checks:
    a, b = words(spv), header(h, name)
    print(f"{spv}: {'word for word' if a == b else 'NOT'} the committed {h} ({len(a)} words, the header {len(b)})")
PY
INC=${VULKAN_INC:+-I$VULKAN_INC}
if [ ! -x "$O/replay_vrstereo" ] || [ native/tools/replay/replay_vrstereo.cpp -nt "$O/replay_vrstereo" ]; then
  g++ -O2 -std=c++17 $INC -o "$O/replay_vrstereo" native/tools/replay/replay_vrstereo.cpp -lvulkan
fi
echo "replay: shaders + host built in $O (vrstereo from $SRC into $SO)"
