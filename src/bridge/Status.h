#pragma once

// What the game bridge can offer this run (docs/GAME-BRIDGE.md): each feature needs a set of addresses,
// and a feature that writes also needs the known build (its objects' field offsets are only checked for
// 1.9.0.0). Features ask bridge::Has(Feature::...) and stay off when it says no: one log line at start
// says why, and rubiconvr_bridge_status.txt next to the game says the same for the launcher. Pure:
// bridge_status_selftest (Has itself is in Bridge.cpp).

#include <cstdint>
#include <cstdio>
#include <string>

#include "bridge/Addresses.h"

namespace rv::bridge {

enum class Feature : uint8_t {
    CameraRead,    // the game camera's matrix and lens (the NS probe)
    CameraWrite,   // writing them (camwrite, the per-eye render)
    PlayerRead,    // the player's PlayerIns (the VRIK probe)
    BodyRead,      // its skeleton (VRIK)
    MenuRead,      // which menu is up (the theater screen)
    CutsceneRead,  // whether a real-time scene runs (the theater screen)
    LookRead,      // the player's camera rig, ChrCam and its follow camera (the face-look probe)
    LookWrite,     // writing the follow camera's orientation (face-look, FACE-LOOK.md)
    BodyWrite,     // writing the AC's pose arrays (the VRIK body, VRIK-V1-BUILD.md)
    AimRead,       // the player's shoot module: who fires, and the per-slot shot matrix (SHOT-AIM.md)
    ShotRead,      // its weapon slots and the bullets it makes (the aim probe)
    AimWrite,      // writing the arm weapons' shot matrix (hand aim)
    AmmoRead,      // the player's weapon slots: magazines and the game's reload (RELOAD.md)
    AmmoWrite,     // holding an arm weapon's reload open (manual reloads)
    EnergyRead,    // the player's energy module: the EN gauge's numbers (BLADE.md)
    EnergyWrite,   // spending it: the frame's cost (the energy blade)
    TargetRead,    // the characters near: side, place, AP (the blade's hits, BLADE.md)
    TargetWrite,   // taking AP from an enemy (the blade's hits)
    MoveRead,      // the player's physics and movement modules: its velocity (SWORD-PUSH.md)
    MoveWrite,     // a velocity for one frame, by the game's own two ways (the sword's push)
    EffectRead,    // the game's effects alive: ids, states, what they hang on (SWORD-EFFECT.md)
    MovieRead,     // whether a full-screen movie plays (the director, DIRECTOR.md)
    PartsRead,     // the arm weapons' own bones (RELOAD-PARTS.md)
    SoundRead,     // which sounds the game starts, on what (GAME-SOUNDS.md)
    ClockRead,     // the game's clock: a frame's seconds, the world's speed (KILL-SLOWMO.md)
    ClockWrite,    // the world's speed for a moment, by the game's own two fields (slow motion at a sword's kill)
    ShotWrite,     // which way a bullet of the player's arms flies on (`bend flight`, AIM-ASSIST.md 7)
    Count
};
inline constexpr int kFeatureCount = static_cast<int>(Feature::Count);

inline constexpr const wchar_t* kStatusFile = L"rubiconvr_bridge_status.txt";

struct FeatureDef {
    Feature id;
    const char* name;
    bool writes;
    Addr needs[4];
    int count;
};

inline constexpr FeatureDef kFeatureDefs[kFeatureCount] = {
    {Feature::CameraRead, "camera read", false, {Addr::CSCamera, Addr::CSCameraVtable, Addr::PerspCameraVtable}, 3},
    {Feature::CameraWrite, "camera write", true, {Addr::CSCamera, Addr::CSCameraVtable, Addr::PerspCameraVtable}, 3},
    {Feature::PlayerRead, "player read", false, {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable}, 3},
    {Feature::BodyRead, "body read", false,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::HkaSkeletonVtable}, 4},
    {Feature::MenuRead, "menu read", false, {Addr::CSMenuMan}, 1},
    {Feature::CutsceneRead, "cutscene read", false, {Addr::CSRemo, Addr::CSRemoManSteps, Addr::CSRemoVtable, Addr::CSRemoManVtable}, 4},
    {Feature::LookRead, "player camera read", false,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::ChrCamVtable, Addr::FollowCam2Vtable}, 4},
    {Feature::LookWrite, "player camera write", true,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::ChrCamVtable, Addr::FollowCam2Vtable}, 4},
    {Feature::BodyWrite, "body write", true,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::HkaSkeletonVtable}, 4},
    {Feature::AimRead, "aim read", false,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::ShootModuleVtable}, 4},
    {Feature::ShotRead, "shot read", false, {Addr::WeaponModuleVtable, Addr::BulletManager, Addr::BulletInsVtable}, 3},
    {Feature::AimWrite, "aim write", true,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::ShootModuleVtable}, 4},
    {Feature::AmmoRead, "ammo read", false,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::WeaponModuleVtable}, 4},
    {Feature::AmmoWrite, "ammo write", true,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::WeaponModuleVtable}, 4},
    {Feature::EnergyRead, "energy read", false,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::EnergyModuleVtable}, 4},
    {Feature::EnergyWrite, "energy write", true,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::EnergyModuleVtable}, 4},
    {Feature::TargetRead, "target read", false,
     {Addr::WorldChrMan, Addr::WorldChrManVtable, Addr::PlayerInsVtable, Addr::ChrDataVtable}, 4},
    // With target read, whose addresses it needs too (four fit here).
    {Feature::TargetWrite, "target write", true, {Addr::WorldChrMan, Addr::PlayerInsVtable, Addr::ChrDataVtable, Addr::TeamTable}, 4},
    {Feature::MoveRead, "movement read", false,
     {Addr::WorldChrMan, Addr::PlayerInsVtable, Addr::PhysicsModuleVtable, Addr::MoveModuleVtable}, 4},
    {Feature::MoveWrite, "movement write", true,
     {Addr::WorldChrMan, Addr::PlayerInsVtable, Addr::PhysicsModuleVtable, Addr::MoveModuleVtable}, 4},
    {Feature::EffectRead, "effect read", false, {Addr::SfxManager, Addr::SfxSingleVtable, Addr::SfxTraceVtable, Addr::LocMatrixVtable}, 4},
    {Feature::MovieRead, "movie read", false, {Addr::CSMovie, Addr::CSMovieVtable, Addr::CSMovieInsVtable}, 3},
    // With ammo read and body read, whose addresses it needs too (four fit here).
    {Feature::PartsRead, "weapon parts read", false,
     {Addr::AsmModelVtable, Addr::PartModelVtable, Addr::PoserVtable, Addr::AnimPoseVtable}, 4},
    {Feature::SoundRead, "sound read", false, {Addr::SoundCounter, Addr::SoundPlaying, Addr::SoundObjects, Addr::SoundEvents}, 4},
    {Feature::ClockRead, "clock read", false, {Addr::CSFlipper, Addr::CSFlipperVtable}, 2},
    {Feature::ClockWrite, "clock write", true, {Addr::CSFlipper, Addr::CSFlipperVtable}, 2},
    {Feature::ShotWrite, "shot write", true, {Addr::WorldChrMan, Addr::PlayerInsVtable, Addr::BulletManager, Addr::BulletInsVtable}, 4},
};

inline uint32_t Bit(Feature f) { return 1u << static_cast<int>(f); }

// Why a feature is off ("" when it is on).
inline std::string WhyOff(const FeatureDef& f, const AddressTable& t, const AddressDef* defs) {
    std::string why;
    for (int i = 0; i < f.count; ++i) {
        if (!t.Has(f.needs[i])) {
            if (!why.empty()) why += ", ";
            why += defs[static_cast<int>(f.needs[i])].name;
            why += " missing";
        }
    }
    if (why.empty() && f.writes && !t.knownBuild) why = "writes need the known build (field offsets unchecked)";
    return why;
}

// The features on, as Bit()s.
inline uint32_t Available(const AddressTable& t, const AddressDef* defs) {
    uint32_t mask = 0;
    for (const auto& f : kFeatureDefs) {
        if (WhyOff(f, t, defs).empty()) mask |= Bit(f.id);
    }
    return mask;
}

// "bridge: CSCamera OK at +0x4E09E80 (signature at its place)"
inline std::string AddressLine(const AddressDef& d, const Resolved& r) {
    char line[192];
    if (r.state == AddrState::Missing)
        std::snprintf(line, sizeof(line), "%s MISSING (%s; 1.9.0.0 had +0x%X)", d.name, r.why, d.rva);
    else if (r.state == AddrState::Moved)
        std::snprintf(line, sizeof(line), "%s MOVED to +0x%X (%s; 1.9.0.0 had +0x%X)", d.name, r.rva, r.why, d.rva);
    else
        std::snprintf(line, sizeof(line), "%s OK at +0x%X (%s)", d.name, r.rva, r.why);
    return line;
}

// The status file's text: the build, then every feature (on/off and why), then every address.
inline std::string StatusText(const AddressTable& t, const AddressDef* defs, const char* versionText,
                              const char* modVersion) {
    std::string s = "Rubicon Eyes game bridge\n";
    char line[256];
    std::snprintf(line, sizeof(line), "mod %s\ngame %s: %s\n", modVersion, versionText,
                  t.knownBuild ? "the known build (1.9.0.0)" : "NOT the known build: signatures decide, writes off");
    s += line;
    const uint32_t mask = Available(t, defs);
    s += "\n[features]\n";
    for (const auto& f : kFeatureDefs) {
        const bool on = (mask & Bit(f.id)) != 0;
        s += f.name;
        s += on ? ": on\n" : ": OFF (" + WhyOff(f, t, defs) + ")\n";
    }
    s += "\n[addresses]\n";
    for (int i = 0; i < kAddrCount; ++i) s += AddressLine(defs[i], t.at[i]) + "\n";
    return s;
}

// Whether the feature is on this run (Bridge.cpp; false until bridge::Start has run).
bool Has(Feature f);

}  // namespace rv::bridge
