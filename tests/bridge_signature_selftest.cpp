// The game bridge's signatures (src/bridge/Signature.h): the pattern parser, the scan, and resolving a
// RIP-relative operand, on fake code bytes. Run:
//   build\bin\bridge_signature_selftest.exe
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "bridge/Signature.h"
#include "bridge_fake.h"

using namespace rv::bridge;
using bridgetest::Check;

namespace {

// "mov rcx, [rip+disp]" at `at` naming `targetRva`, in a buffer whose first byte is at `baseRva`.
void PutMovRcx(std::vector<uint8_t>& code, size_t at, uint32_t baseRva, uint32_t targetRva, uint8_t tail) {
    const uint8_t head[] = {0x48, 0x8B, 0x0D};
    std::memcpy(code.data() + at, head, 3);
    const int32_t disp = static_cast<int32_t>(targetRva - (baseRva + at + 7));
    std::memcpy(code.data() + at + 3, &disp, 4);
    const uint8_t rest[] = {0x48, 0x8D, 0x97, tail, 0x00};
    std::memcpy(code.data() + at + 7, rest, 5);
}

}  // namespace

int main() {
    Pattern p;
    Check(ParsePattern("48 8B 0D ?? ?? ?? ?? 48 8D 97 E0 00", &p) && p.length == 12, "parse: 12 bytes");
    Check(p.fixed[0] && p.bytes[0] == 0x48 && !p.fixed[3] && !p.fixed[6] && p.fixed[7] && p.bytes[11] == 0x00,
          "parse: bytes and wildcards in place");
    Check(ParsePattern("4c 8d 05 ? ? ? ?", &p) && p.length == 7 && p.bytes[0] == 0x4C && !p.fixed[4],
          "parse: lower case, single '?'");
    Check(ParsePattern("  48  8B ", &p) && p.length == 2, "parse: extra spaces");
    Check(!ParsePattern("48 8G", &p), "parse: not hex, refused");
    Check(!ParsePattern("488B", &p), "parse: bytes without a space, refused");
    Check(!ParsePattern("?? ??", &p), "parse: only wildcards, refused");
    Check(!ParsePattern("", &p) && !ParsePattern(nullptr, &p), "parse: empty, refused");
    std::string big;
    for (int i = 0; i < kMostPatternBytes + 1; ++i) big += "90 ";
    Check(!ParsePattern(big.c_str(), &p), "parse: too long, refused");

    // A fake code section at RVA 0x1000 with filler and two sites.
    const uint32_t textRva = 0x1000;
    std::vector<uint8_t> code(0x4000, 0xCC);
    for (size_t i = 0; i < code.size(); i += 7) code[i] = 0x48;  // many partial matches of the first byte
    PutMovRcx(code, 0x123, textRva, 0x4E09E80, 0xE0);
    PutMovRcx(code, 0x2345, textRva, 0x4E09E80, 0xF0);

    Pattern sig;
    ParsePattern("48 8B 0D ?? ?? ?? ?? 48 8D 97 E0 00", &sig);
    ScanResult s = Scan(code.data(), code.size(), sig);
    Check(s.hits == 1 && s.first == 0x123, "scan: one site, found");
    uint32_t target = 0;
    Check(ResolveRip(code.data() + s.first, code.size() - s.first, textRva + 0x123, RipOperand{}, &target) &&
              target == 0x4E09E80,
          "resolve: the RIP-relative operand names the slot");

    Pattern loose;
    ParsePattern("48 8B 0D ?? ?? ?? ?? 48 8D 97", &loose);
    s = Scan(code.data(), code.size(), loose, 5);
    Check(s.hits == 2 && s.first == 0x123, "scan: a looser pattern matches both, counted");
    s = Scan(code.data(), code.size(), loose, 1);
    Check(s.hits == 1, "scan: counting stops at `most`");

    Pattern absent;
    ParsePattern("48 8B 0D ?? ?? ?? ?? 48 8D 97 E0 01", &absent);
    Check(Scan(code.data(), code.size(), absent).hits == 0, "scan: no match");

    // A pattern whose fixed run starts after a wildcard, at the very start and the very end.
    std::vector<uint8_t> edge = {0xAA, 0x01, 0x02, 0x03, 0xBB, 0xCC, 0x04, 0x05};
    Pattern e1;
    ParsePattern("?? 01 02 03", &e1);
    s = Scan(edge.data(), edge.size(), e1);
    Check(s.hits == 1 && s.first == 0, "scan: a leading wildcard at offset 0");
    Pattern e2;
    ParsePattern("CC 04 05", &e2);
    s = Scan(edge.data(), edge.size(), e2);
    Check(s.hits == 1 && s.first == 5, "scan: a match ending at the last byte");
    Pattern e3;
    ParsePattern("04 05 ??", &e3);
    Check(Scan(edge.data(), edge.size(), e3).hits == 0, "scan: no match running past the end");
    Check(Scan(nullptr, 10, e1).hits == 0 && Scan(edge.data(), 2, e1).hits == 0, "scan: no data, or too short");
    Check(MatchAt(edge.data(), edge.size(), 1, e1) == false && MatchAt(edge.data(), edge.size(), 0, e1),
          "match at: exact offsets");

    // A negative displacement, and operands out of range.
    std::vector<uint8_t> back(16, 0x90);
    const uint8_t lea[] = {0x48, 0x8D, 0x05};
    std::memcpy(back.data(), lea, 3);
    const int32_t disp = -0x100;
    std::memcpy(back.data() + 3, &disp, 4);
    Check(ResolveRip(back.data(), back.size(), 0x2000, RipOperand{}, &target) && target == 0x2000 + 7 - 0x100,
          "resolve: a backwards operand");
    Check(!ResolveRip(back.data(), back.size(), 0x10, RipOperand{}, &target), "resolve: before RVA 0, refused");
    Check(!ResolveRip(back.data(), 5, 0x2000, RipOperand{}, &target), "resolve: the operand cut short, refused");
    Check(!ResolveRip(back.data(), back.size(), 0x2000, RipOperand{3, 5}, &target), "resolve: a bad operand shape, refused");
    // An operand followed by an immediate ("cmp qword [rip+x], 0": the instruction ends 1 byte later).
    Check(ResolveRip(back.data(), back.size(), 0x2000, RipOperand{3, 8}, &target) && target == 0x2000 + 8 - 0x100,
          "resolve: the instruction's end counts, not the operand's");

    std::printf("%s\n", bridgetest::g_failures ? "FAILED" : "all passed");
    return bridgetest::g_failures ? 1 : 0;
}
