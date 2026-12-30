#include "doc/hyphen.h"

#include <algorithm>
#include <string>
#include <unordered_map>

#include "doc/hyphen_en.inc"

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

// ---- English: the patterns of F. Liang's method (hyph-en-us, third_party/hyphen-en), built into the program.

struct EnTable {
    std::unordered_map<std::string, std::string> pats;   // letters -> digits, one more than letters
    std::unordered_map<std::string, std::string> exc;    // word -> '1' before a letter where it may break
    int longest = 0;
    EnTable() {
        auto each = [](const char* p, auto&& f) {
            while (*p) {
                const char* e = p;
                while (*e && *e != ' ') ++e;
                if (e > p) f(std::string(p, e));
                p = *e ? e + 1 : e;
            }
        };
        each(kHyphEnPatterns, [&](const std::string& w) {
            std::string letters, digits;
            char pending = '0';
            for (char ch : w) {
                if (ch >= '0' && ch <= '9') { pending = ch; continue; }
                letters += ch;
                digits += pending;
                pending = '0';
            }
            digits += pending;
            longest = std::max(longest, (int)letters.size());
            pats.emplace(std::move(letters), std::move(digits));
        });
        each(kHyphEnExceptions, [&](const std::string& w) {
            std::string letters, marks;
            bool brk = false;
            for (char ch : w) {
                if (ch == '-') { brk = true; continue; }
                letters += ch;
                marks += brk ? '1' : '0';
                brk = false;
            }
            exc.emplace(std::move(letters), std::move(marks));
        });
    }
};

const EnTable& enTable() {
    static const EnTable t;
    return t;
}

// w: lower case a..z, n >= 5. ok[i]: a break before letter i is allowed. Two letters stay, three are carried.
void wordPointsEn(const std::string& w, std::vector<uint8_t>& ok) {
    const int n = (int)w.size();
    ok.assign((size_t)n, 0);
    const EnTable& t = enTable();
    // the same words come again and again: the answers are kept (layout runs on one thread)
    static std::unordered_map<std::string, std::vector<uint8_t>> seen;
    if (auto it = seen.find(w); it != seen.end()) { ok = it->second; return; }
    if (seen.size() > 20000) seen.clear();
    struct Keep { const std::string& w; std::vector<uint8_t>& ok; ~Keep() { seen[w] = ok; } } keep{w, ok};
    if (auto it = t.exc.find(w); it != t.exc.end()) {
        for (int i = 2; i <= n - 3; ++i) ok[(size_t)i] = it->second[(size_t)i] == '1';
        return;
    }
    std::string s = "." + w + ".";
    std::vector<char> v(s.size() + 1, '0');   // v[k]: the value between s[k-1] and s[k]
    for (int a = 0; a < (int)s.size(); ++a)
        for (int len = 1; len <= t.longest && a + len <= (int)s.size(); ++len) {
            auto it = t.pats.find(s.substr((size_t)a, (size_t)len));
            if (it == t.pats.end()) continue;
            for (int k = 0; k <= len; ++k) v[(size_t)(a + k)] = std::max(v[(size_t)(a + k)], it->second[(size_t)k]);
        }
    // a break before w[i] is between s[i] and s[i+1]
    for (int i = 2; i <= n - 3; ++i) ok[(size_t)i] = ((v[(size_t)(i + 1)] - '0') & 1) != 0;
}

bool latin(char16_t c) { return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z'); }

}  // namespace

void hyphenPoints(const Text& text, std::vector<uint32_t>& out) {
    out.clear();
    const int n = (int)text.size();
    std::vector<uint8_t> ok;
    int i = 0;
    while (i < n) {
        bool ru = cls(text[(size_t)i]) != None, en = latin(text[(size_t)i]);
        if (!ru && !en) { ++i; continue; }
        auto same = [&](char16_t c) { return ru ? cls(c) != None : latin(c); };
        int a = i;
        while (i < n && same(text[(size_t)i])) ++i;
        // A word joined to letters of the other alphabet, digits or a hyphen is left alone: a compound has its own
        // break at the hyphen, a soft hyphen is the author's choice, a mixed word is a name or a code.
        auto glued = [&](int k) {
            if (k < 0 || k >= n) return false;
            char16_t ch = text[(size_t)k];
            return wordJoiner(ch) || (ch >= u'0' && ch <= u'9') || latin(ch) || cls(ch) != None || ch == u'_' || ch == u'@';
        };
        // a web address, a path, a file name: a dot, a slash or a colon with a letter or a digit right behind it
        auto chained = [&](int k, int step) {
            if (k < 0 || k >= n) return false;
            char16_t ch = text[(size_t)k];
            if (ch != u'.' && ch != u'/' && ch != u'\\' && ch != u':') return false;
            int j = k + step;
            if (j < 0 || j >= n) return false;
            char16_t nx = text[(size_t)j];
            return latin(nx) || (nx >= u'0' && nx <= u'9') || nx == u'/' || nx == u'\\';
        };
        if (i - a < (ru ? 4 : 5) || glued(a - 1) || glued(i) || chained(a - 1, -1) || chained(i, 1)) continue;
        // an abbreviation in capitals is not broken
        bool caps = true;
        std::string low;
        for (int k = a; k < i; ++k) {
            char16_t c = text[(size_t)k];
            if (ru) caps = caps && lowerRu(c) != c;
            else { caps = caps && c <= u'Z'; low += (char)(c <= u'Z' ? c + 32 : c); }
        }
        if (caps) continue;
        if (ru) wordPoints(text.data() + a, i - a, ok);
        else wordPointsEn(low, ok);
        for (int k = 1; k < i - a; ++k)
            if (ok[(size_t)k]) out.push_back((uint32_t)(a + k));
    }
}

}  // namespace sc::doc
