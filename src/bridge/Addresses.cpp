// The game bridge's registry and resolver (bridge/Addresses.h). Pure: no Windows code, so the
// self-test links it too.
//
// Each signature was made by tools/bridge_signatures.py on 1.9.0.0 (a read-only scan of the plain first
// .text: every RIP-relative load or lea of the address, the operand and other relocatable bytes
// wildcarded, the shortest pattern that matches once), and is checked here at start.
#include "bridge/Addresses.h"

namespace rv::bridge {
namespace {

constexpr RipOperand kRip7 = {3, 7};  // REX + opcode + ModRM, disp32, nothing after

const AddressDef kDefs[kAddrCount] = {
    {Addr::CSCamera, "CSCamera", AddrKind::Global, rva1900::kCSCamera,
     {"48 8B 0D ?? ?? ?? ?? 48 8D 97 E0 00", kRip7, 0x4DF206}, "NATIVE-STEREO-RESEARCH.md 2"},
    {Addr::CSCameraVtable, "CSCamera vtable", AddrKind::Vtable, rva1900::kCSCameraVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 33 FF 48 89 79 08 48 89 79 10 48 89 79 18 48 89 79 20 83 61", kRip7, 0x6EF087},
     "NATIVE-STEREO-RESEARCH.md 2 (its constructor)"},
    {Addr::PerspCameraVtable, "perspective camera vtable", AddrKind::Vtable, rva1900::kPerspCameraVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 0F 10 42 50", kRip7, 0xC31C5B}, "NATIVE-STEREO-RESEARCH.md 2"},
    {Addr::WorldChrMan, "WorldChrMan", AddrKind::Global, rva1900::kWorldChrMan,
     {"48 8B 05 ?? ?? ?? ?? 4C 8B B8 A0 A5", kRip7, 0x3CCB5D}, "VRIK-BODIES.md 2.3"},
    {Addr::WorldChrManVtable, "WorldChrMan vtable", AddrKind::Vtable, rva1900::kWorldChrManVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 48 81 C1 C8", kRip7, 0x97B1DA}, "VRIK-BODIES.md 2.3"},
    {Addr::PlayerInsVtable, "PlayerIns vtable", AddrKind::Vtable, rva1900::kPlayerInsVtable,
     {"48 8D 05 ?? ?? ?? ?? 49 89 06 49 8B 45 08", kRip7, 0xB62041}, "VRIK-BODIES.md 2.3"},
    {Addr::CSMenuMan, "CSMenuMan [guess]", AddrKind::Global, rva1900::kCSMenuMan,
     {"48 8B 05 ?? ?? ?? ?? 48 85 C0 0F 84 ?? ?? ?? ?? C3 48 39 42", kRip7, 0xCD5BD0}, "CUTSCENES.md 3"},
    {Addr::CSRemo, "CSRemo", AddrKind::Global, rva1900::kCSRemo,
     {"48 8B 0D ?? ?? ?? ?? 48 85 C9 74 1A 41 BF", kRip7, 0x6FC674}, "CUTSCENES.md 2"},
    {Addr::CSRemoManSteps, "CSRemoMan steps", AddrKind::Table, rva1900::kCSRemoManSteps,
     {"4C 8D 05 ?? ?? ?? ?? 48 8B D0 48 8B CB E8 ?? ?? ?? ?? 90 48 8D 4D", kRip7, 0x11EEFD1}, "CUTSCENES.md 2"},
    {Addr::HkaSkeletonVtable, "hkaSkeleton vtable", AddrKind::Vtable, rva1900::kHkaSkeletonVtable,
     {"48 8D 05 ?? ?? ?? ?? 4C 89 64 24 58 48 89 01 48", kRip7, 0x1FF135D}, "VRIK-BODIES.md 2.2"},
    {Addr::ChrCamVtable, "ChrCam vtable", AddrKind::Vtable, rva1900::kChrCamVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 48 8B 99 68", kRip7, 0x247812}, "AC-PLACE-CAMRIG.md 1"},
    {Addr::FollowCam2Vtable, "ChrFollowCam2 vtable", AddrKind::Vtable, rva1900::kFollowCam2Vtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 48 81 C1 88 08 00", kRip7, 0x6CBBBB}, "FACE-LOOK.md 2.1 (its destructor)"},
    {Addr::ShootModuleVtable, "CSChrShootModule vtable", AddrKind::Vtable, rva1900::kShootModuleVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 07 33 ED 48 89 6F 10 48 89", kRip7, 0x8EE883}, "SHOT-AIM.md 2 (its constructor)"},
    {Addr::WeaponModuleVtable, "CSChrWeaponModule vtable", AddrKind::Vtable, rva1900::kWeaponModuleVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 07 48 8D 4F 10 48 8D 05 ??", kRip7, 0x8FF8AE}, "SHOT-AIM.md 2 (its constructor)"},
    {Addr::BulletManager, "CSBulletManager", AddrKind::Global, rva1900::kBulletManager,
     {"4C 8B 35 ?? ?? ?? ?? 4D 8B 76 08 49", kRip7, 0x5250FB}, "SHOT-AIM.md 3"},
    {Addr::BulletInsVtable, "CSBulletIns vtable", AddrKind::Vtable, rva1900::kBulletInsVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 0F 28 05 ?? ?? ?? ?? 0F 11 41 10 0F 28 0D ?? ?? ?? ?? 0F 11 49 20 0F 28", kRip7,
      0x685EAF}, "SHOT-AIM.md 3 (its constructor)"},
    {Addr::EnergyModuleVtable, "CSEnergyModule vtable", AddrKind::Vtable, rva1900::kEnergyModuleVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 07 66 C7 47 10 00 00 48 8D 57 18", kRip7, 0x889CF4}, "BLADE.md, the energy (its constructor)"},
    {Addr::ChrDataVtable, "CSChrDataModule vtable", AddrKind::Vtable, rva1900::kChrDataVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 03 48 8D 4B 10 E8 ?? ?? ?? ?? 90 33 ED 48 89 6B 70", kRip7, 0x829183}, "BLADE.md (its constructor)"},
    {Addr::TeamTable, "table of sides", AddrKind::Table, rva1900::kTeamTable,
     {"48 8D 05 ?? ?? ?? ?? 48 8B 0C C8 48 8B 01 44 0F B6 C3 48 8D 54 24 50 FF 10 0F B6 C0 EB 09", kRip7, 0x9931D7}, "BLADE.md"},
    {Addr::PhysicsModuleVtable, "physics module vtable", AddrKind::Vtable, rva1900::kPhysicsModuleVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 07 48 8D 4F 10 48 8B D3 E8", kRip7, 0x8C5024}, "SWORD-PUSH.md (its constructor)"},
    {Addr::MoveModuleVtable, "movement module vtable", AddrKind::Vtable, rva1900::kMoveModuleVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 06 48 8D 4E 10 33 D2", kRip7, 0x837039}, "SWORD-PUSH.md (its constructor)"},
    {Addr::SfxManager, "CSSfx manager", AddrKind::Global, rva1900::kSfxManager,
     {"48 8B 0D ?? ?? ?? ?? 44 89 64 24 28 44 89", kRip7, 0x3CC940}, "SWORD-EFFECT.md"},
    {Addr::SfxSingleVtable, "CSFD4SingleSfxIns vtable", AddrKind::Vtable, rva1900::kSfxSingleVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 48 8D B1 90 00 00 00 C6", kRip7, 0x9E58D7}, "SWORD-EFFECT.md"},
    {Addr::SfxTraceVtable, "CSFD4TraceSfxIns vtable", AddrKind::Vtable, rva1900::kSfxTraceVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 07 89 9F 70 03 00 00 48 C7", kRip7, 0x161EF09}, "SWORD-EFFECT.md"},
    {Addr::LocMatrixVtable, "effect location, matrix vtable", AddrKind::Vtable, rva1900::kLocMatrixVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 48 83 C4 38 E9 ?? ?? ?? ?? 48 8B 5C 24 30", kRip7, 0x12E3FC2}, "SWORD-EFFECT.md"},
    {Addr::LocChrMatrixVtable, "effect location, character's matrix vtable", AddrKind::Vtable, rva1900::kLocChrMatrixVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 06 0F 28 05 ?? ?? ?? ?? 0F 28 0D ?? ?? ?? ?? 0F 28 15 ?? ?? ?? ?? 0F 28 1D ?? ?? ?? ?? 0F 11 86 E0", kRip7,
      0x9283A5}, "SWORD-EFFECT.md"},
    {Addr::CSRemoVtable, "CSRemo vtable", AddrKind::Vtable, rva1900::kCSRemoVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 48 8B 71 08 33 ED 48 85 F6 74 2B 48", kRip7, 0x11DCBFD}, "CUTSCENES.md 2.2"},
    {Addr::CSRemoManVtable, "CSRemoMan vtable", AddrKind::Vtable, rva1900::kCSRemoManVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 03 48 8D BB A8", kRip7, 0x11EEFED}, "CUTSCENES.md 2.2 (its constructor)"},
    {Addr::CSMovie, "CSMovie", AddrKind::Global, rva1900::kCSMovie,
     {"48 8B 0D ?? ?? ?? ?? 83 7B 04 00 8B", kRip7, 0xA776D6}, "CUTSCENES.md 3.2"},
    {Addr::CSMovieVtable, "CSMovie vtable", AddrKind::Vtable, rva1900::kCSMovieVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 48 8D 79 48 BD 04", kRip7, 0x16EDE31}, "CUTSCENES.md 3.2"},
    {Addr::CSMovieInsVtable, "CSMovieIns vtable", AddrKind::Vtable, rva1900::kCSMovieInsVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 07 33 ED 48 89 AF A8", kRip7, 0x16F1542}, "CUTSCENES.md 3.2 (its constructor)"},
    {Addr::AsmModelVtable, "CSChrAsmModelIns vtable", AddrKind::Vtable, rva1900::kAsmModelVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 45 33 E4 4C 89 A1", kRip7, 0x10DD43F}, "RELOAD-PARTS.md, the watch (its destructor)"},
    {Addr::PartModelVtable, "CSPartsModelIns vtable", AddrKind::Vtable, rva1900::kPartModelVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 07 E9 ?? ?? ?? ?? 40 53 48 83 EC 20 51", kRip7, 0xA00754}, "RELOAD-PARTS.md, the watch"},
    {Addr::PoserVtable, "animation poser vtable", AddrKind::Vtable, rva1900::kPoserVtable,
     {"48 8D 05 ?? ?? ?? ?? 49 89 07 45 33 C0 49 8B D7 49 8D 4F 78 E8 ?? ?? ?? ?? 90 45 33 C0 49 8B D7 49 8D 8F 98 00 00 00 E8 "
      "?? ?? ?? ?? 90 49 89 B7 B8 00 00 00 49 8D", kRip7, 0x12E4EF8}, "RELOAD-PARTS.md, the watch (its constructor)"},
    {Addr::AnimPoseVtable, "animated pose vtable", AddrKind::Vtable, rva1900::kAnimPoseVtable,
     {"48 8D 05 ?? ?? ?? ?? 49 89 06 49 8D 7E 78", kRip7, 0x12F6B0C}, "RELOAD-PARTS.md, the watch (its constructor)"},
    {Addr::SoundCounter, "Wwise's sound counter", AddrKind::Counter, rva1900::kSoundCounter,
     {"F0 0F C1 2D ?? ?? ?? ?? 4C 8B 4C 24 70", {4, 8}, 0x2CF68BA}, "GAME-SOUNDS.md (exported: g_PlayingID)"},
    {Addr::SoundPlaying, "Wwise's playing sounds", AddrKind::Global, rva1900::kSoundPlaying,
     {"48 8B 0D ?? ?? ?? ?? 41 8B D0 41 8B", kRip7, 0x2808EBB}, "GAME-SOUNDS.md"},
    {Addr::SoundObjects, "Wwise's game objects", AddrKind::Global, rva1900::kSoundObjects,
     {"48 8B 0D ?? ?? ?? ?? 44 8B 49 30 45", kRip7, 0x2CEACC5}, "GAME-SOUNDS.md"},
    {Addr::SoundEvents, "Wwise's events", AddrKind::Global, rva1900::kSoundEvents,
     {"48 8B 35 ?? ?? ?? ?? 8B F9 48 81 C6 40 02", kRip7, 0xBE9082}, "GAME-SOUNDS.md"},
    {Addr::CSFlipper, "CSFlipper", AddrKind::Global, rva1900::kCSFlipper,
     {"48 8B 05 ?? ?? ?? ?? C7 40 08 08 00", kRip7, 0x4CEF01}, "KILL-SLOWMO.md"},
    {Addr::CSFlipperVtable, "CSFlipper vtable", AddrKind::Vtable, rva1900::kCSFlipperVtable,
     {"48 8D 05 ?? ?? ?? ?? 48 89 01 C3 FF", kRip7, 0x1241FFE}, "KILL-SLOWMO.md"},
};

// Whether the RVA lies in a section of the right kind for what it is.
bool RightSection(const ImageLayout& image, AddrKind kind, uint32_t rva) {
    const Section* s = image.At(image.base + rva);
    if (!s || (s->flags & kSecCode)) return false;
    if (kind == AddrKind::Vtable) return !(s->flags & kSecWrite);
    return (s->flags & kSecWrite) != 0;
}

Resolved Missing(const char* why) {
    Resolved r;
    r.why = why;
    return r;
}

Resolved ResolveOne(const ImageLayout& image, const Section* text, const uint8_t* code, bool known,
                    const AddressDef& d) {
    Resolved r;
    if (!d.sig.pattern) {
        if (!known) return Missing("no signature, and this is not the build it was read from");
        r.state = AddrState::Ok;
        r.rva = d.rva;
        r.why = "the known build, no signature";
    } else {
        Pattern pat;
        if (!ParsePattern(d.sig.pattern, &pat)) return Missing("its signature does not parse");
        if (!text || !code) return Missing("the plain code section could not be read");
        uint32_t target = 0;
        // The fast check: the known build, the pattern at its place.
        const uint32_t at = d.sig.siteRva - text->rva;
        if (known && d.sig.siteRva >= text->rva && MatchAt(code, text->size, at, pat) &&
            ResolveRip(code + at, text->size - at, d.sig.siteRva, d.sig.op, &target) && target == d.rva) {
            r.state = AddrState::Ok;
            r.rva = target;
            r.why = "signature at its place";
        } else {
            const ScanResult s = Scan(code, text->size, pat, 2);
            if (s.hits == 0) return Missing("signature not found");
            if (s.hits > 1) return Missing("signature found more than once");
            const uint32_t siteRva = text->rva + static_cast<uint32_t>(s.first);
            if (!ResolveRip(code + s.first, text->size - s.first, siteRva, d.sig.op, &target))
                return Missing("signature's operand out of range");
            r.rva = target;
            r.state = target == d.rva ? AddrState::Ok : AddrState::Moved;
            r.why = target == d.rva ? "signature found, same address" : "signature found at a new address";
        }
    }
    if (!RightSection(image, d.kind, r.rva)) return Missing("lands in the wrong section");
    return r;
}

}  // namespace

const AddressDef* Defs() { return kDefs; }

AddressTable Resolve(const ImageLayout& image, const uint8_t* text, const BuildId& build, const AddressDef* defs,
                     int count) {
    AddressTable t;
    t.base = image.base;
    t.knownBuild = IsKnownBuild(build);
    const Section* plain = image.PlainText();
    for (int i = 0; i < count && i < kAddrCount; ++i) {
        const int slot = static_cast<int>(defs[i].id);
        if (slot < 0 || slot >= kAddrCount) continue;
        t.at[slot] = ResolveOne(image, plain, text, t.knownBuild, defs[i]);
    }
    return t;
}

}  // namespace rv::bridge
