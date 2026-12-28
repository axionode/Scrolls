#include "editor/spell.h"

#include <windows.h>

#include <algorithm>

#include "editor/assets.h"
#include "hunspell.h"

namespace sc::editor {

namespace {

bool isLetter(char32_t c) {
    if (c < 128) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7) return true;
    if (c >= 0x0400 && c <= 0x052F) return true;
    if (c >= 0x0300 && c <= 0x036F) return true;   // combining accents (ударение)
    return false;
}
bool isDigit16(char16_t c) { return c >= u'0' && c <= u'9'; }
bool isInner(char16_t c) { return c == u'\'' || c == 0x2019 || c == u'-' || c == 0x2011; }
bool isCyr(char16_t c) { return c >= 0x0400 && c <= 0x052F; }
bool isLat(char16_t c) { return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= 0xC0 && c <= 0x24F); }
bool isUpper(char16_t c) { return (c >= u'A' && c <= u'Z') || (c >= 0x410 && c <= 0x42F) || c == 0x401 || (c >= 0xC0 && c <= 0xDE); }

std::string u8(const Text& t) { return utf8Of(t); }

bool writeAll(const std::wstring& path, const Bytes& data) {
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &w, nullptr) && w == data.size();
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

uint64_t fileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return UINT64_MAX;
    return ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
}

std::string longPath(const std::wstring& p) { return "\\\\?\\" + utf8Of(textOfWide(p)); }

}  // namespace

Speller& speller() {
    static Speller s;
    return s;
}

Speller::~Speller() {
    if (loader_.joinable()) loader_.join();
    for (auto*& h : h_) if (h) { Hunspell_destroy(h); h = nullptr; }
}

void Speller::start(const std::wstring& dataDir, const std::string& userWords) {
    if (loader_.joinable()) return;
    size_t p = 0;
    while (p < userWords.size()) {
        size_t e = userWords.find('\n', p);
        if (e == std::string::npos) e = userWords.size();
        std::string w = userWords.substr(p, e - p);
        if (!w.empty() && w.back() == '\r') w.pop_back();
        if (!w.empty()) { pendingUser_.push_back(w); user_.insert(textOf(w)); }
        p = e + 1;
    }
    loader_ = std::thread([this, dir = dataDir + L"\\dict"] { load(dir); });
}

void Speller::load(std::wstring dir) {
    CreateDirectoryW(dir.c_str(), nullptr);
    static const struct { const char* name; Lang lang; } map[] = {{"ru_RU", Ru}, {"en_US", En}, {"cs_CZ", Cs}};
    for (auto& d : dictAssets()) {
        Lang lang = LangCount;
        for (auto& m : map) if (!strcmp(m.name, d.name)) lang = m.lang;
        if (lang == LangCount) continue;
        std::wstring base = dir + L"\\" + wideOf(textOf(d.name));
        bool ok = true;
        for (auto [id, ext] : {std::pair<int, const wchar_t*>{d.affId, L".aff"}, {d.dicId, L".dic"}}) {
            std::wstring path = base + ext;
            if (fileSize(path) == assetSize(id)) continue;   // already unpacked
            Bytes data;
            if (!loadAsset(id, data) || !writeAll(path, data)) ok = false;
        }
        if (!ok) continue;
        h_[lang] = Hunspell_create(longPath(base + L".aff").c_str(), longPath(base + L".dic").c_str());
    }
    for (auto& w : pendingUser_)
        for (auto* h : h_) if (h) Hunspell_add(h, w.c_str());
    ready_ = true;
    rev_++;
}

void Speller::setLang(Lang l, bool on) {
    if (langOn[l] == on) return;
    langOn[l] = on;
    words_.clear();
    rev_++;
}

bool Speller::checkWord(const Text& w) {
    bool cyr = false, lat = false;
    for (char16_t c : w) { cyr |= isCyr(c); lat |= isLat(c); }
    if (cyr && lat) return false;   // mixed alphabets inside one word are always an error (ADR-0015)
    std::string s = u8(w);
    if (cyr) return !langOn[Ru] || !h_[Ru] || Hunspell_spell(h_[Ru], s.c_str()) != 0;
    bool anyLat = false;
    for (Lang l : {En, Cs}) {
        if (!langOn[l] || !h_[l]) continue;
        anyLat = true;
        if (Hunspell_spell(h_[l], s.c_str()) != 0) return true;
    }
    return !anyLat;
}

bool Speller::correct(const Text& word) {
    if (!ready_ || word.empty()) return true;
    if (user_.count(word) || ignored_.count(word)) return true;
    auto it = words_.find(word);
    if (it != words_.end()) return it->second;
    bool ok = checkWord(word);
    if (!ok && word.find_first_of(u"-‑") != Text::npos) {
        // hyphenated compounds: correct when every part is
        ok = true;
        size_t p = 0;
        while (ok && p <= word.size()) {
            size_t e = word.find_first_of(u"-‑", p);
            if (e == Text::npos) e = word.size();
            Text part = word.substr(p, e - p);
            if (part.size() >= 2 && !checkWord(part) && !user_.count(part)) ok = false;
            p = e + 1;
        }
    }
    if (words_.size() > 200000) words_.clear();
    words_[word] = ok;
    return ok;
}

namespace {
// Russian spelling slips Hunspell ranks poorly: unstressed vowels and voiced/voiceless consonants
// ("дагавор" -> "договор"). Returns the alternatives for one letter, empty when none.
const char16_t* russianAlternatives(char16_t c) {
    switch (c) {
        case u'а': return u"о";
        case u'о': return u"а";
        case u'е': return u"иёя";
        case u'и': return u"еы";
        case u'я': return u"еи";
        case u'ё': return u"е";
        case u'ы': return u"и";
        case u'б': return u"п";
        case u'п': return u"б";
        case u'д': return u"т";
        case u'т': return u"д";
        case u'г': return u"к";
        case u'к': return u"г";
        case u'з': return u"с";
        case u'с': return u"з";
        case u'в': return u"ф";
        case u'ф': return u"в";
        case u'ж': return u"ш";
        case u'ш': return u"ж";
        default: return nullptr;
    }
}
char16_t lower16(char16_t c) {
    if (c >= 0x410 && c <= 0x42F) return (char16_t)(c + 0x20);
    if (c == 0x401) return 0x451;
    if (c >= u'A' && c <= u'Z') return (char16_t)(c + 32);
    return c;
}
char16_t upperFirst(char16_t c) {
    if (c >= 0x430 && c <= 0x44F) return (char16_t)(c - 0x20);
    if (c == 0x451) return 0x401;
    if (c >= u'a' && c <= u'z') return (char16_t)(c - 32);
    return c;
}
}  // namespace

std::vector<Text> Speller::suggest(const Text& word, int max) {
    std::vector<Text> out;
    if (!ready_) return out;
    bool cyr = false;
    for (char16_t c : word) cyr |= isCyr(c);
    if (cyr && h_[Ru] && langOn[Ru] && word.size() <= 24) {
        // one or two letter swaps from the table, fewest changes first
        bool cap = !word.empty() && isUpper(word[0]);
        Text low = word;
        for (auto& ch : low) ch = lower16(ch);
        std::vector<size_t> pos;
        for (size_t i = 0; i < low.size(); ++i) if (russianAlternatives(low[i])) pos.push_back(i);
        auto accept = [&](Text cand) {
            if ((int)out.size() >= max) return;
            if (cap) cand[0] = upperFirst(cand[0]);
            if (std::find(out.begin(), out.end(), cand) != out.end()) return;
            if (Hunspell_spell(h_[Ru], u8(cand).c_str())) out.push_back(cand);
        };
        for (size_t a = 0; a < pos.size(); ++a)
            for (const char16_t* r = russianAlternatives(low[pos[a]]); *r; ++r) {
                Text c1 = low;
                c1[pos[a]] = *r;
                accept(c1);
            }
        for (size_t a = 0; a < pos.size() && (int)out.size() < max; ++a)
            for (size_t b = a + 1; b < pos.size(); ++b)
                for (const char16_t* r1 = russianAlternatives(low[pos[a]]); *r1; ++r1)
                    for (const char16_t* r2 = russianAlternatives(low[pos[b]]); *r2; ++r2) {
                        Text c2 = low;
                        c2[pos[a]] = *r1;
                        c2[pos[b]] = *r2;
                        accept(c2);
                    }
        if (out.size() < 2 && cap) {
            // Hunspell suggests better for the lower-case form of a capitalised word
            char** list = nullptr;
            int n = Hunspell_suggest(h_[Ru], &list, u8(low).c_str());
            for (int i = 0; i < n && (int)out.size() < max; ++i) {
                Text t = textOf(list[i]);
                if (!t.empty()) t[0] = upperFirst(t[0]);
                if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
            }
            if (list) Hunspell_free_list(h_[Ru], &list, n);
        }
    }
    std::string s = u8(word);
    auto from = [&](Hunhandle* h) {
        if (!h || (int)out.size() >= max) return;
        char** list = nullptr;
        int n = Hunspell_suggest(h, &list, s.c_str());
        for (int i = 0; i < n && (int)out.size() < max; ++i) {
            Text t = textOf(list[i]);
            if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
        }
        if (list) Hunspell_free_list(h, &list, n);
    };
    if (cyr) { if (langOn[Ru]) from(h_[Ru]); }
    else {
        bool czech = false;
        for (char16_t c : word) czech |= (c == 0x159 || c == 0x158 || c == 0x16F || c == 0x11B || c == 0x165 || c == 0x10F || c == 0x148 || c == 0x10D || c == 0x161 || c == 0x17E);
        Lang order[2] = {czech ? Cs : En, czech ? En : Cs};
        for (Lang l : order) if (langOn[l]) from(h_[l]);
    }
    return out;
}

void Speller::addWord(const Text& word) {
    if (word.empty()) return;
    user_.insert(word);
    std::string s = u8(word);
    if (ready_) for (auto* h : h_) if (h) Hunspell_add(h, s.c_str());
    words_.erase(word);
    rev_++;
}

void Speller::ignore(const Text& word) {
    ignored_.insert(word);
    rev_++;
}

std::string Speller::userWordsText() const {
    std::vector<std::string> v;
    for (auto& w : user_) v.push_back(utf8Of(w));
    std::sort(v.begin(), v.end());
    std::string out;
    for (auto& w : v) { out += w; out += '\n'; }
    return out;
}

const std::vector<SpellRange>& Speller::check(const doc::Block& b) {
    static const std::vector<SpellRange> none;
    if (!enabled || !ready_ || !b.isText() || b.style == doc::StyleId::Code || b.text.empty()) return none;
    Cached& c = cache_[b.id];
    if (c.version == b.version && c.rev == rev_ && c.version != 0) return c.ranges;
    c.version = b.version;
    c.rev = rev_;
    c.ranges.clear();
    const Text& t = b.text;
    // characters inside links are never checked
    std::vector<bool> link(t.size(), false);
    {
        int p = 0;
        for (auto& r : b.runs) {
            if (!r.fmt.link.empty()) for (int k = p; k < p + r.len && k < (int)t.size(); ++k) link[(size_t)k] = true;
            p += r.len;
        }
    }
    size_t i = 0;
    while (i < t.size()) {
        int len = 1;
        char32_t cp = codePointAt(t, i, &len);
        if (!isLetter(cp) && !isDigit16(t[i])) { i += (size_t)len; continue; }
        size_t s = i, e = i;
        bool digits = false, lnk = false;
        while (e < t.size()) {
            int l2 = 1;
            char32_t c2 = codePointAt(t, e, &l2);
            if (isLetter(c2)) { lnk |= link[e]; e += (size_t)l2; continue; }
            if (isDigit16(t[e])) { digits = true; e++; continue; }
            if (t[e] == 0x00AD && e > s) { e++; continue; }   // a soft hyphen is inside its word, not a break
            if (isInner(t[e]) && e + 1 < t.size() && e > s) {
                int l3 = 1;
                if (isLetter(codePointAt(t, e + 1, &l3))) { e++; continue; }
            }
            break;
        }
        i = e;
        while (e > s && t[e - 1] == 0x00AD) --e;
        size_t n = e - s;
        if (digits || lnk || n < 2) continue;
        // e-mail, web addresses and file names: neighbours give them away
        if (s > 0 && (t[s - 1] == u'@' || t[s - 1] == u'/' || t[s - 1] == u'\\' || t[s - 1] == u'.' || t[s - 1] == u'_')) continue;
        if (e < t.size() && (t[e] == u'@' || t[e] == u'_' || t[e] == u'/' || t[e] == u'\\' || ((t[e] == u'.' || t[e] == u':') && e + 1 < t.size() && isLetter(t[e + 1])))) continue;
        Text w = t.substr(s, n);
        // soft hyphens (places where a word may be split at the end of a line) are not letters of the word:
        // with them every such word of an imported document was underlined as a mistake
        w.erase(std::remove(w.begin(), w.end(), (char16_t)0x00AD), w.end());
        if (w.size() < 2) continue;
        bool allUpper = true;
        int letters = 0;
        for (char16_t ch : w) if (isLetter(ch)) { ++letters; if (!isUpper(ch)) allUpper = false; }
        if (allUpper && letters <= 6) continue;   // abbreviations: ООО, ИНН, NDA
        // camelCase and similar identifiers
        bool innerUpper = false;
        for (size_t k = 1; k < w.size(); ++k) if (isUpper(w[k]) && !isUpper(w[k - 1]) && !isInner(w[k - 1])) innerUpper = true;
        if (innerUpper && !allUpper) continue;
        // strip a trailing apostrophe-like char left by quotes
        if (!correct(w)) c.ranges.push_back({(int)s, (int)e});
    }
    if (cache_.size() > 20000) {
        Cached keep = c;
        cache_.clear();
        cache_[b.id] = keep;
        return cache_[b.id].ranges;
    }
    return c.ranges;
}

bool spellWordAt(const Text& t, int pos, int& s, int& e) {
    if (t.empty()) return false;
    int n = (int)t.size();
    pos = std::clamp(pos, 0, n);
    auto letterAt = [&](int k) { return k >= 0 && k < n && (isLetter(codePointAt(t, (size_t)k)) || (t[(size_t)k] == 0x00AD && k > 0 && k + 1 < n)); };
    auto lowAt = [&](int k) { return k >= 0 && k < n && isLowSurrogate(t[(size_t)k]); };
    int p = pos;
    if (!letterAt(p) && letterAt(p - 1)) p = p - 1;
    if (!letterAt(p) && !lowAt(p)) return false;
    s = p;
    while (s > 0 && (letterAt(s - 1) || lowAt(s - 1) || (isInner(t[(size_t)s - 1]) && letterAt(s - 2)))) --s;
    e = p;
    while (e < n && (letterAt(e) || lowAt(e) || (isInner(t[(size_t)e]) && letterAt(e + 1)))) ++e;
    return e > s;
}

}  // namespace sc::editor
