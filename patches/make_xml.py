import sys
E, OUT = sys.argv[1], sys.argv[2]
data = open(E, 'rb').read()
BASE = 0x400000                      # patch address = ELF vaddr + 0x400000 (text file offset = vaddr + 0x4000)
def orig(addr, n):
    va = addr - BASE
    if va < 0x8f692dc: off = va + 0x4000                     # text
    elif 0xa3f0000 <= va < 0xa3f0000 + 0x7ee4b6: off = va - 0xa3f0000 + 0xa3f4000   # data
    elif 0x8f692dc <= va and va + n <= 0x8f6c000: return bytes(n)   # the text's zero-filled padding up to .rodata (not in the file)
    else: raise SystemExit(f"{addr:#x} not file-backed")
    return data[off:off + n]
# (address, original bytes, new bytes) — originals are checked against this eboot
fps = [(0x045ec831, "c5fa110567ec9b06", "9090909090909090"),   # vmovss xmm0 -> frame-time limit (init path)
       (0x04373ef3, "c5fa1105a575c306", "9090909090909090"),   # vmovss xmm0 -> frame-time limit (settings path)
       (0x0afab4a0, "8988083d",         "3ec3ae39")]           # limit 1/30 s -> 1/3000 s
def flip(rate):  # sceVideoOutSetFlipRate(handle, interval-1) -> (handle, rate) at all three call sites
    r = f"{rate:02x}000000"
    return [(0x048a3300, "89de4531f683ee01410f42f6",   "be" + r + "4531f6" + "90909090"),
            (0x0891c8a8, "89de4531f683ee01410f42f6",   "be" + r + "4531f6" + "90909090"),
            (0x08922321, "4489f64531ff83ee01410f42f7", "be" + r + "4531ff" + "9090909090")]
# the PSSR availability check's PLT stub -> "xor eax,eax; ret": what the 13.00 backport writes (found from its
# fingerprint with native/tools/fp_solve.c). The game then uses the fallback upscaler the frame generation reads.
pssr_off = [(0x09367550, "ff250a", "31c0c3")]
# PSSR off with Pro mode kept: the stub above is the game's one "is this a Pro" answer (56 callers, cached in one byte
# at 0xe0e7650 that ~100 places read: quality tier, memory, PSSR), so it turns every Pro feature off. The PSSR resolver
# (0x62e5ee0) alone sets "PSSR available" (bit 0x10 of the capability mask 0xb3d212c, or byte [rbx],0x10); without it
# the upscaler choice (0x64b0f40) takes the fallback, the one frame generation reads, and the rest stays Pro.
pro_mode = [(0x066e5f1a, "800b10", "0f1f00")]
# PSSR at 35 / 40 / 45 / 52 / 60 %: PSSR::GetRenderDimensions (vtable +0x58 of the PSSR upscaler, 0x62e6b90) takes its
# scale from a preset table and multiplies the output size by it at 0x62e6c07 (every render-size query runs it). Here
# it jumps to a stub in the text padding (VA 0x8f6bd00, clear of VI-Patch's pieces, native/one/cave_layout.h) that
# loads the scale from the float at .bss 0xe7c5fb4 (APPLIED; 0: the stub's own constant, the launch's scale), and,
# only while the game runs its device reset (byte 0xe3bdd41 = 1, set by 0x852fa50), first copies a non-zero float at
# 0xe7c5fb0 (WANTED) into APPLIED: the reset is where the game re-makes its render targets from the new size, so the
# queries before it keep the size the targets have. Our module (native/m3b3/vr.inc vr_pssr_live_poll) writes WANTED
# and asks for the reset; without it (the PS Patch System alone) the scale is the constant. 3840x2160 times the scale
# rendered, upscaled by PSSR to 4K. With PSSR kept only (native/one/patches.inc: the VR resolutions "PSSR NN %").
# Upstream #164 (bsk193, 35 % as a fixed float), bytes by NBT, Criminal, HSgod, ZiZc3, EizoVoid, leomars32012-cyber.
# Console 2026-12-04 (VR, the club): at 35 % GPU wait 8.1 -> 6.1 ms a block against 1296p with PSSR off.
PSSR_SITE, PSSR_CONT, PSSR_STUB = 0x62e6bc5, 0x62e6c07, 0x8f6bd00               # VAs
PSSR_WANT, PSSR_APPLIED, PSSR_IN_RESET = 0xe7c5fb0, 0xe7c5fb4, 0xe3bdd41
def pssr_scale(scale):
    import struct as _s
    def rel(at, n, target): return _s.pack("<i", target - (at + n)).hex()
    S = PSSR_STUB
    stub = ("803d" + rel(S, 7, PSSR_IN_RESET) + "00"          # cmp byte [in_reset], 0
            + "7410"                                          # je .use
            + "8b05" + rel(S + 9, 6, PSSR_WANT)               # mov eax, [wanted]
            + "85c0" + "7406"                                 # test eax, eax; jz .use
            + "8905" + rel(S + 19, 6, PSSR_APPLIED)           # mov [applied], eax
            + "8b05" + rel(S + 25, 6, PSSR_APPLIED)           # .use: mov eax, [applied]
            + "85c0" + "7505"                                 # test eax, eax; jnz .ok
            + "b8" + _s.pack("<f", scale).hex()               # mov eax, <the launch's scale>
            + "c5f96ec0"                                      # .ok: vmovd xmm0, eax
            + "e9" + rel(S + 44, 5, PSSR_CONT))               # jmp to the game's multiply
    assert len(stub) == 49 * 2
    return [(PSSR_SITE + BASE, "4181f870080000751a81f9", "e9" + rel(PSSR_SITE, 5, S) + "90" * 6),
            (PSSR_STUB + BASE, "00" * 49, stub)]
# the heat haze switch (the VR menu's Heat haze row): live switches (native/m3b3/vr.inc vr_pssr_live_poll) left the
# game's heat haze drawn over everything beyond ~30 m after about half of them, until a restart (console 2026-12-04,
# preset off, any launch scale; with the haze off through the switches it was wrong too once back on, and off 2.5 s
# then on again did not clear it). The game's test for an active haze layer (0x62a98f0: four layers in the frame's
# timecycle data, any with a strength), called by the post effects (0x3837eff) and the upscaler (0x642ab86), goes
# through a stub: while the byte at .bss HAZE_OFF is 0 (as the game starts) it runs the test's first instruction and
# goes back; while it is 1 (vr.inc vr_haze_poll: the row's AUTO after a live switch, or OFF) it answers 0, so both
# take the game's own no-haze path (a 1x1 texture, as on cold days and at night). Answering 0 always: fresh 52, -> 45,
# -> 52, -> 45, -> 40, -> 52 all clear. nayr.
HAZE_SITE, HAZE_STUB, HAZE_OFF = 0x62a98f0, 0x8f6bdc0, 0xe7c5fac   # VAs; HAZE_OFF = vr.inc VR_VA_HAZE_OFF
def heat_haze_live():
    import struct as _s
    def rel(at, n, target): return _s.pack("<i", target - (at + n)).hex()
    S = HAZE_STUB
    stub = ("803d" + rel(S, 7, HAZE_OFF) + "00"                # cmp byte [haze_off], 0
            + "750a"                                          # jne .off
            + "c5fa104f64"                                    # vmovss xmm1, [rdi + 0x64] (the test's first one)
            + "e9" + rel(S + 14, 5, HAZE_SITE + 5)            # jmp back into the test
            + "31c0c3")                                       # .off: xor eax, eax; ret (no haze layer)
    assert len(stub) == 22 * 2
    return [(HAZE_SITE + BASE, "c5fa104f64", "e9" + rel(HAZE_SITE, 5, S)),
            (HAZE_STUB + BASE, "00" * 22, stub)]
# the script tick (Fly like Superman: native/m3b3/menu.inc fly_tick): the game's PLAYER_PED_ID native (its handler,
# called many times a frame by the running scripts, on the script threads) goes through a stub in the padding. The stub
# runs the native (its first three instructions - push rbp; mov rbp, rsp; push r15, nothing rip-relative - moved into
# the stub, then back into it) and then, while the .bss qword TICK_SLOT is not zero, calls that with the native's
# context (rdi: +0x00 the arguments, +0x08 the result - the player's 16-byte ped handle by then). Our module writes the
# slot: the game's natives must run on a script thread (one called from the pad thread crashed the game, c34). On its
# own (the slot 0) it changes nothing. On by itself at every launch (native/one/patches.inc). nayr.
TICK_SITE, TICK_STUB, TICK_SLOT = 0x6c7c1d0, 0x8f6be00, 0xe7c5fa0   # VAs; TICK_SLOT = menu.inc FLY_VA_TICK_SLOT
def script_tick():
    import struct as _s
    def rel(at, n, target): return _s.pack("<i", target - (at + n)).hex()
    S, O = TICK_STUB, TICK_STUB + 28
    stub = ("53" + "4889fb"                                   # push rbx; mov rbx, rdi (the context)
            + "e8" + rel(S + 4, 5, O)                         # call .orig (the native)
            + "488b05" + rel(S + 9, 7, TICK_SLOT)             # mov rax, [slot]
            + "4885c0" + "7405"                               # test rax, rax; jz .done
            + "4889df" + "ffd0"                               # mov rdi, rbx; call rax
            + "5b" + "c3"                                     # .done: pop rbx; ret
            + "554889e54157"                                  # .orig: the native's first three instructions
            + "e9" + rel(O + 6, 5, TICK_SITE + 6))            # jmp back into the native
    assert len(stub) == 39 * 2
    return [(TICK_SITE + BASE, "554889e54157", "e9" + rel(TICK_SITE, 5, S) + "90"),
            (TICK_STUB + BASE, "00" * 39, stub)]
pssr_35 = pssr_scale(0.35)
# PSSR's sub-pixel jitter length (upstream 0d8af16, bsk193; PS5 Pro, VR, applied by the loader where PSSR is kept -
# native/one/patches.inc). The PSSR upscaler makes its own Halton 2,3 jitter (vtable slot 10, VA 0x62e69d0) and wraps
# the frame counter after 32 frames in two places ("and ecx,0x1f" where the sequence is computed, VA 0x62e6a16; "and
# eax,0x1f" where the counter is stored, VA 0x62e72fb). 32 phases suit the game's own 1.5x; a kept scale upscales far
# more (35 % = 2.86x, which wants ~65 by 8 x ratio^2), so thin bright detail - sky and sun behind foliage - breaks
# into flickering dots in the real frames. 128 phases: both mask bytes 1f -> 7f (read back on the console as 128
# distinct offsets, period 128; upstream's eyes: fewer the higher it went, never-wrapping (ff) worse again). No GPU
# cost, so the loader puts it in at any kept scale. These two sites straddle the scale site 0x66e6bc5 but do not touch
# it (0x66e6a18 and 0x66e72fd, 1 byte each).
pssr_jitter = [(0x066e6a18, "1f", "7f"),
               (0x066e72fd, "1f", "7f")]
# and its texture LOD bias (upstream 0d8af16, bsk193): with PSSR the game adds an extra -1 to log2(render / output),
# so a kept scale oversharpens the alpha-tested foliage that already sparkles (-2.51 at 35 %, sharper than anything the
# game ships; -1.58 at the game's own size). The "- 1" (an 8-byte vaddss with the constant at VA 0x9c7b0ac) is dropped
# in the set-up (VA 0x62e6359) and in the per-frame apply (VA 0x62e7b1e, which recomputes it): -1.51 at 35 %, about
# what the game uses at its own PSSR size. The loader puts it in only at the low kept scales where it helps (35 / 40 %;
# patches.inc). Both sites (0x66e6359, 0x66e7b1e, 8 bytes) are clear of the scale site 0x66e6bc5 and stub.
pssr_lodbias = [(0x066e6359, "c5fa58054b4d9903", "0f1f840000000000"),
                (0x066e7b1e, "c5fa580586359903", "0f1f840000000000")]
# the PS5 preset with PSSR kept: 22 of the readers of the cached "is this a Pro" byte (0xe0e7650) moved to a byte that
# reads 0, so the game picks the base PS5's graphics preset (not the Pro's ray-traced tiers) while PSSR stays. Criminal,
# Raul (VI-Patch); upstream #164.
ps5_preset = [(0x01471014, "3866070d", "c05bc208"), (0x02096653, "f90f450c", "81050008"),
              (0x03909c44, "07dabd0a", "8fcf7806"), (0x03ce6abd, "8f0b800a", "17013b06"),
              (0x0420fb6b, "e07a2d0a", "6870e805"), (0x04371ee0, "6c57170a", "f44cd205"),
              (0x045c5882, "ca1df209", "5213ad05"), (0x048a46e3, "692fc409", "f1247f05"),
              (0x0499bcad, "9fb9b409", "27af6f05"), (0x0499d560, "eca0b409", "74966f05"),
              (0x067ef6b0, "9b7fcf07", "23758a03"), (0x07356c17, "340a1907", "bcffd302"),
              (0x08828de8, "63e8cb05", "ebdd8601"), (0x08828e05, "46e8cb05", "cedd8601"),
              (0x08828ec5, "86e7cb05", "0edd8601"), (0x08828ee2, "69e7cb05", "f1dc8601"),
              (0x0882a875, "d6cdcb05", "5ec38601"), (0x0882a892, "b9cdcb05", "41c38601"),
              (0x0882a956, "f5cccb05", "7dc28601"), (0x0882a973, "d8cccb05", "60c28601"),
              (0x0891ca7b, "d0abbc05", "58a17701"), (0x08f6eab8, "948b5705", "1c811201")]
# base PS5: the game reserves its GPU memory as ONE 6236 MiB (0x185c00000) direct-memory block, and the size is an
# imm64 at exactly 10 places, all comparing it with one "used" counter (going over budget only raises a soft per-frame
# flag). A base PS5 has ~76 MiB left after it - too little for the frame generation's 4 display buffers and memory -
# so the block is made 1 GiB smaller at all 10 places. Measured on a base PS5, 11.40 (docs/base-ps5-11.40).
arena_sites = [0x0107a3e1, 0x0107a627, 0x0188f3b7, 0x068a230e, 0x06ba2cf2,
               0x08880de4, 0x088811d7, 0x089443a4, 0x08f032ec, 0x08f03968]
arena_minus_1g = [(a, "0000c08501000000", "0000c04501000000") for a in arena_sites]
# the game's own FPS counter (persistent_assets/fps_counter): three checks of one launch-parameter flag skipped, and
# its FPS/CPU reader fixed - the release build never turns the frame-start timestamps of its 5-slot ring into
# durations, so the reader takes ring[i] - ring[i-1] (36 bytes at 0x09369480, called from the reader).
fps_counter = [(0x01b51dec, "74", "eb"),
               (0x056f0d8e, "0f8507020000", "909090909090"),
               (0x0564aa50, "0f85a2000000", "909090909090"),
               (0x09369480, "00" * 36, "56488d05c83c04028d710483fe05720383ee05488b0cc8482b0cf04889c8488b0cf25ec3"),
               (0x01b51e92, "488d05b7b28509c1e103488b0401488b0c11", "e8e975810790909090909090909090909090")]
# motion blur off: both reads of the motion-blur setting (mov al,[rax+0x528]) become xor al,al. Blur smears exactly what
# frame generation interpolates. Sites as documented by leomars32012-cyber's FPS unlocker, applied this way by
# LPZ Framegen (Lilpez, GPL-3.0); no code from either project is included.
motion_blur_off = [(0x04467792, "8a8028050000", "30c090909090"),
                   (0x068bbf36, "8a8028050000", "30c090909090")]
# skip the publisher's logo movie at startup: the jump into the movie path is redirected through a check written into
# the int3 padding after it. ZiZc3's patch (VI-Patch / the PS Patch System XML), bytes as published.
skip_intro = [(0x04877f43, "cccccccccccccccccc", "c7470801000000eb0f"),
              (0x04877f50, "e94be8ffffcccccccccccccccccccccc", "817f04a45f0e057502ebe8e940e8ffff")]
# the hang / CE-108255-1 when the game is closed from the PS menu after a save was loaded: one flag byte.
# Eizovoid's patch (the PS Patch System XML), byte as published.
close_fix = [(0x069743b2, "20", "01")]
# draw distance: the settings apply (0x3f73f47) copies the LOD scale ([rbx+0xce8]) to the global the streaming and
# LOD code read; a fixed scale goes there instead (mov eax,imm32; vmovd xmm0,eax; the same store). HSgod's lod_scale
# (ps5-fpsunlocker-gta6, GPL-3.0): site and bytes as published, applied by the payload.
def lod(scale):
    import struct as _s
    return [(0x04373f47, "c5fa1083e80c0000c5fa1105b1298209", "b8" + _s.pack("<f", scale).hex() + "c5f96ec08905b229820990")]
# ray-traced sun shadows (RtDirectionalShadows, settings +0x134: base preset 0, the PS5 Pro preset 2) at a fixed tier:
# its six readers load the tier instead (the cmp with 0 becomes test rsp,rsp: "not zero", or cmp rsp,rsp: "zero" for
# tier 0). Console 2026-12-10 (PS5 Pro, VR, the club): tier 2 cost the game ~10 ms a frame, tier 1 with draw distance
# 75% ~3 ms. Pro only. rt_sun is tier 1 on the base preset (the PS5 Pro look).
def rt_sun_tier(t):
    import struct as _s
    i = _s.pack("<I", t).hex()
    return [(0x0332dc61, "448bb134010000", "41be" + i + "90"),                     # mov r14d,[rcx+0x134]
            (0x0332e066, "83bb3401000000", "4885e40f1f4000" if t else "4839e40f1f4000"),  # cmp dword [rbx+0x134],0 (-> setne)
            (0x0332f0a4, "8bb334010000", "be" + i + "90"),                         # mov esi,[rbx+0x134]
            (0x0332f0bb, "8bb334010000", "be" + i + "90"),                         # mov esi,[rbx+0x134]
            (0x0332fae2, "448b8844050000", "41b9" + i + "90"),                     # mov r9d,[rax+0x544] (a copy)
            (0x04639630, "418b8534010000", "b8" + i + "6690")]                     # mov eax,[r13+0x134]
rt_sun = rt_sun_tier(1)
# the VR graphics page's Pro settings (native/one/patches.inc gp_vr_pro), on the PS5 preset or under the Pro's own
# (the Pro graphics tier row): no source sets the Pro's fields apart - one tier read (0x3ce6abd, a ps5_preset site)
# picks all nine together - so each is set at its readers, as rt_sun (RE 2026-12-05). BVH quality (+0xcbc, the same
# funnel into 0xad19914): the Pro's 3, the base preset's 2.
# The sun shadow map quality (settings +0xc64; 1536 / 1280 / 2048 / 4096 at quality 0..3): the Pro's 0 goes with its
# ray-traced sun, the base preset's 2 without it. It has two readers. The settings apply's (0x4374417) only turns it
# into the shadow filter's texel size (1 / size, table 0x9eafca0); the map's own size is picked by the shadow
# renderer from the graphics sub-block (settings +0xc18) at +0x4c (0x332db2e, a jump table to 0x600 / 0x500 / 0x800 /
# 0x1000). Patching the first alone (until 2026-12-08) left the map as it was and the filter scaled for another size
# (ps5-mvfg issue #228, eboot read 2026-12-08). So the value is written into the settings block where the settings
# apply takes it, and both readers see it.
# THE SETTINGS HOOKS (settings_hook): three instructions in a row of the settings apply, where rbx is the settings block
# (0x4373dba, the lea r12,[rbx+0xc18] VI-Patch issue #42 found holds where single loads don't; the instruction before
# and the one after), each the hook of one setting: a jmp to code in the padding that writes the setting's value into
# the block (mov dword [rbx+off], imm32), runs the instruction it replaced and jumps back. Every setting has its own
# site and code, so any combination goes in; two values of one setting: the second is skipped (the loader).
# No data reads: the game's code pages are execute-only, and the first try (2026-12-08), which read its values from
# the padding, crashed the game when the settings were applied (TODO.md: c110 the same). Ps5-mvfg issue #228 ran plain
# movs at 0x4373dba (GI, shadow alpha, sun map, soft filter) on a PS5 Pro across several launches.
SETTINGS_SITES = {  # setting: (its site, the instruction there, its code in the padding)
    0xc6c: (0x04373db4, "8b83100e0000", 0x093694c0),    # GI: mov eax,[rbx+0xe10]
    0xc64: (0x04373dba, "4c8da3180c0000", 0x093694e0),  # the sun shadow map: lea r12,[rbx+0xc18]
    0xd60: (0x04373dc1, "3905bd7c840a", 0x09369500),    # shadow alpha: cmp [rip+0xa847cbd],eax (0xebbba84)
    # the soft-shadow filter (+0xd70; 0..3 = filter 2 / 7 / 11 / 12, issue #42): the next instruction on the apply's
    # path that no branch skips (0x4373dc7's jne skips 0x4373dc9), after its calls; the mov leaves xmm0 alone
    0xd70: (0x04373dfb, "c5fa11852cf9ffff", 0x09369520)}  # vmovss [rbp-0x6d4],xmm0
def settings_hook(off, value):
    import struct as _s
    site, ins, at = SETTINGS_SITES[off]
    n = len(ins) // 2
    moved = ins
    if ins.startswith("3905"):  # rip-relative: the same target from the padding
        target = site + n + _s.unpack("<i", bytes.fromhex(ins[4:12]))[0]
        moved = "3905" + _s.pack("<i", target - (at + 10 + n)).hex()
    code = "c783" + _s.pack("<I", off).hex() + _s.pack("<I", value).hex() + moved
    code += "e9" + _s.pack("<i", site + n - (at + len(code) // 2 + 5)).hex()
    return [(at, "00" * (len(code) // 2), code),
            (site, ins, "e9" + _s.pack("<i", at - (site + 5)).hex() + "90" * (n - 5))]
def sun_map(q):
    return settings_hook(0xc64, q)
def bvh(q):
    import struct as _s
    return [(0x0437444f, "8b83bc0c0000", "b8" + _s.pack("<I", q).hex() + "90")]
rt_sun_pro = rt_sun_tier(2) + sun_map(0)
rt_sun_none = rt_sun_tier(0) + sun_map(2)
# GI and shadow alpha: the PS5 preset's Medium (1) against the Pro's High (2); their rows on the VR graphics page
# (gi-pro / alpha-pro on the PS5 preset, gi-base / alpha-base under the Pro tier). Issue #228: the GI setter
# (0x4648f00) clamps to 0..3 and picks a 0x100-byte row of a table at 0xa1ca910; Medium and High differ in five floats.
gi_pro, gi_base = settings_hook(0xc6c, 2), settings_hook(0xc6c, 1)
alpha_pro, alpha_base = settings_hook(0xd60, 2), settings_hook(0xd60, 1)
# the rest of issue #228's bundle, with alpha_pro the VR Shadows row's PRO on the PS5 preset: the sun shadow map at 4096
# (quality 3; the PS5 preset's 2048, the Pro's 1536 beside its ray-traced sun) and the softest filter (12). The map
# stays out with RT sun shadows PRO (rt_sun_pro sets the Pro's 1536 at the same hook).
sun_map_4096, soft_pro = sun_map(3), settings_hook(0xd70, 3)
# first person on foot, R3 + D-pad right toggles it: the view-mode controller's camera function (0x4bbe045) jumps to a
# check of the pad's R3 + right press in the padding. ZiZc3's "First person" (VI-Patch), bytes as published. With VR on
# the payload applies it by itself, and vr.inc vr_fp_tick presses it once (start in first person).
first_person = [(0x093692e0, "00" * 156, "8b839800000080bbd4000000010f845b5ac5fb48837d80000f845a4dc5fb80bbd0000000000f854d4dc5fb6683bbd6000000000f853f4dc5fb8b0d41a30f0581e10024000081f9002400000f85274dc5fb8b0d2da30f0581e10024000081f9002400000f840f4dc5fb810d11a30f050024000085c00f84935bc5fb83f8020f85f44cc5fb48b9000000000200000048898b9800000031c0e9dc4cc5fb"),
                (0x04fbe045, "80bbd4000000018b83980000000f84f60c0000", "e996b23a049090909090909090909090909090")]
# first-person field of view for the headset: x1.296 on foot (54 -> 70 degrees tall), at least 74.3 in a vehicle, no aim
# zoom unless vr.inc's VR_VA_FOV_ZOOM word is 1 (the menu's Aim zoom). VI-Patch's "First person FOV (VR 70)" 2.0 (nayr,
# GPL-3.0), bytes as published: its code in the padding, the camera function's entry 0x4bbd320. Its call at 0x4b26d54
# goes to a wrapper (0x936bc00, free padding: not used by the PS Patch System's or VI-Patch's entries; the loader's code
# goes around it, native/one/cave.inc) instead: the game's own field of view function (0xe77140), then the float at
# 0xebc5fbc (vr.inc VR_VA_FOV_AIM: the menu's Aim field of view, written only while aiming in first person, else 0):
# - 0: on into the published code after its own call (0x936a30d) - first person at least 70, Aim zoom as it was;
# - else, aiming: under 15 degrees tall (a scope) the game's value stays (vr.inc VR_SCOPE_FOV_DEG magnifies it flat),
#   otherwise it is raised to that float, and the published code is skipped. GTA's own first-person aiming zooms to
#   about 21 degrees (console 2026-12-11, read live; "the FOV is way too narrow"), 51 in the other aiming state.
# Without it a scope was raised to 70 degrees in first person and could not magnify.
fov_vr70 = [(0x0936a300, "00" * 192, "4883ec08e837ceb0f74883c408488b05e4dc85054885c00f849100000083b898000000020f8584000000b809eda53fc5f96ec0c5fa590585c68b04c5fa100d8dc68b04b8cdcc4c3ec5f96ed0c5f25ccab84fec443fc5f96ed0c5f259cac5e857d2c5f25fcab80000803fc5f96ed0c5f25dcab820869442c5f96ed0c5f259cac5fa5fc1b800008c42c5f96ed0c5fa5fd2c5fa11152cbc8505833d21bc8505007504c5f828c2c5fa110513c68b04c3c7050cbc850500000000c30f1f8000000000"),
            (0x0936a3c0, "00" * 18, "48893d31dc8505554889e54157e9542fc5fb"),
            (0x0936bc00, "00" * 74, "4883ec08e837b5b0f74883c408c5fa100da7a38505c5e857d2c5f82fca7626b800007041c5f96ed0c5f82f1590ad8b047712c5f82f0d86ad8b047608c5fa110d7cad8b04c3e9c3e6ffff"),
            (0x04b26d54, "e8e70335fc", "e8a74e8404"),
            (0x04fbd320, "554889e54157", "e99bd03a0490")]
# render resolution: TAA2U::Update (0x66eadc0) sets the render scale (two floats at +0x90 / +0x94, of 2160p) from a
# constant, 0.6667 (1440p) as shipped; a fixed scale goes there instead (mov dword [rdi+0x90], s; mov [rdi+0x94], s;
# ret, into the int3 padding after it). ZiZc3 and HSgod's 1080p / 720p patches (VI-Patch), 1296p at scale 0.6.
def render(scale):
    import struct as _s
    s = _s.pack("<f", scale).hex()
    return [(0x066eadc0, "c4e2791805230c9903c5f8138790000000c3cccccc", "c78790000000" + s + "c78794000000" + s + "c3")]
# ---- the VR set (native/one/patches.inc GP_VR_SET): on by themselves at a VR launch (the headset connected and
# /data/vivr/ps5-fg-vr there), unless /data/vivr/ps5-fg-patch-<id>-off; each also has its own switch for every launch. Bytes as
# published in the PS Patch System's XML (the console's xml_prospero file, 2026-12-11), their authors credited below.
# the vignette (dark corners driving fast or aiming): two branches into its draw always taken. ZiZc3.
vignette_off = [(0x00e724cd, "0f8530010000", "e93101000090"),
                (0x00e722af, "0f85a3000000", "e9a400000090")]
# the dark shading at the screen's top, bottom and sides: its five constants loaded from neutral values instead.
# OverkillLabs3's "No Dark Edges" (not the vignette: the two go together).
dark_edges_off = [(0x068b7466, "c5f81005fe2b2e07", "c5f81005e2767c03"),
                  (0x068b7481, "c5fa1005ff2b2e07", "c5fa100557f77d03"),
                  (0x068b748f, "c5f8c605f42b2e074c", "c5f8c60548f77d034c"),
                  (0x068b754b, "c5fa10058d2b2e07", "c5fa10058df67d03"),
                  (0x068b7559, "c5f8c605822b2e074c", "c5f8c6057ef67d034c")]
# depth of field off: its quality byte 2 -> 0. ZiZc3.
dof_off = [(0x044252bb, "02", "00")]
# eye adaptation in ~0.2 s instead of ~1.5 s: the timecycle's adaptation step multiplier loaded as 5.0 (0.65). nayr.
exposure_fast = [(0x068b546e, "c5fa1005ca4d2e07", "c5fa1005ea4d5f03")]
# crouching (stealth) leaves exposure alone: the post-FX modifier pass applies the timecycle modifier SPOTMETER_stealth
# (joaat 0x4d8b4f4a, the same family as No vignette's SPOTMETER_aiming / _fast) while bit 7 of the flags byte at
# 0xb7d177c is set (crouched: 0x12 -> 0x92); that test's jns becomes a jmp past it. The modifier sets fixed exposure
# values whatever the time of day (timecycle entries 754-793: 50, 2, -14, -12, ... against the time of day's), so
# crouching went darker by day and brighter at night. With the patch the entries stayed put through four crouches
# (console 2026-12-04, read live). nayr.
stealth_expo_off = [(0x00e72361, "0f89aa000000", "e9ab00000090")]
# prone: the game's built-in prone stance on a double tap of Circle while standing still - a check in the padding,
# called from the stance code. nayr.
prone = [(0x0936be60, "00" * 167, "50515256b30131f6488d15c1770f05b9040000000b72304881c2c0050000ffc975f283e6200fb60568c1850540883561c1850585f6743985c075358b056fd7820589c12b0d47c18505890541c1850581f9900100007719b3008d88bc020000890d23c185052d10270000890520c1850584db74228b050ec185052b0530d782057e143dbc020000770d5e5a595848c704243e45f600c35e5a595884db74054183ff02c34885e4c3"),
         (0x00f64415, "b3014183ff020f8477010000", "e8467a40080f847801000090")]
# motion blur removed completely (the setting only lowers it): its two strength computations become zero. ZiZc3.
motion_blur_full_off = [(0x03cec0ef, "e8fc180000", "c5f857c090"),
                        (0x03cec232, "e8b9170000", "c5f857c090")]
# no blink on first-person camera cuts (owner 2026-12-06: taking the phone out, "a black swipe down from top left to
# bottom right in a couple frames, then fades in with a brief blur effect"): the play function of the AnimPostFX manager
# (0x16fc140) returns at once for the effect 0xb3bb5c45, which every phone raise plays (read live, 4 of 4) from one of
# seven places. Its first 6 bytes jump to 20 bytes in the text padding (0x9369f00) that compare the hash, return, or
# run them and jump back. Evidence, risk and dead ends: docs/game-patches.md. nayr.
blink_off = [(0x016fc140, "554889e54157", "e9bbddc60790"),
             (0x09369f00, "00" * 20, "81ff455cbbb3740b554889e54157e9332239f8c3")]
# volumetric fog, clouds and light shafts at their lowest raymarch and lighting quality. nayr, from HSgod's
# low_volumetric (ps5-fpsunlocker-gta6, GPL-3.0): sites and bytes as published.
volumetrics_low = [(0x043741b9, "8b83a80d0000", "31c090909090"),
                   (0x043741c5, "8b83a40d0000", "31c090909090")]
# ray-traced dynamic and LOD-light shadows off. nayr, from HSgod's low_shadows level 3 without its smaller sun map
# (GPL-3.0). Its third line, the fast soft-shadow filter (level 2's: the settings apply's read of +0xd70 -> 0, filter
# 2 instead of 11 / 12), is soft_fast since 2026-12-08: the loader puts it in with rtshadows-off, and leaves it out
# when the VR Shadows row's PRO writes the Pro filter (soft_pro) - the same site would skip one of them.
rt_shadows_off = [(0x045bc678, "8a884d050000", "b10090909090"),
                  (0x0332e07d, "8a8b3c010000", "b10090909090")]
soft_fast = [(0x04374350, "8b8068050000", "31c090909090")]
# the ray-tracing geometry tree at its lowest quality. nayr, from HSgod's low_bvh (GPL-3.0).
bvh_low = [(0x0437444f, "8b83bc0c0000", "31c090909090")]
# directional shadow maps 1280 (tier 1, instead of 2048 / 4096). HSgod's low_shadows=1 (GPL-3.0) picked the tier; set
# through sun_map's settings hook since 2026-12-08 (its line at 0x4374417 changed only the filter's texel size).
shadows_1280 = sun_map(1)
# reflection map 128 instead of 256. HSgod's low_reflections (GPL-3.0).
reflections_half = [(0x04373f11, "83bb880c000000", "39c09090909090")]
variants = [
  ("60 FPS", "Criminal's original. Requires 120 HZ screen and 120 HZ forced on in settings menu of PS Patch System.", "Criminal", fps),
  ("Full refresh (60 Hz: 60 cap, 120 Hz: uncapped)", "Untested. Flip rate 0 instead of 1: caps at the screen refresh. 60 Hz screen = 60 without forcing 120 Hz; 120 HZ forced = no cap below 120, use with VRR (Apply to Unsupported Games). Enable only one the game patch.", "Criminal + flip-rate edit", fps + flip(0)),
  ("PSSR off (frame generation on backports that keep PSSR)", "Makes the game use its non-PSSR upscaler, as the 13.00 backport does: the frame generation reads its motion vectors there. Needed on 11.60 backports that leave the PSSR check alone. Can be combined with one FPS patch.", "ps5-mvfg", pssr_off),
  ("GPU memory -1 GiB (base PS5 frame generation)", "Base PS5: makes the game's single 6236 MiB GPU memory block 1 GiB smaller, so the frame generation's display buffers and memory fit (a base PS5 has ~76 MiB spare, and the game stops at startup without this). Tested on a base PS5, 11.40: plays normally, frame generation runs at stock resolution. Not needed on a PS5 Pro.", "ps5-mvfg", arena_minus_1g),
  ("Built-in FPS counter", "The game's own FPS / CPU / GPU counter at the bottom of the screen, with its FPS and CPU fields fixed. Uses 36 bytes at 0x09369480 in the code's free tail: check other patches you combine it with do not use that range.", "ps5-mvfg", fps_counter),
  ("Motion blur off (cleaner generated frames)", "Turns the game's motion blur off at both places it is read: the blur smears what frame generation interpolates (fewer smeared edges around the player and cars). Sites from leomars32012-cyber's FPS unlocker, as used by LPZ Framegen (Lilpez). Can be combined with the other patches.", "leomars32012-cyber / LPZ Framegen", motion_blur_off),
  ("Locked 40 FPS (120 Hz)", "Untested. Flip rate 2 with 120 HZ forced: every 3rd vblank = even 40 fps. Enable only one the game patch.", "Criminal + flip-rate edit", fps + flip(2)),
  ("Skip intro logos", "Skips the logo movie at startup.", "ZiZc3", skip_intro),
  ("Close game fix", "Fixes the hang and the CE-108255-1 error when you close the game from the PS menu after loading a save.", "Eizovoid", close_fix),
  ("PSSR off, Pro mode kept (frame generation)", "PS5 Pro: the non-PSSR upscaler frame generation reads, with everything else the Pro gets (its quality settings, memory) left on - use instead of PSSR off. Experimental.", "ps5-mvfg", pro_mode),
  ("Draw distance 75%", "LOD scale 0.75: less CPU and GPU time, things further away switch to simpler models sooner. Enable only one draw distance patch.", "HSgod", lod(0.75)),
  ("Draw distance 50%", "LOD scale 0.50: less CPU and GPU time, visible pop-in. Enable only one draw distance patch.", "HSgod", lod(0.50)),
  ("Ray-traced sun shadows (PS5 Pro look)", "PS5 Pro: ray-traced shadows from the sun (the Pro preset's, one tier lower) on the base preset - sharper, accurate shadows. Costs GPU time in busy places. Experimental.", "ps5-vi-vr", rt_sun),
  ("VR Pro: ray-traced sun shadows, Pro tier", "PS5 Pro, the VR graphics page's RT sun shadows PRO on the PS5 preset: the sun's ray-traced shadows at the Pro preset's tier 2, with its smaller sun shadow map (1536, set in the settings block: code at 0x093694e0). ~10 ms of GPU time a frame in busy places. Applied by the payload at a VR launch.", "ps5-vi-vr", rt_sun_pro),
  ("VR Pro: no ray-traced sun shadows", "PS5 Pro, the VR graphics page's RT sun shadows OFF under the Pro graphics tier: no ray-traced sun shadows, the base preset's sun shadow map (2048, set in the settings block: code at 0x093694e0). Applied by the payload at a VR launch.", "ps5-vi-vr", rt_sun_none),
  ("VR Pro: BVH quality 3", "PS5 Pro, the VR graphics page's RT detail PRO on the PS5 preset: the ray-tracing geometry at the Pro preset's quality 3. Applied by the payload at a VR launch.", "ps5-vi-vr", bvh(3)),
  ("VR Pro: BVH quality 2", "PS5 Pro, the VR graphics page's RT detail BASE under the Pro graphics tier: the ray-tracing geometry at the base preset's quality 2. Applied by the payload at a VR launch.", "ps5-vi-vr", bvh(2)),
  ("VR Pro: GI High", "PS5 Pro, the VR graphics page's GI PRO on the PS5 preset: global illumination at the Pro's High (the PS5 preset's is Medium), set in the settings block (code at 0x093694c0). Applied by the payload at a VR launch.", "ps5-vi-vr, esp1esp1 (settings hook: VI-Patch #42)", gi_pro),
  ("VR Pro: GI Medium", "PS5 Pro, the VR graphics page's GI BASE under the Pro graphics tier: global illumination at the PS5 preset's Medium, set in the settings block (code at 0x093694c0). Applied by the payload at a VR launch.", "ps5-vi-vr, esp1esp1 (settings hook: VI-Patch #42)", gi_base),
  ("VR Pro: shadow alpha High", "PS5 Pro, the VR graphics page's Shadow alpha PRO on the PS5 preset: shadows of alpha-tested surfaces (foliage, fences) at the Pro's High (the PS5 preset's is Medium), set in the settings block (code at 0x09369500). Applied by the payload at a VR launch.", "ps5-vi-vr, esp1esp1 (settings hook: VI-Patch #42)", alpha_pro),
  ("VR Pro: shadow alpha Medium", "PS5 Pro, the VR graphics page's Shadow alpha BASE under the Pro graphics tier: shadows of alpha-tested surfaces at the PS5 preset's Medium, set in the settings block (code at 0x09369500). Applied by the payload at a VR launch.", "ps5-vi-vr, esp1esp1 (settings hook: VI-Patch #42)", alpha_base),
  ("VR Pro: sun shadow map 4096", "PS5 Pro, the VR graphics page's Shadows PRO on the PS5 preset (without RT sun shadows PRO): the sun shadow map at 4096 (the PS5 preset's is 2048), set in the settings block (code at 0x093694e0). Applied by the payload at a VR launch. ps5-mvfg #228.", "ps5-vi-vr, esp1esp1 (settings hook: VI-Patch #42)", sun_map_4096),
  ("VR Pro: soft shadow filter 12", "PS5 Pro, the VR graphics page's Shadows PRO on the PS5 preset: the softest shadow filter (12; the PS5 preset's 11, No RT shadows' 2), set in the settings block (code at 0x09369520). Applied by the payload at a VR launch. ps5-mvfg #228.", "ps5-vi-vr, esp1esp1 (settings hook: VI-Patch #42)", soft_pro),
  ("First person (R3 + D-pad right)", "Press R3 + D-pad Right to switch between first and third person on foot. On by itself with VR.", "ZiZc3", first_person),
  ("First person FOV (VR 70)", "First person 70 degrees tall on foot (54 as shipped), at least 74.3 in a vehicle, no aim zoom (the VR menu's Aim zoom brings it back); with VR, aiming down the sights at the VR menu's Aim field of view and scopes (under 15 degrees) left as the game has them: the headset shows the game at true size. On by itself with VR.", "nayr (VI-Patch)", fov_vr70),
  ("Render 1368p", "Renders at 2432x1368 instead of 1440p: between 1296p and 1440p. Enable only one render resolution patch.", "nayr (ZiZc3 / HSgod's 1080p patch)", render(1368.0 / 2160.0)),
  ("Render 1344p", "Renders at 2389x1344 instead of 1440p: between 1296p and 1440p. Enable only one render resolution patch.", "nayr (ZiZc3 / HSgod's 1080p patch)", render(1344.0 / 2160.0)),
  ("Render 1296p", "Renders at 2304x1296 instead of 1440p: GPU headroom (VR: heavy scenes). Enable only one render resolution patch.", "nayr (ZiZc3 / HSgod's 1080p patch)", render(0.6)),
  ("Render 1116p", "Renders at 1984x1116 instead of 1440p: the base PS5's VR default. At exactly 1080p the game puts its HUD target on the motion vectors' memory while the HUD is up, which breaks up frame generation's generated frames; 1116p does not (upstream, base PS5). Enable only one render resolution patch.", "nayr (upstream b873742's 1116p)", render(1116.0 / 2160.0)),
  ("Render 1080p", "Renders at 1920x1080 instead of 1440p. Enable only one render resolution patch.", "ZiZc3, HSgod", render(0.5)),
  ("Render 720p", "Renders at 1280x720 instead of 1440p (softer picture). Enable only one render resolution patch.", "ZiZc3, HSgod", render(1.0 / 3.0)),
  ("No vignette", "Removes the dark corners when driving fast or aiming. On by itself at a VR launch.", "ZiZc3", vignette_off),
  ("No dark edges", "Removes the dark shading at the top, bottom and sides of the screen (not the vignette: use both). On by itself at a VR launch.", "OverkillLabs3", dark_edges_off),
  ("No depth of field", "Turns off the depth of field blur, so the background stays sharp. On by itself at a VR launch.", "ZiZc3", dof_off),
  ("Fast exposure adaptation", "Eyes adjust to bright and dark scenes in about 0.2 s instead of about 1.5 s. On by itself at a VR launch.", "nayr", exposure_fast),
  ("No stealth exposure", "Crouching no longer changes the exposure (the stealth look: darker by day, brighter at night). On by itself at a VR launch.", "nayr", stealth_expo_off),
  ("Prone (double-tap Circle)", "Stand still and double-tap Circle to lie down (from standing or crouched); double-tap again to get up. On by itself at a VR launch.", "nayr", prone),
  ("No motion blur (full)", "Removes motion blur completely (the setting and Motion blur off only lower it). On by itself at a VR launch.", "ZiZc3", motion_blur_full_off),
  ("No camera-cut blink", "Taking the phone out (and other first-person camera cuts) no longer plays GTA's black wipe and blur transition: the game's 400 ms post effect for them is never started. On by itself at a VR launch.", "nayr", blink_off),
  ("Low volumetrics", "Volumetric fog, clouds and light shafts at their lowest quality: GPU headroom. On by itself at a VR launch.", "nayr (HSgod's low_volumetric)", volumetrics_low),
  ("No RT shadows", "No ray-traced shadows from cars, people and lamps: GPU headroom. Comes with the fast soft-shadow filter (below). On by itself at a VR launch.", "nayr (HSgod's low_shadows)", rt_shadows_off),
  ("Fast soft-shadow filter", "The cheapest shadow filter (2 instead of 11 / 12): harder shadow edges, GPU headroom. Goes in with No RT shadows, except under the VR Shadows row's PRO.", "nayr (HSgod's low_shadows)", soft_fast),
  ("Low BVH", "The ray-tracing geometry at its lowest quality: less ray-tracing work. On by itself at a VR launch.", "nayr (HSgod's low_bvh)", bvh_low),
  ("Shadow maps 1280", "Sun shadow maps 1280 instead of 2048 / 4096, set in the settings block (code at 0x093694e0): GPU headroom. On by itself at a VR launch.", "HSgod, esp1esp1 (settings hook: VI-Patch #42)", shadows_1280),
  ("Reflections half size", "Reflection map 128 instead of 256: GPU headroom. On by itself at a VR launch.", "HSgod", reflections_half),
  ("PSSR 35 % (PSSR kept)", "PS5 Pro with PSSR kept: PSSR renders 1344x756 and upscales to 4K. Applied by the VR resolution PSSR 35 % (with PSSR kept for that launch). Enable only one PSSR scale.", "NBT, Criminal, HSgod, ZiZc3, EizoVoid, leomars32012-cyber", pssr_35),
  ("PSSR 40 % (PSSR kept)", "PS5 Pro with PSSR kept: PSSR renders 1536x864 and upscales to 4K. Applied by the VR resolution PSSR 40 %. Enable only one PSSR scale.", "nayr (upstream #164's PSSR 35 %)", pssr_scale(0.40)),
  ("PSSR 45 % (PSSR kept)", "PS5 Pro with PSSR kept: PSSR renders 1728x972 and upscales to 4K. Applied by the VR resolution PSSR 45 %. Enable only one PSSR scale.", "nayr (upstream #164's PSSR 35 %)", pssr_scale(0.45)),
  ("PSSR 52 % (PSSR kept)", "PS5 Pro with PSSR kept: PSSR renders 1984x1116 (31/60 of 4K) and upscales to 4K. Applied by the VR resolution PSSR 52 %. Not exactly 1080p, as the base PS5's 1116p. Enable only one PSSR scale.", "nayr (upstream #164's PSSR 35 %)", pssr_scale(0.51666671)),
  ("PSSR 60 % (PSSR kept)", "PS5 Pro with PSSR kept: PSSR renders 2304x1296 and upscales to 4K. Applied by the VR resolution PSSR 60 % (the EXTREME preset). The most GPU time of the scales: busy places stutter. Enable only one PSSR scale.", "nayr (upstream #164's PSSR 35 %)", pssr_scale(0.6)),
  ("PSSR jitter 128 phases", "PS5 Pro with PSSR kept: the upscaler's sub-pixel jitter repeats after 128 frames instead of 32, as the larger upscale a kept scale needs. Fewer flickering dots where bright sky shows through foliage. No GPU cost. Applied by the payload wherever PSSR is live, any scale.", "bsk193 (upstream 0d8af16)", pssr_jitter),
  ("PSSR texture bias off", "PS5 Pro with PSSR kept at a low scale: the texture LOD bias loses its extra -1 (-1.51 instead of -2.51 at 35 %), about what the game uses at its own PSSR size. Less sparkle on alpha-tested foliage; distant textures slightly softer. Applied by the payload at PSSR 35 / 40 %.", "bsk193 (upstream 0d8af16)", pssr_lodbias),
  ("PS5 preset with PSSR", "PS5 Pro with PSSR kept: the base PS5's graphics preset (not the Pro's ray-traced tiers), PSSR stays. Applied with the VR resolutions PSSR 35 / 40 / 45 / 52 / 60 % without the Pro graphics tier.", "Criminal, Raul (VI-Patch)", ps5_preset),
  ("Heat haze switch (VR menu)", "The VR menu's Heat haze row (VR patches page), live: AUTO turns the game's heat-wave distortion off from the first live PSSR switch until the next launch (a switch can leave it drawn over everything far away); OFF and ON at once. On its own it changes nothing. Applied by itself at a VR launch.", "nayr", heat_haze_live()),
  ("Script tick (Fly like Superman)", "Lets the mod run its per-frame code on the game's script threads (through the PLAYER_PED_ID native), which the in-game menu's Fly like Superman needs. On its own it changes nothing. Applied by itself at every launch.", "nayr", script_tick()),
]
ok = True
for name, note, author, lines in variants:
    for addr, o, n in lines:
        got = orig(addr, len(o) // 2).hex()
        # a backport's eboot (the only plain ELF most people have) already carries the PSSR stub: for that one patch,
        # the site holding the new bytes counts as a match
        if lines is pssr_off and got == n:
            print(f"note: {name} {addr:#x} already holds {n} (a backport eboot)"); continue
        if got != o or len(o) != len(n): ok = False; print(f"MISMATCH {name} {addr:#x}: eboot {got} expected {o} new {n}")
print("all original bytes match this eboot" if ok else "NOT WRITING")
if not ok: sys.exit(1)
x = ['<?xml version="1.0" encoding="utf-8"?>', '<Patch>', '  <TitleID>', '    <ID>PPSA01547</ID>', '    <ID>PPSA29660</ID>', '    <ID>PPSA38500</ID>', '  </TitleID>']
for name, note, author, lines in variants:
    x.append(f'  <Metadata Title="the game" Name="{name}" Note="{note}" Author="{author}" PatchVer="1.0" AppVer="01.002.001" AppElf="eboot.bin">')
    x.append('    <PatchList>')
    for addr, o, n in lines: x.append(f'      <Line Type="bytes" Address="{addr:#010x}" Value="{n}" />')
    x += ['    </PatchList>', '  </Metadata>']
x.append('</Patch>')
open(OUT, 'w', encoding='utf-8', newline='\n').write('\n'.join(x) + '\n')
print("wrote", OUT)

# optional 3rd argument: the same patches as a C table for the one payload, which applies the ones switched on
# (/data/vivr/ps5-fg-patch-<id>, the in-game menu's "Game patches" page) at launch - no PS Patch System needed
if len(sys.argv) > 3:
    ids = {"60 FPS": "fps-unlock", "Full refresh": "fps-full", "PSSR off (": "pssr-off", "GPU memory": "gpumem",
           "Built-in FPS": "fpscounter", "Motion blur off": "noblur", "Locked 40": "fps-40",
           "Skip intro": "skipintro", "Close game fix": "closefix", "PSSR off, Pro": "pro-mode",
           "Draw distance 75": "lod-75", "Draw distance 50": "lod-50", "Ray-traced sun": "rt-sun",
           "VR Pro: ray": "rt-sun-pro", "VR Pro: no ray": "rt-sun-off", "VR Pro: BVH quality 3": "bvh-pro",
           "VR Pro: BVH quality 2": "bvh-base", "VR Pro: GI High": "gi-pro", "VR Pro: GI Medium": "gi-base",
           "VR Pro: shadow alpha High": "alpha-pro", "VR Pro: shadow alpha Medium": "alpha-base",
           "VR Pro: sun shadow map 4096": "sunmap-4096", "VR Pro: soft shadow filter 12": "soft-pro",
           "First person (": "fp-toggle", "First person FOV": "fp-fov-vr",
           "Render 1368": "res-1368", "Render 1344": "res-1344",
           "Render 1296": "res-1296", "Render 1116": "res-1116", "Render 1080": "res-1080", "Render 720": "res-720",
           "No vignette": "vignette-off", "No dark edges": "darkedges-off", "No depth of field": "dof-off",
           "Fast exposure": "exposure-fast", "No stealth exposure": "stealth-expo-off", "Prone": "prone", "No motion blur (full)": "noblur-full",
           "No camera-cut blink": "blink-off",
           "Low volumetrics": "vol-low", "No RT shadows": "rtshadows-off", "Fast soft-shadow filter": "soft-fast", "Low BVH": "bvh-low",
           "Shadow maps 1280": "shadows-1280", "Reflections half": "reflections-half",
           "PSSR 35 %": "pssr-35", "PSSR 40 %": "pssr-40", "PSSR 45 %": "pssr-45", "PSSR 52 %": "pssr-52", "PSSR 60 %": "pssr-60",
           "PSSR jitter 128": "pssr-jitter", "PSSR texture bias": "pssr-lodbias",
           "PS5 preset with PSSR": "ps5-preset", "Heat haze switch": "haze-live", "Script tick": "script-tick"}
    def pid_of(name):
        return next(v for k, v in ids.items() if name.startswith(k))
    def carr(h):
        return ", ".join(f"0x{h[i:i + 2]}" for i in range(0, len(h), 2))
    h = ["/* generated by patches/make_xml.py - do not edit. The game patches of patches/PPSA38500.xml (app 01.002.001),",
         " * each site with the original bytes it must hold before it is written: the one payload applies the ones",
         " * switched on (/data/vivr/ps5-fg-patch-<id>) at launch, with the game stopped (native/one/patches.inc). */",
         "#pragma once", "#include <stdint.h>",
         "struct gp_line { uint32_t addr; uint32_t len; const uint8_t *orig, *patch; }; /* addr: eboot base 0x400000 */",
         "struct gp_patch { const char *id, *name; uint32_t nlines; const struct gp_line *lines; };"]
    for pi, (name, note, author, lines) in enumerate(variants):
        for li, (addr, o, n) in enumerate(lines):
            h.append(f"static const uint8_t gp_o{pi}_{li}[] = {{{carr(o)}}};")
            h.append(f"static const uint8_t gp_n{pi}_{li}[] = {{{carr(n)}}};")
        h.append(f"static const struct gp_line gp_l{pi}[] = {{")
        for li, (addr, o, n) in enumerate(lines):
            h.append(f"    {{{addr:#010x}, {len(o) // 2}, gp_o{pi}_{li}, gp_n{pi}_{li}}},")
        h.append("};")
    h.append("static const struct gp_patch GP_PATCHES[] = {")
    for pi, (name, note, author, lines) in enumerate(variants):
        h.append(f'    {{"{pid_of(name)}", "{name}", {len(lines)}, gp_l{pi}}},')
    h += ["};", f"#define GP_COUNT {len(variants)}"]
    open(sys.argv[3], 'w', encoding='utf-8', newline='\n').write('\n'.join(h) + '\n')
    print("wrote", sys.argv[3])
