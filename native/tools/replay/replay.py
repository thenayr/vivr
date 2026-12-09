"""VR stereo replay: capture a few real frames on the console with everything VIVR's eye pass read (vrcap.inc), then run
that pass (native/m3b3/vrstereo.comp) on the PC - lavapipe in Docker - as often as needed, with any edit to it, and look
at the eye pair and its holes. README.md next to this file has the whole workflow.

  python3 -I native/tools/replay/replay.py capture <name>   arm /data/vivr/ps5-fg-vr-capture, wait, fetch, prepare
  python3 -I native/tools/replay/replay.py build            docker image (once) + shaders + host from the live sources
  python3 -I native/tools/replay/replay.py run <name> [--block k] [--comp f] [--flags hex] [--not hex] [--set f=v] ...
  python3 -I native/tools/replay/replay.py check <name>     the last block replayed as on the console, against the
                                                            console's own eye texture
  python3 -I native/tools/replay/replay.py list             captured and synthetic sets

Sets live in native/m3b3/runs/vr-<name>/ (gitignored). The console is reached over its FTP server (PS5_FTP_PORT or
"ftp_port" in native/tools/local.json, default 2120); its address is PS5_HOST or "host" there.
REPLAY_NATIVE=1 runs on this PC without Docker (glslangValidator, spirv-val, g++, the Vulkan headers and loader, and
lavapipe named by VK_DRIVER_FILES).
"""
import argparse
import fcntl
import ftplib
import hashlib
import io
import os
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import localcfg  # noqa: E402

import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RUNS = os.path.join(REPO, "native", "m3b3", "runs")
VIVR = "/data/vivr"
SWITCH = f"{VIVR}/ps5-fg-vr-capture"  # vrcap.inc VRCAP_FLAG
VR_LOG = f"{VIVR}/ps5-vr.txt"
W4, H4 = 3840, 2160
HDR_WORDS = 64  # vrcap.comp
IMAGE = "vivr-replay"
BUILD = "native/tools/replay/build"
NATIVE = os.environ.get("REPLAY_NATIVE") == "1"

# vr.inc vr_stereo_push, word by word (vrstereo.comp's push constants)
VR_FIELDS = (["seq", "slot", "rw", "rh", "sx", "sy", "near_z", "k", "cap", "flags", "phase", "tw"] +
             [f"fov{i}" for i in range(6)] + [f"rot{i}" for i in range(9)] + ["sharp", "white", "stab", "tg", "eye_geom"])
VR_FLOATS = {"sx", "sy", "near_z", "k", "cap", "tw", "sharp", "white", "tg"} | {f"fov{i}" for i in range(6)} | \
    {f"rot{i}" for i in range(9)}
# mvfg.inc fg_push_c (mvfg_classic.comp's)
PREP_FIELDS = (["seq", "ntimes", "t0", "t1", "t", "half_", "hud_mask", "stale", "rw", "rh", "dw", "dh", "sx", "sy",
                "near_z", "stab"] + [f"q_ab{i}" for i in range(4)] + [f"q_prev{i}" for i in range(4)] + ["tan0", "tan1"])
PREP_FLOATS = {"t0", "t1", "t", "sx", "sy", "near_z", "tan0", "tan1"} | {f"q_ab{i}" for i in range(4)} | \
    {f"q_prev{i}" for i in range(4)}


def f2w(x):
    return struct.unpack("<I", struct.pack("<f", float(x)))[0]


def w2f(w):
    return struct.unpack("<f", struct.pack("<I", int(w)))[0]


def decode(words, fields, floats):
    return {k: (w2f(w) if k in floats else int(w)) for k, w in zip(fields, words)}


def encode(d, fields, floats):
    return [f2w(d[k]) if k in floats else int(d[k]) & 0xffffffff for k in fields]


def geometry(vr):
    """the eye geometry packed in eye_geom: eye width, height, guard band, texture width"""
    g = vr["eye_geom"]
    ew, eh, gw = (g & 0x3ff) * 32, ((g >> 10) & 0x3ff) * 8, ((g >> 20) & 0x7f) * 32
    return ew, eh, gw, 2 * ew + 3 * gw


# ---------------------------------------------------------------- console (FTP)
class Console:
    """the console's FTP server: read, size, put, delete"""

    def __init__(self):
        self.host = localcfg.require_host(None)
        self.port = int(localcfg.value("ftp_port") or 2120)

    def _ftp(self):
        f = ftplib.FTP()
        f.connect(self.host, self.port, timeout=30)
        f.login()
        f.voidcmd("TYPE I")
        return f

    def size(self, path):
        with self._ftp() as f:
            try:
                return f.size(path) or 0
            except ftplib.error_perm:
                return 0

    def read(self, path, offset=0):
        buf = io.BytesIO()
        with self._ftp() as f:
            try:
                f.retrbinary("RETR " + path, buf.write, rest=offset or None)
            except ftplib.error_perm:
                return ""
        return buf.getvalue().decode("utf-8", "replace")

    def download(self, src, dest):
        with self._ftp() as f, open(dest, "wb") as out:
            f.retrbinary("RETR " + src, out.write, blocksize=1 << 20)

    def put(self, path, text=""):
        with self._ftp() as f:
            f.storbinary("STOR " + path, io.BytesIO(text.encode()))

    def delete(self, path):
        with self._ftp() as f:
            try:
                f.delete(path)
            except ftplib.error_perm:
                pass


# ---------------------------------------------------------------- sets
def run_dir(name):
    return os.path.join(RUNS, "vr-" + name)


def parse_index(text):
    """ps5-vrcap-index.txt (vrcap.inc vrcap_save) -> (geometry line, blocks)"""
    lines = [ln for ln in text.splitlines() if ln.strip()]
    if not lines or not lines[0].startswith("vrcap "):
        sys.exit("not a VR capture index (vrcap.inc)")
    head = lines[0].split()
    geo = dict(zip(head[2::2], map(int, head[3::2])))
    blocks = []
    for ln in lines[1:]:
        meta, ph, vr, prep = [p.split() for p in ln.split("|")]
        b = dict(zip(meta[1::2], meta[2::2]))
        b["i"] = int(meta[0])
        for k in ("seq", "ring", "rw", "rh", "classic", "eye"):
            b[k] = int(b[k])
        b["tex"] = tuple(map(int, b["tex"].split("x")))
        b["fovea"], b["hud"] = int(b["fovea"], 16), int(b["hud"], 16)
        b["phase0"], b["phase1"] = int(ph[1], 16), int(ph[3], 16)
        b["vr"] = decode([int(x, 16) for x in vr[1:]], VR_FIELDS, VR_FLOATS)
        b["prep"] = decode([int(x, 16) for x in prep[1:]], PREP_FIELDS, PREP_FLOATS)
        blocks.append(b)
    return geo, blocks


def eye_rgb(words, ten_bit):
    """eye texture words -> 8-bit RGB: 2:10:10:10 (vrstereo.comp flags bit 2) or RGBA8"""
    if ten_bit:
        return np.stack([(((words >> s) & 1023) * (255.0 / 1023.0) + 0.5).astype(np.uint8) for s in (0, 10, 20)], -1)
    return np.stack([((words >> s) & 255).astype(np.uint8) for s in (0, 8, 16)], -1)


def split_eyes(tex, vr):
    """an eye texture (eye_h x tex_w) -> left, right (the guard bands left out)"""
    ew, eh, gw, tw = geometry(vr)
    t = tex.reshape(eh, tw, *tex.shape[1:]) if tex.ndim == 1 else tex
    return t[:, gw:gw + ew], t[:, 2 * gw + ew:2 * gw + 2 * ew]


_PQ = (2610 / 16384, 2523 / 4096 * 128, 3424 / 4096, 2413 / 4096 * 32, 2392 / 4096 * 32)
_M2020 = np.array([[1.6605, -0.5876, -0.0728], [-0.1246, 1.1329, -0.0083], [-0.0182, -0.1006, 1.1187]], np.float32)


def frame_rgb(words, hdr):
    """4K frame words -> 8-bit sRGB for viewing (upstream's replay.py to_rgb: 10-bit PQ BT.2020 tone-mapped)"""
    if not hdr:
        return np.stack([((words >> s) & 255).astype(np.uint8) for s in (0, 8, 16)], -1)
    m1, m2, c1, c2, c3 = _PQ
    e = np.stack([((words >> s) & 1023).astype(np.float32) / 1023.0 for s in (0, 10, 20)], -1)
    p = np.power(e, 1 / m2)
    lin = np.clip((10000.0 * np.power(np.maximum(p - c1, 0) / (c2 - c3 * p), 1 / m1)) @ _M2020.T, 0, None) / 203.0
    lin = lin / (1.0 + lin / 4.0) * 1.25
    s = np.where(lin <= 0.0031308, 12.92 * lin, 1.055 * np.power(np.clip(lin, 0, 1), 1 / 2.4) - 0.055)
    return (np.clip(s, 0, 1) * 255 + 0.5).astype(np.uint8)


def block_dirs(d):
    """a prepared set's blocks: in/<k>/ folders, in order"""
    base = os.path.join(d, "in")
    if not os.path.isdir(base):
        return []
    return [os.path.join(base, k) for k in sorted(os.listdir(base), key=int) if k.isdigit()]


def read_push(bd):
    """a block's console.txt (prepare / synth.py) -> its settings"""
    t = {}
    for ln in open(os.path.join(bd, "console.txt")).read().splitlines():
        k, *v = ln.split()
        t[k] = v
    b = {"rw": int(t["rw"][0]), "rh": int(t["rh"][0]), "src": tuple(map(int, t["src"])), "fovea": int(t["fovea"][0], 16),
         "hud": int(t["hud"][0], 16), "phase0": int(t["phase0"][0], 16), "phase1": int(t["phase1"][0], 16),
         "vr": decode([int(x, 16) for x in t["vr"]], VR_FIELDS, VR_FLOATS),
         "prep": decode([int(x, 16) for x in t["prep"]], PREP_FIELDS, PREP_FLOATS),
         "hdr": int(t["hdr"][0]), "seq": int(t["seq"][0])}
    return b


def write_push(path, b, prep, hist=None):
    """the host's push.txt for one replay of a block; hist (with phase1 bit 2): the last block's history prefix
    relative to the repository, or "-" (none)"""
    with open(path, "w") as f:
        f.write(f"rw {b['rw']} rh {b['rh']}\nsrc {b['src'][0]} {b['src'][1]}\n")
        f.write("vr " + " ".join(f"{w:08x}" for w in encode(b["vr"], VR_FIELDS, VR_FLOATS)) + "\n")
        f.write(f"phase0 {b['phase0']:08x}\nphase1 {b['phase1']:08x}\nfovea {b['fovea']:08x}\nhud {b['hud']:08x}\n")
        f.write("prep " + ("1 " + " ".join(f"{w:08x}" for w in encode(b["prep"], PREP_FIELDS, PREP_FLOATS)) if prep
                           else "0") + "\n")
        if hist:
            f.write(f"hist {hist}\n")


def write_console_txt(bd, b, hdr):
    with open(os.path.join(bd, "console.txt"), "w") as f:
        f.write(f"seq {b['seq']}\nrw {b['rw']}\nrh {b['rh']}\nsrc {b['tex'][0]} {b['tex'][1]}\nhdr {hdr}\n")
        f.write(f"fovea {b['fovea']:08x}\nhud {b['hud']:08x}\nphase0 {b['phase0']:08x}\nphase1 {b['phase1']:08x}\n")
        f.write("vr " + " ".join(f"{w:08x}" for w in encode(b["vr"], VR_FIELDS, VR_FLOATS)) + "\n")
        f.write("prep " + " ".join(f"{w:08x}" for w in encode(b["prep"], PREP_FIELDS, PREP_FLOATS)) + "\n")


def prepare(d):
    """the fetched ps5-vrcap-* files -> in/<k>/ (frame.words, dil.bin, stabz.bin, snap.bin, console.txt), frame-<k>.png,
    and the console's eye pair of the last block (console-eye.words, console-L.png, console-R.png)"""
    geo, blocks = parse_index(open(os.path.join(d, "ps5-vrcap-index.txt")).read())
    for b in blocks:
        rw, rh, rn = b["rw"], b["rh"], b["rw"] * b["rh"]
        w = np.fromfile(os.path.join(d, f"ps5-vrcap-{b['i']}.bin"), np.uint32)
        if w.size != HDR_WORDS + W4 * H4 + rn * 5:
            sys.exit(f"block {b['i']}: {w.size} words, expected {HDR_WORDS + W4 * H4 + rn * 5} (render {rw}x{rh})")
        if w[0] != (b["seq"] & 0xffffffff):
            sys.exit(f"block {b['i']}: its dispatch did not run (header seq {w[0]}, block {b['seq']})")
        bd = os.path.join(d, "in", str(b["i"]))
        os.makedirs(bd, exist_ok=True)
        o = HDR_WORDS
        frame = w[o:o + W4 * H4]
        o += W4 * H4
        frame.tofile(os.path.join(bd, "frame.words"))
        w[o:o + 2 * rn].tofile(os.path.join(bd, "dil.bin"))
        w[o + 2 * rn:o + 3 * rn].tofile(os.path.join(bd, "stabz.bin"))
        w[o + 3 * rn:o + 5 * rn].tofile(os.path.join(bd, "snap.bin"))
        hdr = b["vr"]["flags"] & 1
        write_console_txt(bd, b, hdr)
        Image.fromarray(frame_rgb(frame.reshape(H4, W4), hdr)).save(os.path.join(d, f"frame-{b['i']}.png"))
    last = blocks[-1]
    ew, eh, gw, tw = geometry(last["vr"])
    eye = np.fromfile(os.path.join(d, "ps5-vrcap-eye.bin"), np.uint32)
    if eye.size == eh * tw:
        eye.tofile(os.path.join(d, "console-eye.words"))
        rgb = eye_rgb(eye.reshape(eh, tw), last["vr"]["flags"] & 4)
        for side, img in zip("LR", split_eyes(rgb, last["vr"])):
            Image.fromarray(img).save(os.path.join(d, f"console-{side}.png"))
    b0 = blocks[0]
    print(f"prepared {d}: blocks {[b['seq'] for b in blocks]}, render {b0['rw']}x{b0['rh']}, eyes {ew}x{eh}, "
          f"hdr {b0['vr']['flags'] & 1}, frame image {b0['tex'][0]}x{b0['tex'][1]}")


def cmd_capture(a):
    d = run_dir(a.name)
    os.makedirs(d, exist_ok=True)
    con = Console()
    start = con.size(VR_LOG)
    con.put(SWITCH, a.parts or "")
    print("armed", time.strftime("%H:%M:%S"), "- waiting for 'vrcap: saved' in", VR_LOG, flush=True)
    try:
        for _ in range(a.wait):
            log = con.read(VR_LOG, start)
            if "vrcap: saved" in log:
                break
            bad = [ln for ln in log.splitlines() if "vrcap:" in ln and ("giving up" in ln or "FAILED" in ln or
                                                                         "no eye pairs" in ln)]
            if bad:
                sys.exit("capture failed: " + bad[-1])
            time.sleep(1)
        else:
            sys.exit(f"no capture in {a.wait} s (a build with vrcap.inc, the game running in VR?)")
    finally:
        con.delete(SWITCH)
    if a.parts:
        print("\n".join(ln for ln in log.splitlines() if "vrcap:" in ln))
        print(f"bisect capture ({a.parts}) done; not fetched")
        return
    print("saved; fetching", flush=True)
    index = con.read(f"{VIVR}/ps5-vrcap-index.txt")
    open(os.path.join(d, "ps5-vrcap-index.txt"), "w").write(index)
    _, blocks = parse_index(index)
    for f in [f"ps5-vrcap-{b['i']}.bin" for b in blocks] + ["ps5-vrcap-eye.bin"]:
        con.download(f"{VIVR}/{f}", os.path.join(d, f))
    prepare(d)


def docker(*cmd, env=None):
    """a command of the replay, in the vivr-replay image - or with REPLAY_NATIVE=1 on this PC, from the repository"""
    if NATIVE:
        return subprocess.run(list(cmd), cwd=REPO, env={**os.environ, "REPLAY_ROOT": REPO, **(env or {})},
                              capture_output=True, text=True)
    e = [x for k, v in (env or {}).items() for x in ("-e", f"{k}={v}")]
    return subprocess.run(["docker", "run", "--rm", "--user", f"{os.getuid()}:{os.getgid()}", "-v", f"{REPO}:/work",
                           "-w", "/work", *e, IMAGE, *cmd], capture_output=True, text=True)


def stereo_spv(comp):
    """where vrstereo.comp's SPIR-V is (relative to the repository) and the build's settings for it: the tree's, or
    with comp another one (copied under build/ so the image sees it), compiled into a folder of its own"""
    if not comp:
        return BUILD, {}
    src = open(comp, "rb").read()
    sub = f"{BUILD}/comp-{hashlib.sha256(src).hexdigest()[:8]}"
    os.makedirs(os.path.join(REPO, sub), exist_ok=True)
    open(os.path.join(REPO, sub, "vrstereo.comp"), "wb").write(src)
    return sub, {"VRSTEREO_COMP": f"{sub}/vrstereo.comp", "VRSTEREO_OUT": sub}


def build(comp=None, quiet=False):
    if not NATIVE and subprocess.run(["docker", "image", "inspect", IMAGE], capture_output=True).returncode != 0:
        subprocess.run(["docker", "build", "-t", IMAGE, HERE], check=True)
    sub, env = stereo_spv(comp)
    with open("/tmp/vivr-build.lock", "w") as lock:  # one build at a time across the worktrees (AGENTS.md "Build")
        fcntl.flock(lock, fcntl.LOCK_EX)
        r = docker("bash", "native/tools/replay/build.sh", env=env)
    if r.returncode or not quiet:
        sys.stdout.write(r.stdout + r.stderr)
    if r.returncode:
        sys.exit(r.returncode)
    return sub


def cmd_build(a):
    build(a.comp)


def settings(b, a):
    """a block's push constants for a replay: the console's, with what the replay cannot reproduce taken out (below),
    then --flags / --not / --set. Without --console: no UI layer bits (it is not captured; the replay's is
    transparent), no HUD boxes, no banner / panel (flags bits 1, 6; phase0 bit 6; phase1 bits 4, 7; stab bit 1), no
    history fill (phase1 bits 2, 3: it needs the blocks before; score.py's phase1-or 4 runs it over the set),
    the console's gap fill back to the default blur (flags bit 3 mirror, phase1 bits 8-14 fill and edges, bit 15 HDR's
    kept: a variant's bits are OR'd onto these; Gap AA / Gap rows off, eye_geom bits 27-28, --set gapaa=1/2/3 puts them
    on), the head pose fixed (rot = identity, no roll: stab bits 16-31, no aiming eye: stab
    bits 2-7) and foveation off (fovea word 0) unless --fovea."""
    b = {**b, "vr": dict(b["vr"]), "prep": dict(b["prep"])}
    vr = b["vr"]
    if not a.console:
        vr["flags"] &= ~(2 | 8 | 64)
        b["phase0"] &= ~64
        b["phase1"] &= ~(4 | 8 | 16 | 128 | 0x7f00)
        vr["eye_geom"] &= ~0x18000000
        vr["stab"] &= 0xff01  # keeps bit 0 (steadied depth) and 8-15 (HUD pull, unused without bit 1)
        for i in range(9):
            vr[f"rot{i}"] = 1.0 if i % 4 == 0 else 0.0
        b["fovea"], b["hud"] = 0, 0
    if a.fovea is not None:
        b["fovea"] = b["fovea"] if a.fovea == "console" else int(a.fovea, 16)
    vr["flags"] = (vr["flags"] | int(a.flags, 16)) & ~int(a.not_flags, 16)
    for s in a.set or []:
        k, v = s.split("=", 1)
        if k in ("phase0", "phase1", "fovea", "hud"):
            b[k] = int(v, 0)
        elif k == "gapaa":  # vrgapaa.comp: 1 Gap AA, 2 Gap rows, 3 both (eye_geom bits 27-28)
            vr["eye_geom"] = (vr["eye_geom"] & ~0x18000000) | ((int(v, 0) & 3) << 27)
        elif k in vr:
            vr[k] = float(v) if k in VR_FLOATS else int(v, 0)
        elif k.startswith("prep.") and k[5:] in b["prep"]:
            b["prep"][k[5:]] = float(v) if k[5:] in PREP_FLOATS else int(v, 0)
        else:
            sys.exit(f"--set {k}: not a push constant ({', '.join(VR_FIELDS)}, phase0, phase1, fovea, hud, prep.<field>)")
    return b


def replay_block(bd, b, out, spv, prep=False, probe=True, threads=None, hist_prev=None):
    """one replay of a block: <out>.eye (+ .holes with the probe; + .dil .stabz with prep). The stderr lines.
    hist_prev (with phase1 bit 2, the history fill): the last block's replay prefix (its .hist, .hstate), or "-"
    (none)"""
    rel = lambda p: os.path.relpath(p, REPO).replace(os.sep, "/")  # noqa: E731
    push = out + ".push.txt"
    hist = (hist_prev if hist_prev == "-" else rel(hist_prev)) if hist_prev else None
    write_push(push, b, prep, hist)
    env = {"LP_NUM_THREADS": str(threads)} if threads else {}
    r = docker(f"{BUILD}/replay_vrstereo", rel(bd), rel(push), spv, rel(out), *(["probe"] if probe else []), env=env)
    if r.returncode:
        sys.exit(f"replay_vrstereo failed:\n{r.stdout}{r.stderr}")
    return r.stderr


def load_eyes(out, vr):
    """a replay's eye texture -> (left, right) RGB, and its hole words (eye_h x 2 eye_w) or None"""
    ew, eh, gw, tw = geometry(vr)
    tex = np.fromfile(out + ".eye", np.uint32).reshape(eh, tw)
    L, R = split_eyes(eye_rgb(tex, vr["flags"] & 4), vr)
    holes = np.fromfile(out + ".holes", np.uint32).reshape(eh, 2 * ew) if os.path.exists(out + ".holes") else None
    return L, R, holes


def hole_sheet(L, R, holes):
    """both eyes side by side, the hole pixels in red over the picture dimmed"""
    img = np.concatenate([L, R], 1).astype(np.uint16)
    m = holes != 0
    img[m] = (img[m] // 3 + np.array([170, 0, 0])).clip(0, 255)
    return img.astype(np.uint8)


def cmd_run(a):
    d = run_dir(a.name)
    blocks = block_dirs(d)
    if not blocks:
        sys.exit(f"{d}: no prepared blocks (replay.py capture, or synth.py make)")
    sel = blocks if a.block == "all" else [blocks[int(a.block) if a.block else -1]]
    spv = build(a.comp, quiet=True) if not a.no_build else stereo_spv(a.comp)[0]
    tag = a.tag or "base"
    os.makedirs(os.path.join(d, "out"), exist_ok=True)
    for bd in sel:
        k = os.path.basename(bd)
        b = settings(read_push(bd), a)
        prep = a.prep or not os.path.exists(os.path.join(bd, "dil.bin"))
        out = os.path.join(d, "out", f"{tag}-{k}")
        t0 = time.time()
        sys.stdout.write(replay_block(bd, b, out, spv, prep=prep))
        L, R, holes = load_eyes(out, b["vr"])
        Image.fromarray(L).save(out + "-L.png")
        Image.fromarray(R).save(out + "-R.png")
        if holes is not None:
            sheet = hole_sheet(L, R, holes)
            Image.fromarray(sheet).resize((sheet.shape[1] // 2, sheet.shape[0] // 2), Image.LANCZOS).save(
                out + "-holes.png")
        if a.crop:
            x0, y0, w, h = map(int, a.crop.split(","))
            Image.fromarray(np.concatenate([L[y0:y0 + h, x0:x0 + w], R[y0:y0 + h, x0:x0 + w]], 1)).save(out + "-crop.png")
        if prep and os.path.exists(os.path.join(bd, "dil.bin")):
            compare_prep(bd, out, b)
        print(f"block {k}: replayed in {time.time() - t0:.0f} s -> {out}-L.png, -R.png, -holes.png", flush=True)


def compare_prep(bd, out, b):
    """--prep on a console set: PASS 1's dilated depth against the captured one (history-free: exact), its steadied
    depth too (the console's had the last block's history, the replay's none: equal only where no depth step is)"""
    n = b["rw"] * b["rh"]
    for f, what in ((".dil", "dilated depth + motion"), (".stabz", "steadied depth")):
        cap = np.fromfile(os.path.join(bd, "dil.bin" if f == ".dil" else "stabz.bin"), np.uint32)
        mine = np.fromfile(out + f, np.uint32)
        same = np.mean(cap == mine) * 100
        print(f"prep: {what}: {same:.3f} % of the words as captured ({n} texels)")


def cmd_check(a):
    """the last block (the one with the console's eye texture) replayed with the console's push constants"""
    d = run_dir(a.name)
    bd = block_dirs(d)[-1]
    con = os.path.join(d, "console-eye.words")
    if not os.path.exists(con):
        sys.exit("no console eye texture in this set")
    a.console, a.flags, a.not_flags, a.set, a.fovea = True, "0", "0", [], None
    b = settings(read_push(bd), a)
    spv = build(None, quiet=True)
    os.makedirs(os.path.join(d, "out"), exist_ok=True)
    out = os.path.join(d, "out", "check")
    sys.stdout.write(replay_block(bd, b, out, spv, probe=False))
    vr = b["vr"]
    ew, eh, gw, tw = geometry(vr)
    mine = np.fromfile(out + ".eye", np.uint32).reshape(eh, tw)
    theirs = np.fromfile(con, np.uint32).reshape(eh, tw)
    ml, mr = split_eyes(eye_rgb(mine, vr["flags"] & 4), vr)
    tl, tr = split_eyes(eye_rgb(theirs, vr["flags"] & 4), vr)
    m, t = np.concatenate([ml, mr], 1).astype(np.int16), np.concatenate([tl, tr], 1).astype(np.int16)
    diff = np.abs(m - t).max(-1)
    words = np.mean(np.concatenate(split_eyes(mine, vr), 1) == np.concatenate(split_eyes(theirs, vr), 1)) * 100
    print(f"check: {words:.2f} % of the eye words as the console's; off by more than 2 levels "
          f"{np.mean(diff > 2) * 100:.3f} %, more than 16 {np.mean(diff > 16) * 100:.3f} %, mean {diff.mean():.3f}")
    ui = [n for bit, n in ((b["phase0"] & 64, "UI over the world"), (vr["stab"] & 2, "HUD pulled in"),
                           (vr["flags"] & 64, "banner / menu panel")) if bit]
    if ui:
        print("check: on the console " + ", ".join(ui) + " - the game's UI layer, the banner and the panel are not "
              "captured, so their pixels differ")
    Image.fromarray((np.clip(diff * 8, 0, 255)).astype(np.uint8)).save(out + "-diff.png")
    print("wrote", out + "-diff.png (8 x the largest channel's difference)")


def cmd_list(a):
    if not os.path.isdir(RUNS):
        return
    for n in sorted(os.listdir(RUNS)):
        if n.startswith("vr-"):
            bl = block_dirs(os.path.join(RUNS, n))
            if bl:
                b = read_push(bl[0])
                print(f"{n[3:]}: {len(bl)} blocks, render {b['rw']}x{b['rh']}, eyes {geometry(b['vr'])[0]}x"
                      f"{geometry(b['vr'])[1]}, hdr {b['hdr']}")
            else:
                print(f"{n[3:]}: (not prepared)")


def add_settings(p):
    p.add_argument("--comp", help="this vrstereo.comp instead of the tree's (another branch's shader, same sets)")
    p.add_argument("--flags", default="0", help="hex, OR'd into the push constants' flags (8 = holes mirror the "
                   "background instead of blurring it)")
    p.add_argument("--not", dest="not_flags", default="0", help="hex, cleared from flags")
    p.add_argument("--set", action="append", help="<field>=<value>: any push constant (replay.VR_FIELDS), phase0, "
                   "phase1, fovea, hud, gapaa (1 Gap AA, 2 Gap rows, 3 both), or prep.<field>; ints take 0x..")
    p.add_argument("--fovea", help="the fovea word: 'console' (the capture's), or hex (default 0: off)")
    p.add_argument("--console", action="store_true", help="the console's push constants as they were (UI bits, head "
                   "pose, foveation); the UI layer itself stays transparent")


ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
sp = ap.add_subparsers(dest="cmd", required=True)
p = sp.add_parser("capture")
p.add_argument("name")
p.add_argument("--wait", type=int, default=90, help="seconds to wait for the console (default 90)")
p.add_argument("--parts", help="bisect: what the console copies - frame, depth, snap, eye (comma-separated), or "
               "nodispatch; logged, not fetched (vrcap.inc)")
p.set_defaults(fn=cmd_capture)
p = sp.add_parser("build")
p.add_argument("--comp")
p.set_defaults(fn=cmd_build)
p = sp.add_parser("run")
p.add_argument("name")
p.add_argument("--block", help="block index, or 'all' (default: the last)")
p.add_argument("--tag", help="output name (default base)")
p.add_argument("--crop", help="x0,y0,w,h in eye px: a full-size L | R crop")
p.add_argument("--prep", action="store_true", help="make the depth with the VR generator's PASS 1 from the snapshot "
               "(and compare it with the captured one) instead of using the captured depth")
p.add_argument("--no-build", action="store_true", help="skip recompiling")
p.add_argument("--stereo", action="store_true", help="accepted for upstream's command line: every run here is stereo")
add_settings(p)
p.set_defaults(fn=cmd_run)
p = sp.add_parser("check")
p.add_argument("name")
p.set_defaults(fn=cmd_check)
p = sp.add_parser("prepare")
p.add_argument("name")
p.set_defaults(fn=lambda a: prepare(run_dir(a.name)))
p = sp.add_parser("list")
p.set_defaults(fn=cmd_list)
if __name__ == "__main__":  # score.py and synth.py import the rest
    a = ap.parse_args()
    a.fn(a)
