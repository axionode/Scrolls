#pragma once
// Formatting profiles: "As in file", "Classic", custom themes like Nordic (ADR-0006). Portable.
#include <string>
#include <vector>

#include "core/json.h"
#include "doc/model.h"

namespace sc::doc {

struct StyleDef {
    std::string font = "Times New Roman";
    int32_t size = 240;              // 1/20 pt
    bool bold = false, italic = false, underline = false;
    int64_t color = -1;              // -1 = profile text color
    Align align = Align::Left;
    int32_t spaceBefore = 0, spaceAfter = 120, lineSpacing = 115, firstLine = 0, indentL = 0;
    bool keepNext = false;
    int64_t shade = -1;              // paragraph background (Code), -1 none
};

struct Profile {
    std::string id = "classic", name = "Classic";
    bool builtin = true;
    uint32_t paper = 0xFFFFFF, text = 0x000000, link = 0x1A56A8, separator = 0x000000, heading = 0x000000;
    StyleDef styles[(int)StyleId::Count];
    int32_t listIndent = 360;        // twips per list level
    int widowLines = 2;
    bool darkPaper() const;
};

Profile classicProfile();
Profile nordicProfile();
// A theme changes colours and the paper only: fonts, sizes, spacing and alignment stay those of Classic,
// so switching the theme never moves a line of the document.
Profile themeColors(const Profile& theme);
json::Value profileToJson(const Profile& p);
bool profileFromJson(const json::Value& v, Profile& out);

struct ResolvedChar {
    std::string font;
    int32_t size = 240;              // 1/20 pt
    bool bold = false, italic = false, underline = false, strike = false;
    int vert = 0;
    uint32_t color = 0;
    int64_t highlight = -1;
    bool link = false;
};
ResolvedChar resolveChar(const Profile& p, StyleId s, const CharFmt& f);

struct ResolvedPara {
    Align align = Align::Left;
    int32_t indentL = 0, indentR = 0, firstLine = 0, spaceBefore = 0, spaceAfter = 0;   // twips
    int32_t lineSpacing = 100;       // percent
    bool keepNext = false, keepLines = false, pageBreakBefore = false;
    int64_t shade = -1;
};
ResolvedPara resolvePara(const Profile& p, const Block& b);

// print-friendly colours for export from a dark profile (ADR-0006): paper white, light text dark
uint32_t printColor(const Profile& p, uint32_t c);
double contrast(uint32_t a, uint32_t b);
uint32_t shadeOn(uint32_t paper, uint32_t c);      // display-only: a cell background on a dark sheet, same hue, a dark tone
uint32_t readableOn(uint32_t paper, uint32_t c);   // display-only lightness flip for low contrast colours

}  // namespace sc::doc
