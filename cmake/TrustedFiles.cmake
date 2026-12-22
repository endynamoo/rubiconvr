# How the files we ship are built, so that Windows and virus scanners see what they are (docs/TRUST.md,
# docs/SIGNING.md). tools/check_release_files.ps1 checks every one of these in the built files.
#
# rv_trusted_build(<target> [CET])
#   /guard:cf               Control Flow Guard: indirect calls only go to real functions. Our hooks pass it: a detour's
#                           address is taken in our code, so it is on the list, and safetyhook's trampolines sit in
#                           memory of their own, where every address is allowed. The hook self-tests are built
#                           with it too, so they run under it. (In the game it sleeps: armoredcore6.exe is built without.)
#   /sdl                    More compile-time checks as errors, and stricter stack checks (our code; not the vendored).
#   /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT   The linker's defaults, written down.
#   /DEPENDENTLOADFLAG:0x800   The DLLs we link against load from System32 only: a DLL put beside the launcher
#                           in the Downloads folder is never taken for Windows' own.
#   /Brepro /pathmap        The same source gives the same file, in whatever folder it is built (same compiler, version and commit):
#                           no build time in it (the header's time is a hash), and no trace of the folder's name.
#   /RELEASE                A correct checksum in the header.
#   /PDBALTPATH             If someone builds with symbols, the file names the .pdb without its folder.
#   CET                     /CETCOMPAT, the hardware shadow stack: the launcher only. The mod is marked as not made for
#                           it: safetyhook's mid-function stubs return to an address they put on the stack
#                           themselves, which a shadow stack forbids. (The game's exe decides for its process anyway.)
#
# Left out: SetDefaultDllDirectories (process-wide: in the game it would change how the game finds its own DLLs, in the
# launcher how an OpenXR runtime finds its) and SetDllDirectory (the game would inherit it from the launcher).
file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}" RV_NATIVE_SOURCE)
set(RV_REPRODUCIBLE /Brepro /experimental:deterministic "/pathmap:${RV_NATIVE_SOURCE}=.")

function(rv_trusted_build target)
    cmake_parse_arguments(RV "CET" "" "" ${ARGN})
    target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:/guard:cf;/sdl>"
        "$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<CONFIG:Release>>:${RV_REPRODUCIBLE}>")
    target_link_options(${target} PRIVATE
        /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /DEPENDENTLOADFLAG:0x800
        "/PDBALTPATH:%_PDB%"
        $<IF:$<BOOL:${RV_CET}>,/CETCOMPAT,/CETCOMPAT:NO>
        "$<$<CONFIG:Release>:/Brepro;/RELEASE;/INCREMENTAL:NO>"
    )
endfunction()

# A static library linked into what we ship, its source in `folder`: its code gets the guard too, and no build time or path.
function(rv_trusted_library target folder)
    file(TO_NATIVE_PATH "${folder}" folder)
    target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:/guard:cf>"
        "$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<CONFIG:Release>>:/Brepro;/experimental:deterministic;/pathmap:${folder}=${target}>")
endfunction()
