#pragma once

// A line of somebody else's for our log, without the folders in it: a path on this PC may hold the player's name (C:\Users\...). Of every whole
// path only the last part stays. Pure: tests/checked_dll_selftest.cpp.

#include <string>
#include <string_view>

namespace rv {

inline std::string NoPaths(std::string_view line) {
    const auto slash = [](char c) { return c == '\\' || c == '/'; };
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    // What cannot be in a file's name ends a path; so does a quote before it, if one began it. Spaces are in names: "C:\Users\Jane Doe\x.dll".
    const auto ends = [](char c) { return c == '"' || c == '<' || c == '>' || c == '|' || c == '*' || c == '?' || c == ':' || c == '\'' || c == ',' || c == ';' || static_cast<unsigned char>(c) < 32; };
    std::string out;
    size_t i = 0;
    while (i < line.size()) {
        const bool drive = letter(line[i]) && i + 2 < line.size() && line[i + 1] == ':' && slash(line[i + 2]) && (i == 0 || !letter(line[i - 1]));
        const bool share = slash(line[i]) && i + 2 < line.size() && slash(line[i + 1]) && !slash(line[i + 2]) && (i == 0 || (line[i - 1] != ':' && !slash(line[i - 1])));
        if (!drive && !share) {
            out.push_back(line[i++]);
            continue;
        }
        // To the last separator before the path ends; what follows it is the name, copied as any other text.
        size_t last = i + 2;
        for (size_t k = i + 2; k < line.size() && !ends(line[k]); ++k)
            if (slash(line[k])) last = k;
        out += "...\\";
        i = last + 1;
    }
    return out;
}

}  // namespace rv
