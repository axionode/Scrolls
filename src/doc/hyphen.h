#pragma once
// Automatic hyphenation (ADR-0029): where a word may be broken at the end of a line. Russian by rules, English by
// the patterns of American English built into the program. Nothing is read from disk or sent anywhere.
#include <vector>

#include "core/u16.h"

namespace sc::doc {

// Offsets inside text before which a line may break with a hyphen, ascending. Russian and English words get
// points; a word that already carries a soft hyphen (U+00AD) or a hyphen keeps the author's choice.
void hyphenPoints(const Text& text, std::vector<uint32_t>& out);

}  // namespace sc::doc
