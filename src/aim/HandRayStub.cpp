// The stand-in for the hands' rays (aim/HandRay.h) until feat/hand-aim-ray is merged: no ray, ever. On that merge
// delete this file and its line in CMakeLists.txt.
#include "aim/HandRay.h"

namespace rv::aim {

bool LatestRay(int, HandRay* out) {
    if (out) *out = HandRay{};
    return false;
}

}  // namespace rv::aim
