#pragma once

// The launcher's window (docs/LAUNCHER-DESIGN.md): opens it on a page, or draws a page into a picture without it.

#include <windows.h>

#include <string>

namespace rv::ui {

struct ShellWords {
    std::wstring page;     // --page or --shot NAME; "Home.NotInstalled" shows Home at that stage (a picture only)
    std::wstring picture;  // --shot's file; for the page "all": a folder for every page at 100, 150 and 200 percent
    int percent = 100;     // the screen's scaling in the picture
    bool tall = false;     // the picture is as high as the page, so all of it can be seen
};

int RunShell(HINSTANCE instance, const ShellWords& words);

// Empty when the picture was made and nothing in it is cut off; else what is wrong. Starts, asks and changes nothing.
std::wstring ShotPage(const ShellWords& words);

}  // namespace rv::ui
