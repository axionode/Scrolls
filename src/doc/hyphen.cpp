#include "doc/hyphen.h"

namespace sc::doc {
namespace {

// Classes of the rule set of P. Khristov as revised by Dymchenko and Varsanofiev: a vowel, a consonant,
// and the letters that never start a part (й, ь, ъ).
enum Cls : uint8_t { None = 0, Vowel, Cons, Sign };

char16_t lowerRu(char16_t c) {
    if (c >= 0x0410 && c <= 0x042F) return (char16_t)(c + 0x20);
    if (c == 0x0401) return 0x0451;
    return c;
}

Cls cls(char16_t c) {
    c = lowerRu(c);
    if (c == 0x0451) return Vowel;                                   // ё
    if (c < 0x0430 || c > 0x044F) return None;
    switch (c) {
        case 0x0430: case 0x0435: case 0x0438: case 0x043E: case 0x0443: case 0x044B: case 0x044D: case 0x044E: case 0x044F: return Vowel;
        case 0x0439: case 0x044C: case 0x044A: return Sign;
        default: return Cons;
    }
}

bool wordJoiner(char16_t c) { return c == 0x00AD || c == u'-' || c == 0x2011 || c == u'\'' || c == 0x2019; }

// w: one word of Russian letters, n >= 4. Marks ok[i] where a break before letter i is allowed.
void wordPoints(const char16_t* w, int n, std::vector<uint8_t>& ok) {
    ok.assign((size_t)n, 0);
    std::vector<Cls> c((size_t)n);
    for (int i = 0; i < n; ++i) c[(size_t)i] = cls(w[i]);
    auto at = [&](int i) { return i >= 0 && i < n ? c[(size_t)i] : None; };
    auto V = [&](int i) { return at(i) == Vowel; };
    auto C = [&](int i) { return at(i) == Cons; };
    auto L = [&](int i) { return at(i) != None; };
    for (int i = 1; i < n; ++i) {
        bool hit = false;
        if (at(i - 1) == Sign && L(i) && L(i + 1)) hit = true;                               // х-лл
        else if (V(i - 1) && V(i) && L(i + 1)) hit = true;                                   // г-гл
        else if (V(i - 2) && C(i - 1) && C(i) && V(i + 1)) hit = true;                       // гс-сг
        else if (C(i - 2) && V(i - 1) && C(i) && V(i + 1)) hit = true;                       // сг-сг
        else if (V(i - 2) && C(i - 1) && C(i) && C(i + 1) && V(i + 2)) hit = true;           // гс-ссг
        else if (V(i - 3) && C(i - 2) && C(i - 1) && C(i) && C(i + 1) && V(i + 2)) hit = true;   // гсс-ссг
        if (!hit) continue;
        if (i < 2 || n - i < 2) continue;                    // at least two letters on each line
        if (at(i) == Sign || lowerRu(w[i]) == 0x044B) continue;   // a part does not start with й, ь, ъ, ы
        bool lv = false, rv = false;                         // each part has a vowel
        for (int k = 0; k < i; ++k) lv = lv || V(k);
        for (int k = i; k < n; ++k) rv = rv || V(k);
        if (lv && rv) ok[(size_t)i] = 1;
    }
}

}  // namespace

void hyphenPoints(const Text& text, std::vector<uint32_t>& out) {
    out.clear();
    const int n = (int)text.size();
    std::vector<uint8_t> ok;
    int i = 0;
    while (i < n) {
        if (cls(text[(size_t)i]) == None) { ++i; continue; }
        int a = i;
        while (i < n && cls(text[(size_t)i]) != None) ++i;
        // A word joined to other letters, digits or a hyphen is left alone: a compound has its own break at the
        // hyphen, a soft hyphen is the author's choice, a mixed word is a name or a code.
        auto glued = [&](int k) {
            if (k < 0 || k >= n) return false;
            char16_t ch = text[(size_t)k];
            return wordJoiner(ch) || (ch >= u'0' && ch <= u'9') || (ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z');
        };
        if (i - a < 4 || glued(a - 1) || glued(i)) continue;
        // an abbreviation in capitals is not broken
        bool caps = true;
        for (int k = a; k < i; ++k) caps = caps && lowerRu(text[(size_t)k]) != text[(size_t)k];
        if (caps) continue;
        wordPoints(text.data() + a, i - a, ok);
        for (int k = 1; k < i - a; ++k)
            if (ok[(size_t)k]) out.push_back((uint32_t)(a + k));
    }
}

}  // namespace sc::doc
