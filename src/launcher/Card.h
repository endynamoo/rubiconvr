#pragma once

// Which graphics card this PC has, and which upscalers it can use. The cards come from DXGI (CardWin.cpp); what is decided about them is
// here, without Windows code (tests/addon_selftest.cpp).
//
// RTX or GTX: DXGI tells the maker (the PCI vendor's number) and the name the driver gives the card, and NVIDIA writes it into that name:
// every card with DLSS's processors has the word RTX in it ("GeForce RTX 3090", "RTX A4000", "TITAN RTX"). GTX, GT and MX cards have none.
// Any other name of NVIDIA's (a Quadro, a card newer than this list) is not decided here: DLSS is offered, and the mod asks NVIDIA's own
// library on the headset's card, which is the only sure answer.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rv::card {

inline constexpr uint32_t kNvidia = 0x10DE, kAmd = 0x1002, kIntel = 0x8086;  // PCI

struct Card {
    uint32_t vendor = 0;  // 0: not known
    std::wstring name;    // "NVIDIA GeForce RTX 3090"
    uint64_t memory = 0;  // its own, in bytes
    bool software = false;
};

// The card the game and the headset use. A laptop has two; the one with memory of its own is it.
inline Card Pick(const std::vector<Card>& cards) {
    Card best;
    for (const Card& c : cards) {
        if (!c.software && (!best.vendor || c.memory > best.memory)) best = c;
    }
    return best;
}

namespace detail {
inline std::vector<std::wstring> Words(std::wstring_view name) {  // in small letters
    std::vector<std::wstring> words(1);
    for (const wchar_t c : name) {
        const bool letter = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
        if (letter) words.back() += c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
        else if (!words.back().empty()) words.emplace_back();
    }
    if (words.back().empty()) words.pop_back();
    return words;
}
inline bool Digits(std::wstring_view s) {
    for (const wchar_t c : s)
        if (c < L'0' || c > L'9') return false;
    return !s.empty();
}
}  // namespace detail

enum class Dlss { Yes, No, Unsure };  // Unsure: it is offered, and the mod finds out

inline Dlss DlssOn(const Card& c) {
    if (!c.vendor) return Dlss::Unsure;  // DXGI said nothing: the mod knows better
    if (c.vendor != kNvidia) return Dlss::No;
    for (const std::wstring& w : detail::Words(c.name)) {
        if (w == L"rtx") return Dlss::Yes;
        if (w == L"gtx" || w == L"gt" || w == L"gts" || (w.starts_with(L"mx") && detail::Digits(std::wstring_view(w).substr(2)))) return Dlss::No;
    }
    return Dlss::Unsure;
}

// AMD's driver gives FSR 4 to the RX 9000 cards; every other card, of any maker, gets the FSR 3.1 in AMD's DLL (docs/UPSCALE.md).
inline bool Fsr4On(const Card& c) {
    if (c.vendor != kAmd) return false;
    const std::vector<std::wstring> words = detail::Words(c.name);
    for (size_t i = 0; i + 1 < words.size(); ++i) {
        if (words[i] == L"rx" && words[i + 1].size() >= 4 && words[i + 1][0] == L'9' && detail::Digits(std::wstring_view(words[i + 1]).substr(0, 4))) return true;
    }
    return false;
}

// "GeForce RTX 3090": without its maker, for a sentence. Empty when there is no name.
inline std::wstring ShortName(const Card& c) {
    std::wstring_view n = c.name;
    for (const std::wstring_view maker : {std::wstring_view(L"NVIDIA "), std::wstring_view(L"AMD "), std::wstring_view(L"Intel(R) "), std::wstring_view(L"Intel ")}) {
        if (n.starts_with(maker)) n.remove_prefix(maker.size());
    }
    return std::wstring(n);
}

// --- What this card gets, for the list of upscalers ------------------------------------------------------------------------------------

inline std::wstring FsrLine(const Card& c) {
    const std::wstring name = ShortName(c);
    if (!c.vendor || name.empty()) return L"AMD's, for every card: FSR 4 on a Radeon RX 9000, FSR 3.1 on all others.";
    if (Fsr4On(c)) return L"AMD's. Your " + name + L" gets FSR 4.";
    return L"AMD's, for every card. Your " + name + L" gets FSR 3.1; FSR 4 needs a Radeon RX 9000.";
}

inline std::wstring NoDlssLine(const Card& c) {
    const std::wstring name = ShortName(c);
    return L"NVIDIA's, for its RTX cards only." + (name.empty() ? std::wstring{} : L" Yours is a " + name + L".");
}

}  // namespace rv::card
