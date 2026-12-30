#pragma once
// Automatic hyphenation (ADR-0029): where a word may be broken at the end of a line. Rules only, no dictionary.
#include <vector>

#include "core/u16.h"

namespace sc::doc {

// Offsets inside text before which a line may break with a hyphen, ascending. Only Russian words get points;
// a word that already carries a soft hyphen (U+00AD) or a hyphen keeps the author's choice.
void hyphenPoints(const Text& text, std::vector<uint32_t>& out);

}  // namespace sc::doc
