// The game bridge's registry, resolver and status (src/bridge/Addresses.h, Status.h): the version gate,
// OK / MOVED / MISSING on fake code, the real registry's shape, and which features each state leaves on.
// Run:
//   build\bin\bridge_addresses_selftest.exe
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "bridge/Addresses.h"
#include "bridge/Status.h"
#include "bridge_fake.h"

using namespace rv::bridge;
using bridgetest::Check;

namespace {

// A small fake image: .text at 0x1000 (0x2000), .rdata at 0x3000, .data at 0x4000.
ImageLayout SmallImage() {
    ImageLayout img;
    img.base = kImageBase;
    img.size = 0x5000;
    auto add = [&](const char* name, uint32_t rva, uint32_t size, uint32_t flags) {
        Section& s = img.sections[img.count++];
        std::memcpy(s.name, name, std::strlen(name) < 8 ? std::strlen(name) : 8);
        s.rva = rva;
        s.size = size;
        s.flags = flags;
    };
    add(".text", 0x1000, 0x2000, kSecCode | kSecRead);
    add(".rdata", 0x3000, 0x1000, kSecRead);
    add(".data", 0x4000, 0x1000, kSecRead | kSecWrite);
    return img;
}

// An instruction "<op...> [rip+disp]" at text offset `at` naming `target`, then a tail.
void PutRip(std::vector<uint8_t>& code, size_t at, const uint8_t op[3], uint32_t target, const uint8_t* tail, size_t n) {
    std::memcpy(code.data() + at, op, 3);
    const int32_t disp = static_cast<int32_t>(target - (0x1000 + at + 7));
    std::memcpy(code.data() + at + 3, &disp, 4);
    std::memcpy(code.data() + at + 7, tail, n);
}

const uint8_t kMov[3] = {0x48, 0x8B, 0x0D};
const uint8_t kLea[3] = {0x48, 0x8D, 0x05};
const uint8_t kTailA[] = {0x48, 0x8D, 0x97, 0xE0, 0x00};
const uint8_t kTailB[] = {0x48, 0x89, 0x01, 0x0F, 0x10};

// Three fake addresses in the first three Addr slots: a global with a signature, a vtable with one, a
// global without.
AddressDef g_defs[3] = {
    {Addr::CSCamera, "A", AddrKind::Global, 0x4100, {"48 8B 0D ?? ?? ?? ?? 48 8D 97 E0 00", {3, 7}, 0x1100}, "test"},
    {Addr::CSCameraVtable, "B", AddrKind::Vtable, 0x3200, {"48 8D 05 ?? ?? ?? ?? 48 89 01 0F 10", {3, 7}, 0x1300}, "test"},
    {Addr::PerspCameraVtable, "C", AddrKind::Vtable, 0x3300, {}, "test"},
};

std::vector<uint8_t> BaseCode() {
    std::vector<uint8_t> code(0x2000, 0xCC);
    PutRip(code, 0x100, kMov, 0x4100, kTailA, sizeof(kTailA));
    PutRip(code, 0x300, kLea, 0x3200, kTailB, sizeof(kTailB));
    return code;
}

const Resolved& At(const AddressTable& t, Addr a) { return t.at[static_cast<int>(a)]; }

}  // namespace

int main() {
    // ---- The version gate.
    Check(IsKnownBuild(kKnownBuild), "gate: 1.9.0.0 is the known build");
    BuildId b = kKnownBuild;
    b.versionLS = 1;
    Check(!IsKnownBuild(b), "gate: another file version, unknown");
    b = kKnownBuild;
    b.timestamp += 1;
    Check(!IsKnownBuild(b), "gate: another PE time, unknown");
    b = kKnownBuild;
    b.imageSize = 0x6C30000;
    Check(!IsKnownBuild(b), "gate: another image size, unknown");
    Check(!IsKnownBuild(BuildId{}), "gate: nothing read, unknown");
    BuildId unknown = kKnownBuild;
    unknown.versionMS = 0x0001000A;  // 1.10

    const ImageLayout img = SmallImage();

    // ---- The known build: each signature at its place.
    {
        const auto code = BaseCode();
        const AddressTable t = Resolve(img, code.data(), kKnownBuild, g_defs, 3);
        Check(t.knownBuild, "known: the table says so");
        Check(At(t, Addr::CSCamera).state == AddrState::Ok && At(t, Addr::CSCamera).rva == 0x4100 &&
                  std::strcmp(At(t, Addr::CSCamera).why, "signature at its place") == 0,
              "known: a global, OK at its place");
        Check(At(t, Addr::CSCameraVtable).state == AddrState::Ok && At(t, Addr::CSCameraVtable).rva == 0x3200,
              "known: a vtable, OK");
        Check(At(t, Addr::PerspCameraVtable).state == AddrState::Ok && At(t, Addr::PerspCameraVtable).rva == 0x3300,
              "known: no signature, trusted on the known build");
        Check(t.Get(Addr::CSCamera) == kImageBase + 0x4100, "known: the absolute address");
        Check(!t.Has(Addr::WorldChrMan) && t.Get(Addr::WorldChrMan) == 0, "an address not resolved: missing, 0");
    }
    // ---- An unknown build with the same code: found by scan, same address; no signature, missing.
    {
        const auto code = BaseCode();
        const AddressTable t = Resolve(img, code.data(), unknown, g_defs, 3);
        Check(!t.knownBuild, "unknown: the table says so");
        Check(At(t, Addr::CSCamera).state == AddrState::Ok &&
                  std::strcmp(At(t, Addr::CSCamera).why, "signature found, same address") == 0,
              "unknown: found by scan, same address: OK");
        Check(At(t, Addr::PerspCameraVtable).state == AddrState::Missing, "unknown: no signature, MISSING");
    }
    // ---- An unknown build where the code and the data moved.
    {
        std::vector<uint8_t> code(0x2000, 0xCC);
        PutRip(code, 0x880, kMov, 0x4180, kTailA, sizeof(kTailA));
        PutRip(code, 0x1200, kLea, 0x3240, kTailB, sizeof(kTailB));
        const AddressTable t = Resolve(img, code.data(), unknown, g_defs, 3);
        Check(At(t, Addr::CSCamera).state == AddrState::Moved && At(t, Addr::CSCamera).rva == 0x4180,
              "moved: the global found at its new place");
        Check(At(t, Addr::CSCameraVtable).state == AddrState::Moved && At(t, Addr::CSCameraVtable).rva == 0x3240,
              "moved: the vtable too");
        // The known build with code that is not where it was (should not happen): the scan still decides.
        const AddressTable k = Resolve(img, code.data(), kKnownBuild, g_defs, 3);
        Check(At(k, Addr::CSCamera).state == AddrState::Moved, "known build, site changed: the scan decides");
    }
    // ---- Missing: not found, found twice, the wrong section, no code.
    {
        std::vector<uint8_t> code(0x2000, 0xCC);
        AddressTable t = Resolve(img, code.data(), unknown, g_defs, 3);
        Check(At(t, Addr::CSCamera).state == AddrState::Missing &&
                  std::strcmp(At(t, Addr::CSCamera).why, "signature not found") == 0,
              "missing: not found");
        code = BaseCode();
        PutRip(code, 0x700, kMov, 0x4100, kTailA, sizeof(kTailA));
        t = Resolve(img, code.data(), unknown, g_defs, 3);
        Check(At(t, Addr::CSCamera).state == AddrState::Missing &&
                  std::strcmp(At(t, Addr::CSCamera).why, "signature found more than once") == 0,
              "missing: found twice (ambiguous)");
        code = BaseCode();
        PutRip(code, 0x100, kMov, 0x3100, kTailA, sizeof(kTailA));  // a "global" now in .rdata
        PutRip(code, 0x300, kLea, 0x4100, kTailB, sizeof(kTailB));  // a "vtable" now in .data
        t = Resolve(img, code.data(), unknown, g_defs, 3);
        Check(At(t, Addr::CSCamera).state == AddrState::Missing &&
                  std::strcmp(At(t, Addr::CSCamera).why, "lands in the wrong section") == 0,
              "missing: a global outside the writable data");
        Check(At(t, Addr::CSCameraVtable).state == AddrState::Missing, "missing: a vtable outside the read-only data");
        PutRip(code, 0x100, kMov, 0x1800, kTailA, sizeof(kTailA));  // into the code
        t = Resolve(img, code.data(), unknown, g_defs, 3);
        Check(At(t, Addr::CSCamera).state == AddrState::Missing, "missing: never an address in the code");
        t = Resolve(img, nullptr, kKnownBuild, g_defs, 3);
        Check(At(t, Addr::CSCamera).state == AddrState::Missing && At(t, Addr::PerspCameraVtable).state == AddrState::Ok,
              "no code read: signed addresses missing, the unsigned one trusted on the known build");
        AddressDef bad[1] = {{Addr::CSCamera, "bad", AddrKind::Global, 0x4100, {"48 8G", {3, 7}, 0x1100}, "test"}};
        t = Resolve(img, BaseCode().data(), kKnownBuild, bad, 1);
        Check(At(t, Addr::CSCamera).state == AddrState::Missing, "missing: a signature that does not parse");
    }

    // ---- The real registry.
    {
        const AddressDef* d = Defs();
        const ImageLayout ac6 = bridgetest::Ac6Layout();
        bool order = true, parse = true, site = true, section = true, opcode = true, rvas = true;
        for (int i = 0; i < kAddrCount; ++i) {
            order &= static_cast<int>(d[i].id) == i && d[i].name && d[i].source;
            if (!d[i].sig.pattern) continue;
            Pattern p;
            parse &= ParsePattern(d[i].sig.pattern, &p) && p.length >= 12;
            // The disp32 is wildcarded, and the opcode matches the kind: a load for a global, a lea else.
            const bool counter = d[i].kind == AddrKind::Counter;
            for (int k = 3; k < 7; ++k) parse &= !p.fixed[k + counter];
            const uint8_t want = d[i].kind == AddrKind::Global ? 0x8B : 0x8D;
            // A counter: `lock xadd [rip+disp32], reg`, with the operand one byte further on.
            if (counter) opcode &= p.bytes[0] == 0xF0 && p.bytes[1] == 0x0F && p.bytes[2] == 0xC1 && (p.bytes[3] & 0xC7) == 0x05 && p.fixed[3];
            else opcode &= (p.bytes[0] == 0x48 || p.bytes[0] == 0x4C) && p.bytes[1] == want && (p.bytes[2] & 0xC7) == 0x05;
            const Section* text = ac6.PlainText();
            site &= d[i].sig.siteRva >= text->rva && d[i].sig.siteRva + p.length <= text->rva + text->size;
            const Section* s = ac6.At(ac6.base + d[i].rva);
            section &= s && !(s->flags & kSecCode) &&
                       ((d[i].kind == AddrKind::Vtable) == !(s->flags & kSecWrite));
        }
        rvas &= d[static_cast<int>(Addr::CSCamera)].rva == 0x4E09E80 &&
                d[static_cast<int>(Addr::CSCameraVtable)].rva == 0x37D4200 &&
                d[static_cast<int>(Addr::PerspCameraVtable)].rva == 0x38D7050 &&
                d[static_cast<int>(Addr::WorldChrMan)].rva == 0x4E0F598;
        Check(order, "registry: in Addr order, named, with sources");
        Check(parse, "registry: every signature parses, 12+ bytes, operand wildcarded");
        Check(opcode, "registry: a RIP-relative load for each global, a lea for each vtable and table, a locked add for each counter");
        Check(site, "registry: every signature's place is in the plain .text, never Arxan's second one");
        Check(section, "registry: globals and tables in .data, vtables in .rdata (1.9.0.0's layout)");
        Check(rvas, "registry: the RVAs the probe and camwrite measured");
        int signedCount = 0;
        for (int i = 0; i < kAddrCount; ++i) signedCount += d[i].sig.pattern ? 1 : 0;
        Check(signedCount == kAddrCount, "registry: every address has a signature");
    }

    // ---- Features from the table.
    {
        AddressTable t;
        t.knownBuild = true;
        t.base = kImageBase;
        for (auto& r : t.at) r.state = AddrState::Ok;
        const AddressDef* d = Defs();
        uint32_t mask = Available(t, d);
        Check(mask == (1u << kFeatureCount) - 1, "features: all on with every address OK on the known build");
        t.at[static_cast<int>(Addr::PerspCameraVtable)].state = AddrState::Missing;
        mask = Available(t, d);
        Check(!(mask & Bit(Feature::CameraRead)) && !(mask & Bit(Feature::CameraWrite)) && (mask & Bit(Feature::PlayerRead)),
              "features: a missing camera vtable turns off the camera, nothing else");
        Check(WhyOff(kFeatureDefs[0], t, d) == "perspective camera vtable missing", "features: why, in one phrase");
        t.at[static_cast<int>(Addr::PerspCameraVtable)].state = AddrState::Moved;
        t.knownBuild = false;
        mask = Available(t, d);
        Check((mask & Bit(Feature::CameraRead)) && !(mask & Bit(Feature::CameraWrite)),
              "features: an unknown build keeps reads on (moved is fine) and writes off");
        Check(WhyOff(kFeatureDefs[1], t, d).find("known build") != std::string::npos, "features: and says why");
        t.at[static_cast<int>(Addr::HkaSkeletonVtable)].state = AddrState::Missing;
        mask = Available(t, d);
        Check((mask & Bit(Feature::PlayerRead)) && !(mask & Bit(Feature::BodyRead)), "features: the body needs the skeleton too");

        t.at[static_cast<int>(Addr::CSCamera)].rva = 0x4E09E80;
        const std::string line = AddressLine(d[0], t.at[0]);
        Check(line == "CSCamera OK at +0x4E09E80 ()", "log: an OK line");
        Resolved mv;
        mv.state = AddrState::Moved;
        mv.rva = 0x4E0A000;
        mv.why = "signature found at a new address";
        Check(AddressLine(d[0], mv) == "CSCamera MOVED to +0x4E0A000 (signature found at a new address; 1.9.0.0 had +0x4E09E80)",
              "log: a MOVED line");
        const std::string status = StatusText(t, d, "1.10.0.0", "0.0.1");
        Check(status.find("NOT the known build") != std::string::npos && status.find("camera write: OFF") != std::string::npos &&
                  status.find("camera read: on") != std::string::npos && status.find("hkaSkeleton vtable MISSING") != std::string::npos,
              "status file: the build, the features and the addresses");
    }

    std::printf("%s\n", bridgetest::g_failures ? "FAILED" : "all passed");
    return bridgetest::g_failures ? 1 : 0;
}
