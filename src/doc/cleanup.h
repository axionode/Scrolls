#pragma once
// Document cleanup (ADR-0007): "Clean to plain text" (mode A) and "Clean, keep formatting" (mode B). Portable.
#include <vector>

#include "doc/lists.h"
#include "doc/model.h"

namespace sc::doc {

enum class Rule : int {
    S1ZeroWidth = 0, S2Tags, S3Bidi, S4SoftHyphen, S5Controls, S6Spaces, S7MixedScripts,
    W1MultiSpace, W2EdgeSpace, W3PunctSpace, W4TabToSpace, W5MultiTab, W6LineBreaks,
    P1Empty, P2JoinLines, P3Dehyphen,
    M1Markdown, M2Html, M3TypedMarkers, M4RealLists,
    F1CharFmt, F2KeepSupSub, F3Styles, F4KeepHeadings, F5ParaFmt, F6Links, F11Classic,
    T1EmDash, T2SpacedHyphen, T3Quotes, T4Ellipsis,
    Count
};

struct RuleInfo {
    Rule id;
    const char* key;      // stable id for presets and string tables
    int8_t inA, inB;      // default: 1 on, 0 off, -1 not used in that mode
};
const RuleInfo& ruleInfo(Rule r);

struct CleanupOptions {
    bool modeA = true;
    bool on[(int)Rule::Count] = {};
    ListOptions lists;
    bool latinCurly = true;       // T3: Latin quotes “” (false: straight)
    bool ellipsisToDots = true;   // T4 direction: … -> ...
    bool linkKeepUrl = false;     // F6: keep the address in brackets
};
CleanupOptions cleanupDefaults(bool modeA);

struct CleanupReport {
    int count[(int)Rule::Count] = {};
    int total() const;
};

struct CleanupResult {
    std::vector<Block> blocks;
    CleanupReport report;
    bool applyClassic = false;    // caller switches the document profile (F11)
};

// Cleans whole paragraphs. Blocks keep their ids; joined paragraphs keep the first id; removed ones disappear.
// newId provides ids for blocks created by the cleanup (separators from Markdown "---").
CleanupResult runCleanup(const std::vector<Block>& in, const CleanupOptions& o, uint64_t (*newId)(void*), void* ctx,
                         uint32_t& nextListId);

}  // namespace sc::doc
