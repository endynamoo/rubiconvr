#pragma once

// The graphics cards as Windows' DXGI lists them (Card.h decides about them). Only read.

#include <vector>

#include "launcher/Card.h"

namespace rv::card {

std::vector<Card> Cards();  // a few milliseconds; not on the window's thread

}  // namespace rv::card
