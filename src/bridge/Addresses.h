#pragma once

// The game bridge's second layer (docs/GAME-BRIDGE.md): one registry of every address the mod uses in
// armoredcore6.exe, each with its RVA in 1.9.0.0, a byte signature where we have one, and the section it
// must land in. At start the resolver checks the build and each address: OK (where it was read), MOVED
// (found by its signature somewhere else, an unknown build) or MISSING (not found, or found more than
// once, or in the wrong section). Features ask for addresses here, never write them as numbers.
//
// The RVAs come from our own read of the exe (docs/RE-NOTES.md, NATIVE-STEREO-RESEARCH.md 2,
// VRIK-BODIES.md 2.3, CUTSCENES.md 2-3); the signatures from tools/bridge_signatures.py, a read-only scan
// of the plain first .text. Pure: bridge_addresses_selftest.

#include <cstddef>
#include <cstdint>

#include "bridge/Memory.h"
#include "bridge/Signature.h"

namespace rv::bridge {

// ---- The build the addresses were read from ------------------------------------------------------------

inline constexpr uint64_t kImageBase = 0x140000000ull;  // no ASLR, no relocations (RE-NOTES 1)

struct BuildId {
    uint32_t timestamp = 0;   // the PE header's TimeDateStamp
    uint32_t imageSize = 0;   // SizeOfImage
    uint32_t versionMS = 0;   // the file version, VS_FIXEDFILEINFO's two halves
    uint32_t versionLS = 0;
};

// armoredcore6.exe 1.9.0.0 (RE-NOTES 1): 2025-05-12 18:39:27 UTC, image 0x6C2FC00.
inline constexpr BuildId kKnownBuild = {0x6822405Fu, 0x6C2FC00u, 0x00010009u, 0x00000000u};
// Its SHA-256, for the launcher's check of the file (the mod checks the cheaper three above).
inline constexpr const char* kKnownSha256 = "e003771e5548bca91882c1d7dfe2df3de97cee05c2c989d0c0e34b036ea610d6";
inline constexpr const char* kKnownVersionText = "1.9.0.0";

// The version gate: all of the timestamp, the image size and the file version.
inline bool IsKnownBuild(const BuildId& b) {
    return b.timestamp == kKnownBuild.timestamp && b.imageSize == kKnownBuild.imageSize &&
           b.versionMS == kKnownBuild.versionMS && b.versionLS == kKnownBuild.versionLS;
}

// ---- The registry ------------------------------------------------------------------------------------------

enum class Addr : uint8_t {
    CSCamera,           // the CSCamera singleton's pointer (.data)
    CSCameraVtable,
    PerspCameraVtable,  // the four cameras CSCamera holds
    WorldChrMan,        // the WorldChrMan singleton's pointer (.data)
    WorldChrManVtable,
    PlayerInsVtable,
    CSMenuMan,          // [guess] CSMenuMan's instance pointer (.data)
    CSRemo,             // the cutscene manager's instance pointer (.data)
    CSRemoManSteps,     // CSRemoMan's step table (.data)
    HkaSkeletonVtable,  // Havok's hkaSkeleton (RTTI)
    ChrCamVtable,       // the player's camera rig, ChrCam (AC-PLACE-CAMRIG.md 1)
    FollowCam2Vtable,   // ChrCam's follow camera, ChrFollowCam2 (FACE-LOOK.md 2.1)
    ShootModuleVtable,  // a character's CSChrShootModule (SHOT-AIM.md 2)
    WeaponModuleVtable, // its CSChrWeaponModule (SHOT-AIM.md 2)
    BulletManager,      // the CSBulletManager singleton's pointer (.data) (SHOT-AIM.md 3)
    BulletInsVtable,    // one bullet, CSBulletIns
    EnergyModuleVtable, // a character's CSEnergyModule (BLADE.md, the energy)
    ChrDataVtable,      // a character's CSChrDataModule: its AP (BLADE.md)
    TeamTable,          // which side is which side's enemy, 34 by 34 (.data) (BLADE.md)
    PhysicsModuleVtable,  // a character's physics module: where it stands, on the ground or not (SWORD-PUSH.md)
    MoveModuleVtable,   // its movement module: its velocity (SWORD-PUSH.md)
    SfxManager,         // the effect manager's pointer (.data): every effect alive (SWORD-EFFECT.md)
    SfxSingleVtable,    // one effect, CSFD4SingleSfxIns
    SfxTraceVtable,     // a trail, CSFD4TraceSfxIns
    LocMatrixVtable,    // what an effect hangs on: a plain matrix, and a character's
    LocChrMatrixVtable,
    CSRemoVtable,       // the scene manager CSRemo points at (CUTSCENES.md 2.2)
    CSRemoManVtable,    // ... and what it holds: whether a scene plays
    CSMovie,            // the movies' instance pointer (.data) (CUTSCENES.md 3.2)
    CSMovieVtable,
    CSMovieInsVtable,   // one movie
    AsmModelVtable,     // the model of the AC's 33 parts, CSChrAsmModelIns (RELOAD-PARTS.md, the watch)
    PartModelVtable,    // one part's, CSPartsModelIns: an arm weapon's too
    PoserVtable,        // what turns its animation into its moving bones ("...chrDecoAnimData.animpose")
    AnimPoseVtable,     // ... and what holds them, with Havok's hkaPose in it ("AnimCtrl(...).m_animPose")
    SoundCounter,       // Wwise's count of sounds started (.data; the exe exports it by name) (GAME-SOUNDS.md)
    SoundPlaying,       // ... its pointer to what plays (.data)
    SoundObjects,       // ... to the objects sounds are started on (.data)
    SoundEvents,        // ... to the index the events it has in memory are in (.data)
    CSFlipper,          // the game's clock: its pointer (.data): each frame's seconds and the world's speed (KILL-SLOWMO.md)
    CSFlipperVtable,
    Count
};
inline constexpr int kAddrCount = static_cast<int>(Addr::Count);

// What an address is, and so the section it must land in.
enum class AddrKind : uint8_t {
    Global,  // a pointer the game keeps in its writable data
    Table,   // a table in its writable data
    Vtable,  // a vtable in its read-only data
    Counter, // a number in its writable data that its code only ever counts up (`lock xadd`)
};

// 1.9.0.0's RVAs, also for the old probe headers' constants (probe/CameraScan.h).
namespace rva1900 {
inline constexpr uint32_t kCSCamera = 0x4E09E80;
inline constexpr uint32_t kCSCameraVtable = 0x37D4200;
inline constexpr uint32_t kPerspCameraVtable = 0x38D7050;
inline constexpr uint32_t kWorldChrMan = 0x4E0F598;
inline constexpr uint32_t kWorldChrManVtable = 0x383DAE8;
inline constexpr uint32_t kPlayerInsVtable = 0x38A9858;
inline constexpr uint32_t kCSMenuMan = 0x4E155E0;
inline constexpr uint32_t kCSRemo = 0x4E17A80;
inline constexpr uint32_t kCSRemoManSteps = 0x4E17FD0;
inline constexpr uint32_t kHkaSkeletonVtable = 0x3DD5F00;
inline constexpr uint32_t kChrCamVtable = 0x37C7470;
inline constexpr uint32_t kFollowCam2Vtable = 0x37D0320;
inline constexpr uint32_t kShootModuleVtable = 0x3826040;
inline constexpr uint32_t kWeaponModuleVtable = 0x3829510;
inline constexpr uint32_t kBulletManager = 0x4E09A00;
inline constexpr uint32_t kBulletInsVtable = 0x37C2DE8;
inline constexpr uint32_t kEnergyModuleVtable = 0x3816F48;
inline constexpr uint32_t kChrDataVtable = 0x38067B8;
inline constexpr uint32_t kTeamTable = 0x4CB31C0;
inline constexpr uint32_t kPhysicsModuleVtable = 0x3821ED8;
inline constexpr uint32_t kMoveModuleVtable = 0x38114F8;
inline constexpr uint32_t kSfxManager = 0x4E29820;
inline constexpr uint32_t kSfxSingleVtable = 0x3B10358;
inline constexpr uint32_t kSfxTraceVtable = 0x3B106D8;
inline constexpr uint32_t kLocMatrixVtable = 0x3A78D00;
inline constexpr uint32_t kLocChrMatrixVtable = 0x382D908;
inline constexpr uint32_t kCSRemoVtable = 0x3A38FE0;
inline constexpr uint32_t kCSRemoManVtable = 0x3A3E818;
inline constexpr uint32_t kCSMovie = 0x4F2ECF8;
inline constexpr uint32_t kCSMovieVtable = 0x3B4A188;
inline constexpr uint32_t kCSMovieInsVtable = 0x3B4B438;
inline constexpr uint32_t kAsmModelVtable = 0x39F8B10;
inline constexpr uint32_t kPartModelVtable = 0x39FBC40;
inline constexpr uint32_t kPoserVtable = 0x3A79088;
inline constexpr uint32_t kAnimPoseVtable = 0x3A7BA58;
inline constexpr uint32_t kSoundCounter = 0x4FD62E8;
inline constexpr uint32_t kSoundPlaying = 0x4FD62B8;
inline constexpr uint32_t kSoundObjects = 0x4FD6330;
inline constexpr uint32_t kSoundEvents = 0x4FD6310;
inline constexpr uint32_t kCSFlipper = 0x4F30F38;
inline constexpr uint32_t kCSFlipperVtable = 0x3B773D0;
}  // namespace rva1900

// A signature: the pattern, how its RIP-relative operand resolves, and where 1.9.0.0 has it (the fast
// check: on the known build one compare at that place, no scan).
struct SigDef {
    const char* pattern = nullptr;  // null: no signature
    RipOperand op;
    uint32_t siteRva = 0;
};

struct AddressDef {
    Addr id;
    const char* name;
    AddrKind kind;
    uint32_t rva;             // in 1.9.0.0
    SigDef sig;
    const char* source;       // the doc it was read in
};

// The registry (Addresses.cpp), in Addr order.
const AddressDef* Defs();

// ---- Resolving ------------------------------------------------------------------------------------------------

enum class AddrState : uint8_t { Missing, Ok, Moved };

inline const char* StateText(AddrState s) {
    switch (s) {
        case AddrState::Ok: return "OK";
        case AddrState::Moved: return "MOVED";
        case AddrState::Missing: return "MISSING";
    }
    return "?";
}

struct Resolved {
    AddrState state = AddrState::Missing;
    uint32_t rva = 0;       // where it is (0 when missing)
    const char* why = "";   // one short phrase for the log
};

struct AddressTable {
    bool knownBuild = false;
    uintptr_t base = 0;
    Resolved at[kAddrCount];

    bool Has(Addr a) const { return at[static_cast<int>(a)].state != AddrState::Missing; }
    // The absolute address, 0 when missing.
    uintptr_t Get(Addr a) const { return Has(a) ? base + at[static_cast<int>(a)].rva : 0; }
};

// Resolves `count` definitions (defs[i].id == i) against the image: `text` is the plain .text as mapped
// (image.PlainText()'s bytes), null when it could not be read.
AddressTable Resolve(const ImageLayout& image, const uint8_t* text, const BuildId& build, const AddressDef* defs,
                     int count);

}  // namespace rv::bridge
