#pragma once

// The places of the game's button pictures (ui/IconFind.h has the lines' form): numbers measured in the game by the probe
// (docs/BUTTON-ICONS.md, "What the probe found") and written by tools/icon_sheet.py. Rectangles and hashes, no picture of the game's.
// `atlas` lines in rubiconvr_icons.txt stand in for all of these.

namespace rv::icons {

// AC6 1.9.0.0, run83 (2026-12-22): one sheet with every button in cells of 60 x 60, those of an Xbox pad twice over, byte for byte the same. The
// first of each pair is the one the game was seen to draw. The PlayStation pads' in the same sheet stay as they are.
inline constexpr const char* kPlaces =
    "atlas 1024 512 98\n"
    "place LB 0 128 60 60 97609317b12866e0\n"
    "place LB 576 280 60 60 97609317b12866e0\n"
    "place LT 0 192 60 60 7f4c0b632bb993e2\n"
    "place LT 576 344 60 60 7f4c0b632bb993e2\n"
    "place L3 0 256 60 60 8f0f82a2777a7fe5\n"
    "place L3 576 408 60 60 8f0f82a2777a7fe5\n"
    "place View 0 64 60 60 de97317cc5c59431\n"
    "place View 576 216 60 60 de97317cc5c59431\n"
    "place RB 852 0 60 60 a6732c1edd938792\n"
    "place RB 960 216 60 60 a6732c1edd938792\n"
    "place RT 916 0 60 60 23341d0eac1ff2de\n"
    "place RT 704 280 60 60 23341d0eac1ff2de\n"
    "place R3 576 64 60 60 18c7128cc7f8a725\n"
    "place R3 704 344 60 60 18c7128cc7f8a725\n"
    "place A 832 64 60 60 c8f0e83b28c09035\n"
    "place A 896 256 60 60 c8f0e83b28c09035\n"
    "place X 896 64 60 60 60c81e9797c460ed\n"
    "place X 960 280 60 60 60c81e9797c460ed\n"
    "place B 960 88 60 60 9924a8cb45fc01aa\n"
    "place B 768 344 60 60 9924a8cb45fc01aa\n"
    "place Y 576 152 60 60 256e591ff2740688\n"
    "place Y 768 408 60 60 256e591ff2740688\n"
    "place Menu 896 320 60 60 96d6c2d5b292c294\n"
    "place Menu 832 320 60 60 96d6c2d5b292c294\n"
    "place LStick 0 320 60 60 f2ab1cacbb675afe\n"
    "place LStick 640 128 60 60 f2ab1cacbb675afe\n"
    "place LUp 64 128 60 60 3e22ab7a892ce40b\n"
    "place LUp 960 152 60 60 3e22ab7a892ce40b\n"
    "place LDown 0 384 60 60 d358f5fc0ac52ac6\n"
    "place LDown 704 128 60 60 d358f5fc0ac52ac6\n"
    "place LLeft 0 448 60 60 734959e3258d1315\n"
    "place LLeft 768 128 60 60 734959e3258d1315\n"
    "place LRight 84 0 60 60 5546265eb462f3c2\n"
    "place LRight 896 128 60 60 5546265eb462f3c2\n"
    "place LUpDown 64 192 60 60 b21f3ef47d46b23d\n"
    "place LUpDown 640 216 60 60 b21f3ef47d46b23d\n"
    "place LLeftRight 64 64 60 60 cb6fa10db070dd4f\n"
    "place LLeftRight 832 128 60 60 cb6fa10db070dd4f\n"
    "place RStick 640 64 60 60 0a7de70cceab4dea\n"
    "place RStick 704 408 60 60 0a7de70cceab4dea\n"
    "place RUpDown 768 64 60 60 15708627701e07e6\n"
    "place RUpDown 832 256 60 60 15708627701e07e6\n"
    "place RLeftRight 704 64 60 60 dca2d313532a47f3\n"
    "place RLeftRight 768 256 60 60 dca2d313532a47f3\n"
    "place DPad 128 128 60 60 f76631f306d4504d\n"
    "place DPad 896 192 60 60 f76631f306d4504d\n"
    "place DUp 128 64 60 60 c25588ebe006c2c6\n"
    "place DUp 768 192 60 60 c25588ebe006c2c6\n"
    "place DDown 64 256 60 60 f3e4bf9e0e15a19e\n"
    "place DDown 640 280 60 60 f3e4bf9e0e15a19e\n"
    "place DLeft 64 320 60 60 9278d801c71a6f6c\n"
    "place DLeft 640 344 60 60 9278d801c71a6f6c\n"
    "place DRight 64 448 60 60 07cddeeddee5c1ec\n"
    "place DRight 704 192 60 60 07cddeeddee5c1ec\n"
    "place DUpDown 148 0 60 60 4d31be7d8cccbf89\n"
    "place DUpDown 832 192 60 60 4d31be7d8cccbf89\n"
    "place DLeftRight 64 384 60 60 e800c42902e05fb1\n"
    "place DLeftRight 640 408 60 60 e800c42902e05fb1\n";

}  // namespace rv::icons
