#pragma once
// List numbering and "Lists to dashes" (ADR-0008). Portable.
#include <vector>

#include "doc/model.h"

namespace sc::doc {

struct ListOptions {
    char16_t dash = 0x2013;     // short dash; also '-', 0x2014, 0x2022
    int numbered = 0;           // 0 to dashes, 1 freeze numbers as text, 2 leave numbered lists
    bool typed = true;          // recognise markers typed by hand
    bool keepNesting = true;    // nested levels keep an indent
    int32_t indentStep = 340;   // twips per level
};

struct ListResult {
    int converted = 0;          // all paragraphs turned into dash lines
    int typed = 0;              // of them, with hand-typed markers
};

// Labels drawn in front of list paragraphs ("•", "1.", "a)"), empty for non-list blocks.
std::vector<Text> listLabels(const std::vector<Block>& blocks);
Text numberLabel(ListKind kind, int n, int level);

// Length of a hand-typed list marker at the start of the text including the following spaces, 0 if none.
// numbered receives true for "1.", "a)" style markers.
int typedMarker(const Text& t, bool* numbered = nullptr);

ListResult listsToDashes(std::vector<Block>& blocks, const ListOptions& o);

// Markdown-style typed markers to real lists (cleanup mode B): "- x", "* x", "1. x".
int typedToRealLists(std::vector<Block>& blocks, uint32_t& nextListId);

}  // namespace sc::doc
