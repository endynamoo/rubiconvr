# The game bridge's signature maker (docs/GAME-BRIDGE.md, "When the game updates"). A read-only scan of
# armoredcore6.exe's plain first .text (never the packer's second code section): for each address the
# bridge uses (src/bridge/Addresses.cpp), every RIP-relative load (a global) or lea (a vtable or table)
# that names it, the operand and other relocatable bytes (other RIP-relative operands, call/jmp targets,
# absolute image addresses) wildcarded, and the shortest pattern from 10 to 60 bytes that matches once.
# Prints each pattern and its place, to paste into Addresses.cpp with the new RVA.
#
# Run it from outside the game folder, with Python -I; it only reads the exe, nothing is written:
#   python -I tools\bridge_signatures.py "<Steam>\steamapps\common\ARMORED CORE VI FIRES OF RUBICON\Game\armoredcore6.exe"
# Needs numpy (BSD), pefile (MIT) and capstone (BSD) from pip; a developer tool, not shipped.
# The RVAs below are 1.9.0.0's: after a patch, find each again (the docs say how each was found), edit
# them here, and run it.
import sys

import numpy as np
import pefile
import capstone
from capstone import x86

TARGETS = {
    "CSCamera": (0x4E09E80, "load"),
    "CSCameraVtable": (0x37D4200, "lea"),
    "PerspCameraVtable": (0x38D7050, "lea"),
    "WorldChrMan": (0x4E0F598, "load"),
    "WorldChrManVtable": (0x383DAE8, "lea"),
    "PlayerInsVtable": (0x38A9858, "lea"),
    "CSMenuMan": (0x4E155E0, "load"),
    "CSRemo": (0x4E17A80, "load"),
    "CSRemoManSteps": (0x4E17FD0, "lea"),
    "hkaSkeletonVtable": (0x3DD5F00, "lea"),
    "ChrCamVtable": (0x37C7470, "lea"),
    "FollowCam2Vtable": (0x37D0320, "lea"),
    "ShootModuleVtable": (0x3826040, "lea"),
    "WeaponModuleVtable": (0x3829510, "lea"),
    "BulletManager": (0x4E09A00, "load"),
    "BulletInsVtable": (0x37C2DE8, "lea"),
    "EnergyModuleVtable": (0x3816F48, "lea"),
    "ChrDataVtable": (0x38067B8, "lea"),
    "TeamTable": (0x4CB31C0, "lea"),
    "PhysicsModuleVtable": (0x3821ED8, "lea"),
    "MoveModuleVtable": (0x38114F8, "lea"),
    "SfxManager": (0x4E29820, "load"),
    "SfxSingleVtable": (0x3B10358, "lea"),
    "SfxTraceVtable": (0x3B106D8, "lea"),
    "LocMatrixVtable": (0x3A78D00, "lea"),
    "LocChrMatrixVtable": (0x382D908, "lea"),
    "CSRemoVtable": (0x3A38FE0, "lea"),
    "CSRemoManVtable": (0x3A3E818, "lea"),
    "CSMovie": (0x4F2ECF8, "load"),
    "CSMovieVtable": (0x3B4A188, "lea"),
    "CSMovieInsVtable": (0x3B4B438, "lea"),
    "AsmModelVtable": (0x39F8B10, "lea"),
    "PartModelVtable": (0x39FBC40, "lea"),
    "PoserVtable": (0x3A79088, "lea"),
    "AnimPoseVtable": (0x3A7BA58, "lea"),
    # Wwise's (GAME-SOUNDS.md). Its counter, 0x4FD62E8, is only ever counted up (`lock xadd [rip+disp32], reg`): the exe
    # exports it by name, and its pattern was made by hand.
    "SoundPlaying": (0x4FD62B8, "load"),
    "SoundObjects": (0x4FD6330, "load"),
    "SoundEvents": (0x4FD6310, "load"),
    "CSFlipper": (0x4F30F38, "load"),
    "CSFlipperVtable": (0x3B773D0, "lea"),
}

path = sys.argv[1]
pe = pefile.PE(path, fast_load=True)
base = pe.OPTIONAL_HEADER.ImageBase
text = pe.sections[0]
assert text.Name.rstrip(b"\0") == b".text"
trva = text.VirtualAddress
with open(path, "rb") as f:
    f.seek(text.PointerToRawData)
    code = f.read(text.SizeOfRawData)
n = len(code)
arr = np.frombuffer(code, dtype=np.uint8)
print(f"text rva 0x{trva:X} size 0x{n:X}")

# disp32 at every offset p (little endian, signed)
d = (arr[:-3].astype(np.int64) | (arr[1:-2].astype(np.int64) << 8) | (arr[2:-1].astype(np.int64) << 16)
     | (arr[3:].astype(np.int64) << 24))
d = np.where(d >= 1 << 31, d - (1 << 32), d)
s = d + np.arange(len(d), dtype=np.int64)  # disp + p

md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
md.detail = True


def wild_mask(start, length):
    """Bytes [start, start+length) of code with relocatable operands wildcarded (None)."""
    out = list(code[start:start + length])
    pos = start
    for insn in md.disasm(code[start:start + length + 16], trva + start):
        off = insn.address - trva - start
        if off >= length:
            break
        try:
            dofs, dsz = insn.disp_offset, insn.disp_size
        except Exception:
            dofs, dsz = 0, 0
        rip = any(op.type == x86.X86_OP_MEM and op.mem.base == x86.X86_REG_RIP for op in insn.operands)
        if rip and dsz == 4:
            for k in range(4):
                if off + dofs + k < length:
                    out[off + dofs + k] = None
        for op in insn.operands:
            if op.type == x86.X86_OP_IMM:
                branch = insn.group(capstone.CS_GRP_JUMP) or insn.group(capstone.CS_GRP_CALL)
                big = 0x140000000 <= (op.imm & 0xFFFFFFFFFFFFFFFF) < 0x150000000
                if branch or big:
                    io, isz = insn.imm_offset, insn.imm_size
                    if branch and isz == 1:
                        continue  # short jumps stay (relative within the function)
                    for k in range(isz):
                        if off + io + k < length:
                            out[off + io + k] = None
    return out


def count_matches(pat, limit=3):
    # anchor: longest fixed run
    best, cur, cs = (0, 0), 0, 0
    for i, b in enumerate(pat + [None]):
        if b is None:
            if i - cs > best[1] - best[0]:
                best = (cs, i)
            cs = i + 1
    a0, a1 = best
    anchor = bytes(pat[a0:a1])
    hits = []
    i = code.find(anchor)
    while i >= 0:
        st = i - a0
        if st >= 0 and st + len(pat) <= n and all(b is None or code[st + k] == b for k, b in enumerate(pat)):
            hits.append(st)
            if len(hits) >= limit:
                break
        i = code.find(anchor, i + 1)
    return hits


def fmt(pat):
    return " ".join("??" if b is None else f"{b:02X}" for b in pat)


for name, (rva, kind) in TARGETS.items():
    want = rva - trva - 4
    ps = np.nonzero(s == want)[0]
    sites = []
    for p in ps:
        p = int(p)
        if p < 3:
            continue
        rex, op, modrm = code[p - 3], code[p - 2], code[p - 1]
        if rex not in (0x48, 0x4C) or (modrm & 0xC7) != 0x05:
            continue
        if kind == "load" and op != 0x8B:
            continue
        if kind == "lea" and op != 0x8D:
            continue
        sites.append(p - 3)
    print(f"\n{name} rva 0x{rva:X}: {len(ps)} raw, {len(sites)} {kind} sites")
    best = None
    for st in sites[:400]:
        for length in range(10, 61, 2):
            pat = wild_mask(st, length)
            fixed = sum(b is not None for b in pat)
            if fixed < 8:
                continue
            hits = count_matches(pat, 2)
            if len(hits) == 1 and hits[0] == st:
                if best is None or length < best[1]:
                    best = (st, length, pat)
                break
        if best and best[1] <= 14:
            break
    if best:
        st, length, pat = best
        print(f"  site rva 0x{trva + st:X} len {length}: {fmt(pat)}")
        print(f"  check: disp at +3, end +7 -> 0x{trva + st + 7 + int.from_bytes(code[st+3:st+7], 'little', signed=True):X}")
    else:
        print("  no unique signature")
