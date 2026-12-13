#include "core/markdown.h"

#include <cwctype>

#include "core/text.h"

namespace sc {

static void parseInline(std::wstring_view s, MdLine& out) {
    std::wstring t;
    unsigned style = 0;
    int spanStart = 0;
    auto flush = [&]() {
        int n = (int)t.size() - spanStart;
        if (n > 0 && style) out.spans.push_back({spanStart, n, style});
        spanStart = (int)t.size();
    };
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c == L'\\' && i + 1 < s.size()) { t += s[++i]; continue; }
        if (c == L'`') {
            bool closes = (style & MdCode) || s.find(L'`', i + 1) != std::wstring_view::npos;
            if (closes) { flush(); style ^= MdCode; continue; }
        }
        if (!(style & MdCode)) {
            if (c == L'*' && i + 1 < s.size() && s[i + 1] == L'*') {
                bool closes = (style & MdBold) || s.find(L"**", i + 2) != std::wstring_view::npos;
                if (closes) { flush(); style ^= MdBold; ++i; continue; }
            }
            if (c == L'~' && i + 1 < s.size() && s[i + 1] == L'~') {
                bool closes = (style & MdStrike) || s.find(L"~~", i + 2) != std::wstring_view::npos;
                if (closes) { flush(); style ^= MdStrike; ++i; continue; }
            }
            if (c == L'*' || c == L'_') {
                bool wordInner = c == L'_' && i > 0 && iswalnum(s[i - 1]) && i + 1 < s.size() && iswalnum(s[i + 1]);
                bool opening = !(style & MdItalic);
                bool next = i + 1 < s.size() && s[i + 1] != L' ';
                bool closes = !opening || (next && s.find(c, i + 1) != std::wstring_view::npos);
                if (!wordInner && closes) { flush(); style ^= MdItalic; continue; }
            }
        }
        t += c;
    }
    flush();
    out.text = std::move(t);
}

std::vector<MdLine> mdParse(std::wstring_view src) {
    std::vector<MdLine> out;
    auto lines = splitLines(src);
    bool inCode = false;
    for (int li = 0; li < (int)lines.size(); ++li) {
        const std::wstring& raw = lines[li];
        MdLine L;
        L.srcLine = li;
        std::wstring_view s = raw;
        size_t lead = 0;
        while (lead < s.size() && s[lead] == L' ') ++lead;
        std::wstring_view body = s.substr(lead);
        if (body.substr(0, 3) == L"```") { inCode = !inCode; continue; }
        if (inCode) { L.kind = MdKind::Code; L.text = raw; out.push_back(std::move(L)); continue; }
        if (body.empty()) { L.kind = MdKind::Blank; out.push_back(std::move(L)); continue; }
        L.indent = (int)std::min<size_t>(lead / 2, 2);
        auto starts = [&](std::wstring_view p) { return body.substr(0, p.size()) == p; };
        if (body == L"---" || body == L"***" || body == L"___") { L.kind = MdKind::Rule; out.push_back(std::move(L)); continue; }
        std::wstring_view rest = body;
        if (starts(L"### ")) { L.kind = MdKind::H3; rest = body.substr(4); }
        else if (starts(L"## ")) { L.kind = MdKind::H2; rest = body.substr(3); }
        else if (starts(L"# ")) { L.kind = MdKind::H1; rest = body.substr(2); }
        else if (starts(L"> ")) { L.kind = MdKind::Quote; rest = body.substr(2); }
        else {
            std::wstring_view b = body;
            bool bullet = false;
            if (b.size() >= 2 && (b[0] == L'-' || b[0] == L'*' || b[0] == L'+') && b[1] == L' ') { b = b.substr(2); bullet = true; }
            if (b.size() >= 3 && b[0] == L'[' && (b[1] == L' ' || b[1] == L'x' || b[1] == L'X') && b[2] == L']' &&
                (b.size() == 3 || b[3] == L' ')) {
                L.kind = MdKind::Check;
                L.checked = b[1] != L' ';
                rest = b.size() > 3 ? b.substr(4) : std::wstring_view();
            } else if (bullet) {
                L.kind = MdKind::Bullet;
                rest = b;
            } else {
                size_t k = 0;
                while (k < body.size() && k < 4 && body[k] >= L'0' && body[k] <= L'9') ++k;
                if (k > 0 && k + 1 < body.size() && (body[k] == L'.' || body[k] == L')') && body[k + 1] == L' ') {
                    L.kind = MdKind::Number;
                    L.number = std::stoi(std::wstring(body.substr(0, k)));
                    rest = body.substr(k + 2);
                }
            }
        }
        parseInline(rest, L);
        out.push_back(std::move(L));
    }
    return out;
}

std::wstring mdToggleCheck(std::wstring_view src, int srcLine) {
    auto lines = splitLines(src);
    if (srcLine < 0 || srcLine >= (int)lines.size()) return std::wstring(src);
    std::wstring& l = lines[srcLine];
    size_t p = l.find(L'[');
    if (p != std::wstring::npos && p + 2 < l.size() && l[p + 2] == L']') {
        l[p + 1] = (l[p + 1] == L' ') ? L'x' : L' ';
    }
    std::wstring out;
    for (size_t i = 0; i < lines.size(); ++i) { if (i) out += L'\n'; out += lines[i]; }
    return out;
}

std::wstring mdPlain(std::wstring_view src) {
    std::wstring out;
    for (auto& l : mdParse(src)) {
        if (l.kind == MdKind::Blank || l.kind == MdKind::Rule) continue;
        if (!out.empty()) out += L'\n';
        out += l.text;
    }
    return out;
}

int mdCheckCount(std::wstring_view src, int* done) {
    int n = 0, d = 0;
    for (auto& l : mdParse(src)) if (l.kind == MdKind::Check) { ++n; if (l.checked) ++d; }
    if (done) *done = d;
    return n;
}

}  // namespace sc
