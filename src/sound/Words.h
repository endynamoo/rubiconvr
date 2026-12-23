#pragma once
// The sound words of a settings file shared with other parts (rubiconvr_holsters.txt, rubiconvr_blade.txt): `sound
// on|off` (where there is a recorded set: `made` for the other one), and numbers. Whatever else is in the file is the others' to judge. Pure: carry_sound_selftest.
#include <algorithm>
#include <cstdlib>
#include <string>
#include <string_view>

namespace rv::sound {

struct Word {
    const char* name;
    float* value;
    float most;  // 0..most
};

// The numbers as the file says, the rest as they were; false in `on` for `sound off`. `made`: this part has two sets. What it could
// not read, or "".
inline std::string ReadWords(std::string_view text, bool* on, const Word* words, int count, bool* made = nullptr) {
    std::string errors;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    int lineNo = 0;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        ++lineNo;
        line = line.substr(0, line.find('#'));
        std::string w[2];
        int n = 0;
        for (size_t i = 0; i < line.size();) {
            const size_t from = line.find_first_not_of(" \t\r", i);
            if (from == std::string_view::npos) break;
            i = std::min(line.size(), line.find_first_of(" \t\r", from));
            if (n < 2) {
                w[n] = line.substr(from, i - from);
                for (char& c : w[n]) {
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                }
            }
            ++n;
        }
        if (n == 0) continue;
        auto wrong = [&](const std::string& what) { errors += (errors.empty() ? "line " : "; line ") + std::to_string(lineNo) + ": " + what; };
        if (w[0] == "sound") {
            if (n == 2 && (w[1] == "on" || (made && w[1] == "made"))) {
                *on = true;
                if (made) *made = w[1] == "made";
            }
            else if (n == 2 && w[1] == "off") *on = false;
            else wrong(made ? "sound takes on, off or made (how loud: volume)" : "sound takes on or off (how loud: volume)");
            continue;
        }
        for (int i = 0; i < count; ++i) {
            if (w[0] != words[i].name) continue;
            char* rest = nullptr;
            const float v = std::strtof(w[1].c_str(), &rest);
            if (n == 2 && !w[1].empty() && !*rest && v >= 0 && v <= words[i].most) *words[i].value = v;
            else wrong(std::string(words[i].name) + " takes a number from 0 to " + std::to_string(static_cast<int>(words[i].most)));
        }
    }
    return errors;
}

}  // namespace rv::sound
