#pragma once
// Markdown-lite (ADR-0009): headings, lists, checkboxes, quotes, rules, code, bold/italic/strike/code spans.
#include <string>
#include <string_view>
#include <vector>

namespace sc {

enum class MdKind { Para, H1, H2, H3, Bullet, Number, Check, Quote, Rule, Code, Blank };
enum MdStyle : unsigned { MdBold = 1, MdItalic = 2, MdStrike = 4, MdCode = 8 };

struct MdSpan {
    int start = 0, len = 0;
    unsigned style = 0;
};

struct MdLine {
    MdKind kind = MdKind::Para;
    int indent = 0;        // list nesting 0..2
    bool checked = false;
    int number = 0;        // for numbered lists
    int srcLine = 0;       // index of the source line
    std::wstring text;     // display text, markers removed
    std::vector<MdSpan> spans;
};

std::vector<MdLine> mdParse(std::wstring_view src);
std::wstring mdToggleCheck(std::wstring_view src, int srcLine);
std::wstring mdPlain(std::wstring_view src);   // text without markers, lines joined by '\n'
int mdCheckCount(std::wstring_view src, int* done);

}  // namespace sc
