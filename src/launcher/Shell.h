#pragma once

// The launcher's window (docs/LAUNCHER-DESIGN.md): opens it on a page, or draws a page into a picture without it.

#include <windows.h>

#include <string>

namespace rv::ui {

struct ShellWords {
    // --page or --shot NAME. For a picture only: "Home.NotInstalled" shows Home at that stage, "Home.Getting" with those made-up values
    // (Page::Example), and "+Upscaling" after it presses that first ("Home.Other+Upscaling": the list is open).
    std::wstring page;
    std::wstring picture;  // --shot's file; for the page "all": a folder for every page at 100, 150 and 200 percent
    int percent = 100;     // the screen's scaling in the picture
    bool tall = false;     // the picture is as high as the page, so all of it can be seen
    int width = 0, height = 0;  // the window's inside at 100 percent; 0: as at the first start
};

int RunShell(HINSTANCE instance, const ShellWords& words);

// Empty when the picture was made and nothing in it is cut off; else what is wrong. Starts, asks and changes nothing.
std::wstring ShotPage(const ShellWords& words);

}  // namespace rv::ui
