#pragma once

// A call into somebody else's DLL that must not end the game (docs/UPSCALE.md "When AMD's file throws"). AMD's upscaler throws a C++ int when
// Direct3D refuses it something (no memory left, a texture it cannot take, a lost device), and reads through a null pointer after some of
// these; NVIDIA's says nothing about it. Either would go through our code, which has no handler, and end the process.
//
// Guarded runs `call` and says what came out of it. Its frames are unwound as the compiler that made them wrote them: after a C++ exception
// their locks and objects are cleaned up, after a fault (an access violation) not surely, so the DLL is not to be called again then.
// A debugger's messages, a full stack and everything not named below go on as before.

#include <windows.h>

namespace rv {

enum class Threw { No = 0, Exception, Fault };

namespace guarded {

inline constexpr DWORD kCppException = 0xE06D7363;

inline int Filter(DWORD code, DWORD* out) {
    switch (code) {
        case kCppException:
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_IN_PAGE_ERROR:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_DATATYPE_MISALIGNMENT:
        case EXCEPTION_NONCONTINUABLE_EXCEPTION:
        case 0xC06D007E:  // a delay-loaded DLL that is not there
        case 0xC06D007F:  // ... or lacks a function
            *out = code;
            return EXCEPTION_EXECUTE_HANDLER;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// Alone in a function without objects of its own: the compiler wants it so.
template <class Call>
__declspec(noinline) DWORD Run(Call& call) {
    DWORD code = 0;
    __try {
        call();
    } __except (Filter(GetExceptionCode(), &code)) {
    }
    return code;
}

}  // namespace guarded

// `code`: the exception's, for the log.
template <class Call>
Threw Guarded(Call&& call, DWORD* code = nullptr) {
    const DWORD c = guarded::Run(call);
    if (code) *code = c;
    return !c ? Threw::No : c == guarded::kCppException ? Threw::Exception : Threw::Fault;
}

inline const char* ThrewText(Threw t) { return t == Threw::No ? "nothing" : t == Threw::Exception ? "an exception" : "a fault"; }

}  // namespace rv
