// RTF import and export (ADR-0009, ADR-0012). Portable. Also used for the clipboard "Rich Text Format".
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <set>

#include "doc/lists.h"
#include "formats/formats.h"
#include "formats/image.h"

namespace sc::fmt {

using namespace doc;

namespace {

// ---------------------------------------------------------------- code pages

const char16_t kCp1250[128] = {
    0x20AC, 0xFFFD, 0x201A, 0xFFFD, 0x201E, 0x2026, 0x2020, 0x2021, 0xFFFD, 0x2030, 0x0160, 0x2039, 0x015A, 0x0164, 0x017D, 0x0179,
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0xFFFD, 0x2122, 0x0161, 0x203A, 0x015B, 0x0165, 0x017E, 0x017A,
    0x00A0, 0x02C7, 0x02D8, 0x0141, 0x00A4, 0x0104, 0x00A6, 0x00A7, 0x00A8, 0x00A9, 0x015E, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x017B,
    0x00B0, 0x00B1, 0x02DB, 0x0142, 0x00B4, 0x00B5, 0x00B6, 0x00B7, 0x00B8, 0x0105, 0x015F, 0x00BB, 0x013D, 0x02DD, 0x013E, 0x017C,
    0x0154, 0x00C1, 0x00C2, 0x0102, 0x00C4, 0x0139, 0x0106, 0x00C7, 0x010C, 0x00C9, 0x0118, 0x00CB, 0x011A, 0x00CD, 0x00CE, 0x010E,
    0x0110, 0x0143, 0x0147, 0x00D3, 0x00D4, 0x0150, 0x00D6, 0x00D7, 0x0158, 0x016E, 0x00DA, 0x0170, 0x00DC, 0x00DD, 0x0162, 0x00DF,
    0x0155, 0x00E1, 0x00E2, 0x0103, 0x00E4, 0x013A, 0x0107, 0x00E7, 0x010D, 0x00E9, 0x0119, 0x00EB, 0x011B, 0x00ED, 0x00EE, 0x010F,
    0x0111, 0x0144, 0x0148, 0x00F3, 0x00F4, 0x0151, 0x00F6, 0x00F7, 0x0159, 0x016F, 0x00FA, 0x0171, 0x00FC, 0x00FD, 0x0163, 0x02D9};

char16_t fromCodePage(unsigned char c, int cp) {
    if (c < 0x80) return c;
    if (cp == 1250) return kCp1250[c - 0x80];
    Encoding e = cp == 1251 ? Encoding::Cp1251 : cp == 866 ? Encoding::Cp866 : cp == 20866 ? Encoding::Koi8r : Encoding::Cp1252;
    Text t = decode(Bytes{c}, e);
    return t.empty() ? u'?' : t[0];
}

int cpOfCharset(int cs) {
    switch (cs) {
        case 204: return 1251;
        case 238: return 1250;
        case 161: return 1253;
        case 162: return 1254;
        case 186: return 1257;
        case 0: return 1252;
        default: return 0;
    }
}

// ---------------------------------------------------------------- reader

enum class Dest { Normal, Skip, FontTable, ColorTable, Stylesheet, Info, InfoField, Pict, FieldInst, FieldResult, ListTable, ListOverride,
                  Header, Footer, ShapeInst, ShapeProp, ShapeName, ShapeValue };

struct RState {
    Dest dest = Dest::Normal;
    CharFmt fmt;
    int font = -1;
    int uc = 1;
    std::string infoKey;
};

struct PictState {
    std::string type;     // png, jpeg, other
    std::string hex;
    Bytes bin;
    int32_t goalW = 0, goalH = 0, scaleX = 100, scaleY = 100, pxW = 0, pxH = 0;
};

// One border of RTF (ADR-0028): \brdrs, \brdrdb, \brdrdash, \brdrdot, \brdrth, \brdrnone; \brdrwN in twips; \brdrcfN.
struct RtfBorder {
    bool set = false;
    int kind = -1;        // -1 no line, else as BorderLine::kind
    int w = 10;           // twips
    int cf = 0;
    bool thick = false;
    BorderLine line() const {
        if (!set || kind < 0) return {};
        return {(uint8_t)std::clamp(w * (thick ? 2 : 1) * 8 / 20, 2, 96), (uint8_t)kind};
    }
};
struct CellBorders { RtfBorder s[4]; };   // top, left, bottom, right

struct RowDef {
    std::vector<int32_t> cellx;
    std::vector<int8_t> vmerge;
    std::vector<int64_t> shade;
    std::vector<CellBorders> borders;
    bool header = false;
};

struct ShapeState {
    bool active = false;
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    bool xPage = true, yPage = false, behind = false;
    uint64_t media = 0;
    std::string propName;
};

class Reader {
public:
    explicit Reader(const Bytes& data) : s_(data) {}

    ImportResult run() {
        ImportResult res;
        if (s_.size() < 5 || memcmp(s_.data(), "{\\rtf", 5) != 0) { res.error = "corrupt"; return res; }
        d_ = &res.doc;
        res_ = &res;
        st_.push_back({});
        parse();
        if (hasCur_ && cur_.length() > 0) finishPara(false);
        // sections: the first goes to the document, every break carries the props of the section after it
        sections_.push_back(sect_);
        // RTF gives the landscape sheet as it lies; the model keeps portrait sizes plus the flag
        for (auto& sp : sections_)
            if (sp.landscape && sp.pageW > sp.pageH) std::swap(sp.pageW, sp.pageH);
        d_->firstSection = sections_[0];
        size_t k = 1;
        for (auto& b : d_->blocks)
            if (b.kind == BlockKind::SectionBreak && k < sections_.size()) b.sect = sections_[k++];
        for (auto& f : pendingFloats_) {
            size_t i = std::min(f.first, d_->blocks.size() - 1);
            Float fl = f.second;
            fl.anchor = d_->blocks.empty() ? 0 : d_->blocks[i].id;
            d_->floats.push_back(fl);
        }
        d_->ensureNotEmpty();
        res.ok = true;
        return res;
    }

private:
    const Bytes& s_;
    size_t i_ = 0;
    Document* d_ = nullptr;
    ImportResult* res_ = nullptr;
    std::vector<RState> st_;
    int ansiCp_ = 1252, defFont_ = 0;
    std::map<int, std::string> fontName_;
    std::map<int, int> fontCp_;
    std::vector<uint32_t> colors_;
    bool colorPending_ = false;
    uint32_t cr_ = 0, cg_ = 0, cb_ = 0;
    int fontEntry_ = -1;
    std::string fontNameBuf_;
    std::map<int, std::string> styleName_;
    int styleEntry_ = -1;
    std::string styleBuf_;
    StyleId paraStyle_ = StyleId::Normal;
    // paragraph being built
    Block cur_;
    bool hasCur_ = false;
    ParaFmt pf_;
    int lsIndex_ = 0, ilvl_ = 0;
    bool intbl_ = false;
    int32_t sl_ = 0;
    bool slMult_ = false;
    // tables
    RowDef rowDef_;
    bool rowDefNew_ = false;
    uint32_t tableId_ = 0, nextTable_ = 1;
    int row_ = -1, cellIdx_ = 0;
    bool lastWasRow_ = false;
    std::vector<Block> cellParas_;   // paragraphs of the cell being built
    // lists
    std::map<int, int> listNfc_;      // listid -> nfc of level 0
    std::map<int, int> lsToList_;     // \ls N -> listid
    int curListId_ = 0, curLevel_ = -1, curLs_ = 0, curNfc_ = -1;
    // sections
    SectionProps sect_, docSect_;
    bool sectSeen_ = false;
    std::vector<SectionProps> sections_;
    // pictures, fields, headers, shapes
    PictState pict_;
    std::string fieldInst_;
    std::string infoText_;
    Text hfText_;                       // the header or footer paragraph being read
    std::vector<HfPara> hfParas_;       // its finished paragraphs
    ShapeState shape_;
    std::string shapeVal_;
    std::vector<std::pair<size_t, Float>> pendingFloats_;
    std::vector<int> infoDate_ = std::vector<int>(5, 0);

    RState& S() { return st_.back(); }

    void parse() {
        while (i_ < s_.size()) {
            u8 c = s_[i_];
            if (c == '{') { st_.push_back(st_.back()); ++i_; onGroupOpen(); continue; }
            if (c == '}') { onGroupClose(); if (st_.size() > 1) st_.pop_back(); ++i_; continue; }
            if (c == '\\') { control(); continue; }
            if (c == '\r' || c == '\n') { ++i_; continue; }
            ++i_;
            text(c);
        }
    }

    void onGroupOpen() {}

    void onGroupClose() {
        RState& s = S();
        Dest parent = st_.size() > 1 ? st_[st_.size() - 2].dest : Dest::Normal;
        if (s.dest == Dest::Pict && parent != Dest::Pict) finishPict(parent);
        else if (s.dest == Dest::FontTable && fontEntry_ >= 0 && parent == Dest::FontTable) flushFont();
        else if (s.dest == Dest::Stylesheet && styleEntry_ >= 0 && parent == Dest::Stylesheet) flushStyle();
        else if (s.dest == Dest::InfoField && parent != Dest::InfoField) flushInfo(s.infoKey);
        else if ((s.dest == Dest::Header || s.dest == Dest::Footer) && parent != s.dest) flushHeader(s.dest == Dest::Header);
        else if (s.dest == Dest::ShapeValue && parent != Dest::ShapeValue) flushShapeProp();
        else if (s.dest == Dest::ShapeInst && parent != Dest::ShapeInst && shape_.active) flushShape();
    }

    void text(u8 c) {
        RState& s = S();
        switch (s.dest) {
            case Dest::Skip: case Dest::ListTable: case Dest::ListOverride: case Dest::ShapeInst: return;
            case Dest::FontTable: if (c != ';') fontNameBuf_ += (char)c; return;
            case Dest::Stylesheet: if (c != ';') styleBuf_ += (char)c; return;
            case Dest::ColorTable:
                if (c == ';') { colors_.push_back(colorPending_ ? (cr_ << 16) | (cg_ << 8) | cb_ : 0xFFFFFFFFu); colorPending_ = false; cr_ = cg_ = cb_ = 0; }
                return;
            case Dest::Pict: if (isxdigit(c)) pict_.hex += (char)c; return;
            case Dest::FieldInst: fieldInst_ += (char)c; return;
            case Dest::ShapeName: shape_.propName += (char)c; return;
            case Dest::ShapeValue: shapeVal_ += (char)c; return;
            default: break;
        }
        emit(fromCodePage(c, codePage()));
    }

    int codePage() {
        RState& s = S();
        auto it = fontCp_.find(s.font >= 0 ? s.font : defFont_);
        if (it != fontCp_.end() && it->second) return it->second;
        return ansiCp_;
    }

    void emit(char16_t ch) {
        RState& s = S();
        if (s.dest == Dest::InfoField) { infoText_ += utf8Of(Text(1, ch)); return; }
        if (s.dest == Dest::Header || s.dest == Dest::Footer) { hfText_ += ch; return; }
        if (s.dest == Dest::FieldInst) { fieldInst_ += (char)ch; return; }
        if (s.dest != Dest::Normal && s.dest != Dest::FieldResult) return;
        if (!hasCur_) startPara();
        CharFmt f = s.fmt;
        if (s.font >= 0) { auto it = fontName_.find(s.font); if (it != fontName_.end()) f.font = it->second; }
        insertText(cur_, cur_.length(), Text(1, ch), f);
    }

    void startPara() {
        cur_ = Block{};
        cur_.kind = BlockKind::Paragraph;
        hasCur_ = true;
    }

    // ends the current paragraph; cellEnd: \cell instead of \par
    void finishPara(bool cellEnd) {
        if (!hasCur_ && !cellEnd && !intbl_) {
            startPara();
        } else if (!hasCur_) {
            startPara();
        }
        Block b = std::move(cur_);
        hasCur_ = false;
        b.id = d_->newId();
        b.pf = pf_;
        if (sl_ != 0) b.pf.lineSpacing = slMult_ ? std::clamp((int)std::lround(std::abs(sl_) * 100.0 / 240), 50, 400) : kUnset;
        b.style = paraStyle_;
        if (curLs_ > 0) {
            int nfc = curNfc_;
            auto it = lsToList_.find(curLs_);
            if (it != lsToList_.end()) {
                auto jt = listNfc_.find(it->second);
                if (jt != listNfc_.end()) nfc = jt->second;
            }
            ListKind k = ListKind::Bullet;
            if (nfc == 0) k = ListKind::Decimal;
            else if (nfc == 4) k = ListKind::LowerLetter;
            else if (nfc == 3) k = ListKind::UpperLetter;
            else if (nfc == 2) k = ListKind::LowerRoman;
            else if (nfc == 1) k = ListKind::UpperRoman;
            b.list.kind = k;
            b.list.id = (uint32_t)(curLs_ + 1000);
            b.list.level = (uint8_t)std::clamp(ilvl_, 0, 8);
            b.pf.indentL = b.pf.firstLine = kUnset;
        }
        normalizeRuns(b);
        b.pf.ruleTop = pBdr_[0].line();
        b.pf.ruleBottom = pBdr_[1].line();
        if (const RtfBorder& cb = pBdr_[1].line().on() ? pBdr_[1] : pBdr_[0]; cb.line().on() && cb.cf > 0 && colorAt(cb.cf) > 0) b.pf.ruleColor = colorAt(cb.cf);
        if (border_ >= 0 && b.length() == 0 && !intbl_) {
            Block sep;
            sep.kind = BlockKind::Separator;
            sep.id = b.id;
            sep.sepKind = (int8_t)border_;
            if (lastWasRow_) { tableId_ = 0; lastWasRow_ = false; }
            d_->blocks.push_back(sep);
            return;
        }
        if (intbl_) {
            cellParas_.push_back(std::move(b));
            if (cellEnd) flushCell();
            return;
        }
        if (lastWasRow_) { tableId_ = 0; lastWasRow_ = false; }
        d_->blocks.push_back(std::move(b));
    }

    void flushCell() {
        if (!tableId_) { tableId_ = nextTable_++; row_ = 0; }
        int col = 0;
        for (int k = 0; k < cellIdx_ && k < (int)rowDef_.cellx.size(); ++k) col++;
        int32_t left = cellIdx_ == 0 ? 0 : (cellIdx_ - 1 < (int)rowDef_.cellx.size() ? rowDef_.cellx[(size_t)cellIdx_ - 1] : 0);
        int32_t right = cellIdx_ < (int)rowDef_.cellx.size() ? rowDef_.cellx[(size_t)cellIdx_] : left + 1500;
        int8_t vm = cellIdx_ < (int)rowDef_.vmerge.size() ? rowDef_.vmerge[(size_t)cellIdx_] : 0;
        int64_t sh = cellIdx_ < (int)rowDef_.shade.size() ? rowDef_.shade[(size_t)cellIdx_] : -1;
        if (cellParas_.empty()) { startPara(); Block e = std::move(cur_); hasCur_ = false; e.id = d_->newId(); cellParas_.push_back(e); }
        for (auto& b : cellParas_) {
            b.cell = {tableId_, (uint16_t)row_, (uint16_t)col, 1, vm, std::max(0, right - left), sh, rowDef_.header};
            // a cell has the lines its row definition names, and no others
            CellBorders cb = cellIdx_ < (int)rowDef_.borders.size() ? rowDef_.borders[(size_t)cellIdx_] : CellBorders{};
            BorderLine* to[4] = {&b.cell.bT, &b.cell.bL, &b.cell.bB, &b.cell.bR};
            for (int q = 0; q < 4; ++q) {
                *to[q] = cb.s[q].line();
                if (to[q]->on() && cb.s[q].cf > 0 && colorAt(cb.s[q].cf) > 0) to[q]->color = (int32_t)colorAt(cb.s[q].cf);
            }
            d_->blocks.push_back(std::move(b));
        }
        cellParas_.clear();
        ++cellIdx_;
    }

    void endRow() {
        if (!cellParas_.empty() || hasCur_) finishPara(true);
        if (tableId_) ++row_;
        cellIdx_ = 0;
        lastWasRow_ = true;
        intbl_ = false;
    }

    void flushFont() {
        std::string n = fontNameBuf_;
        while (!n.empty() && (n.back() == ' ' || n.back() == ';')) n.pop_back();
        while (!n.empty() && n.front() == ' ') n.erase(0, 1);
        if (fontEntry_ >= 0 && !n.empty()) fontName_[fontEntry_] = n;
        fontEntry_ = -1;
        fontNameBuf_.clear();
    }

    void flushStyle() {
        std::string n = styleBuf_;
        while (!n.empty() && (n.back() == ' ' || n.back() == ';')) n.pop_back();
        while (!n.empty() && n.front() == ' ') n.erase(0, 1);
        if (styleEntry_ >= 0) styleName_[styleEntry_] = n;
        styleEntry_ = -1;
        styleBuf_.clear();
    }

    void flushInfo(const std::string& key) {
        std::string v = infoText_;
        infoText_.clear();
        while (!v.empty() && (v.back() == ' ')) v.pop_back();
        if (key == "creatim" || key == "revtim" || key == "printim") {
            char buf[32];
            snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:00Z", infoDate_[0], infoDate_[1], infoDate_[2], infoDate_[3], infoDate_[4]);
            if (infoDate_[0] > 1900) {
                std::string k = key == "creatim" ? "created" : key == "revtim" ? "modified" : "printed";
                res_->sourceProps[k] = buf;
            }
            infoDate_.assign(5, 0);
            return;
        }
        if (v.empty()) return;
        static const std::map<std::string, std::string> m = {{"title", "title"}, {"subject", "subject"}, {"author", "author"},
                                                              {"keywords", "keywords"}, {"doccomm", "description"}, {"company", "company"},
                                                              {"operator", "lastModifiedBy"}, {"manager", "manager"}, {"category", "category"}};
        auto it = m.find(key);
        if (it != m.end()) res_->sourceProps[it->second] = v;
    }

    void flushHeader(bool header) {
        hfParas_.push_back({hfText_, pf_.align});
        hfText_.clear();
        applyHeaderFooter(sect_, header, hfParas_);
        hfParas_.clear();
    }

    void finishPict(Dest parent) {
        Bytes data = std::move(pict_.bin);
        if (data.empty()) {
            data.reserve(pict_.hex.size() / 2);
            for (size_t k = 0; k + 1 < pict_.hex.size(); k += 2) {
                auto hv = [](char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
                data.push_back((u8)(hv(pict_.hex[k]) * 16 + hv(pict_.hex[k + 1])));
            }
        }
        PictState p = std::move(pict_);
        pict_ = {};
        if (p.type != "png" && p.type != "jpeg") {
            if (!data.empty()) res_->report.add("images");
            return;
        }
        img::Info info;
        if (!img::probe(data, info)) return;
        Media m;
        m.mime = info.mime;
        m.data = std::move(data);
        m.pxW = info.w;
        m.pxH = info.h;
        uint64_t id = d_->addMedia(std::move(m));
        int32_t w = p.goalW > 0 ? p.goalW : info.w * 15, h = p.goalH > 0 ? p.goalH : info.h * 15;
        w = w * p.scaleX / 100;
        h = h * p.scaleY / 100;
        if (parent == Dest::ShapeValue || shape_.active) { shape_.media = id; return; }
        CharFmt f = S().fmt;
        f.img = id;
        f.imgW = std::max<int32_t>(15, w);
        f.imgH = std::max<int32_t>(15, h);
        if (!hasCur_) startPara();
        insertText(cur_, cur_.length(), Text(1, kObject), f);
    }

    void flushShapeProp() {
        std::string n = shape_.propName, v = shapeVal_;
        shape_.propName.clear();
        shapeVal_.clear();
        if (n == "fBehindDocument") shape_.behind = atoi(v.c_str()) != 0;
    }

    void flushShape() {
        ShapeState sh = shape_;
        shape_ = {};
        if (!sh.media) return;
        Float f;
        f.id = d_->newId();
        f.media = sh.media;
        f.w = std::max(30, sh.right - sh.left);
        f.h = std::max(30, sh.bottom - sh.top);
        f.rule = FloatRule::Here;
        f.x = sh.xPage ? sh.left : sh.left + sect_.marginL;
        f.y = sh.top;
        f.yFromPage = sh.yPage;
        f.behind = sh.behind;
        pendingFloats_.push_back({d_->blocks.size(), f});
    }

    void control() {
        ++i_;
        if (i_ >= s_.size()) return;
        u8 c = s_[i_];
        if (!isalpha(c)) {
            ++i_;
            switch (c) {
                case '\'': {
                    if (i_ + 2 > s_.size()) return;
                    char h[3] = {(char)s_[i_], (char)s_[i_ + 1], 0};
                    i_ += 2;
                    u8 v = (u8)strtol(h, nullptr, 16);
                    RState& s = S();
                    if (s.dest == Dest::FontTable) { fontNameBuf_ += (char)v; return; }
                    if (s.dest == Dest::Stylesheet) { styleBuf_ += (char)v; return; }
                    if (s.dest == Dest::FieldInst) { fieldInst_ += (char)v; return; }
                    if (skipUc_ > 0) { --skipUc_; return; }
                    emit(fromCodePage(v, codePage()));
                    return;
                }
                case '*': starNext_ = true; return;
                case '~': emit(0x00A0); return;
                case '-': emit(0x00AD); return;
                case '_': emit(0x2011); return;
                case '{': case '}': case '\\': emit(c); return;
                case '\r': case '\n': if (S().dest == Dest::Normal) finishPara(false); return;
                case '|': case ':': return;
                default: return;
            }
        }
        std::string word;
        while (i_ < s_.size() && isalpha(s_[i_])) word += (char)s_[i_++];
        bool hasNum = false, neg = false;
        long num = 0;
        if (i_ < s_.size() && (s_[i_] == '-' || isdigit(s_[i_]))) {
            if (s_[i_] == '-') { neg = true; ++i_; }
            while (i_ < s_.size() && isdigit(s_[i_])) { num = num * 10 + (s_[i_] - '0'); ++i_; hasNum = true; if (num > 100000000) num = 100000000; }
            if (neg) num = -num;
        }
        if (i_ < s_.size() && s_[i_] == ' ') ++i_;
        bool star = starNext_;
        starNext_ = false;
        keyword(word, hasNum, (int)num, star);
    }

    bool starNext_ = false;
    int skipUc_ = 0;

    void keyword(const std::string& w, bool hasNum, int n, bool star) {
        RState& s = S();
        // binary data (\binN) inside a picture
        if (w == "bin" && hasNum) {
            size_t k = std::min(s_.size(), i_ + (size_t)std::max(0, n));
            if (s.dest == Dest::Pict) pict_.bin.assign(s_.begin() + (long)i_, s_.begin() + (long)k);
            i_ = k;
            return;
        }
        if (w == "u" && hasNum) {
            int v = n < 0 ? n + 65536 : n;
            RState& st = S();
            if (st.dest == Dest::FontTable) return;
            emit((char16_t)v);
            // skip the fallback characters that follow
            skipFallback(st.uc);
            return;
        }
        if (s.dest == Dest::Skip) return;
        // destinations
        static const std::set<std::string> skipDest = {"footnote", "annotation", "atnid", "atnauthor", "comment", "xmlnstbl", "rsidtbl",
                                                        "generator", "themedata", "colorschememapping", "latentstyles", "datastore",
                                                        "pgdsctbl", "fldtype", "nonshppict", "bkmkstart", "bkmkend", "pnseclvl",
                                                        "listtext", "pntext", "headerl", "footerl", "headerf", "footerf", "ftnsep",
                                                        "ftnsepc", "aftnsep", "aftnsepc", "mmathPr", "xe", "tc", "objdata", "blipuid",
                                                        "revtbl", "protusertbl", "wgrffmtfilter", "passwordhash", "docvar", "userprops",
                                                        "shprslt", "picprop", "hlinkbase", "ud"};
        if (skipDest.count(w)) {
            if (w == "footnote") res_->report.add("footnotes");
            if (w == "annotation") res_->report.add("comments");
            s.dest = Dest::Skip;
            return;
        }
        if (w == "fonttbl") { s.dest = Dest::FontTable; return; }
        if (w == "colortbl") { s.dest = Dest::ColorTable; return; }
        if (w == "stylesheet") { s.dest = Dest::Stylesheet; return; }
        if (w == "info") { s.dest = Dest::Info; return; }
        if (w == "listtable") { s.dest = Dest::ListTable; return; }
        if (w == "listoverridetable") { s.dest = Dest::ListOverride; return; }
        if (w == "pict") { s.dest = Dest::Pict; pict_ = {}; pict_.type = "other"; return; }
        if (w == "shppict") { s.dest = Dest::Normal; return; }
        if (w == "fldinst") { s.dest = Dest::FieldInst; fieldInst_.clear(); return; }
        if (w == "fldrslt") {
            Dest parent = st_.size() > 1 ? st_[st_.size() - 2].dest : Dest::Normal;
            std::string fi = fieldInst_;
            if (parent == Dest::Header || parent == Dest::Footer) {
                // a page number or page count field in a header: the number comes from the layout, not from the cached result
                if (int k = pageFieldKind(fi)) { hfText_ += k == 1 ? kPageField : kPagesField; s.dest = Dest::Skip; }
                else s.dest = parent;
                return;
            }
            s.dest = Dest::FieldResult;
            size_t h = fi.find("HYPERLINK");
            if (h != std::string::npos) {
                size_t q1 = fi.find('"', h), q2 = q1 == std::string::npos ? q1 : fi.find('"', q1 + 1);
                if (q2 != std::string::npos) s.fmt.link = fi.substr(q1 + 1, q2 - q1 - 1);
            }
            return;
        }
        if (w == "header" || w == "headerr") { s.dest = Dest::Header; hfText_.clear(); hfParas_.clear(); return; }
        if (w == "footer" || w == "footerr") { s.dest = Dest::Footer; hfText_.clear(); hfParas_.clear(); return; }
        if (w == "shp") { shape_ = {}; shape_.active = true; return; }
        if (w == "shpinst") { s.dest = Dest::ShapeInst; return; }
        if (w == "sn") { s.dest = Dest::ShapeName; shape_.propName.clear(); return; }
        if (w == "sv") { s.dest = Dest::ShapeValue; shapeVal_.clear(); return; }
        if (s.dest == Dest::Info) {
            static const std::set<std::string> keys = {"title", "subject", "author", "keywords", "doccomm", "company", "operator", "manager",
                                                       "category", "creatim", "revtim", "printim"};
            if (keys.count(w)) { s.dest = Dest::InfoField; s.infoKey = w; infoText_.clear(); return; }
            if (!star) return;
        }
        if (s.dest == Dest::InfoField) {
            if (w == "yr") infoDate_[0] = n;
            else if (w == "mo") infoDate_[1] = n;
            else if (w == "dy") infoDate_[2] = n;
            else if (w == "hr") infoDate_[3] = n;
            else if (w == "min") infoDate_[4] = n;
            return;
        }
        if (star && s.dest != Dest::Pict && s.dest != Dest::ShapeInst && s.dest != Dest::ShapeValue) { s.dest = Dest::Skip; return; }
        switch (s.dest) {
            case Dest::FontTable:
                if (w == "f") { if (fontEntry_ >= 0) flushFont(); fontEntry_ = n; }
                else if (w == "fcharset" && fontEntry_ >= 0) fontCp_[fontEntry_] = cpOfCharset(n);
                else if (w == "cpg" && fontEntry_ >= 0) fontCp_[fontEntry_] = n;
                return;
            case Dest::ColorTable:
                if (w == "red") { cr_ = (uint32_t)n; colorPending_ = true; }
                else if (w == "green") { cg_ = (uint32_t)n; colorPending_ = true; }
                else if (w == "blue") { cb_ = (uint32_t)n; colorPending_ = true; }
                return;
            case Dest::Stylesheet:
                if (w == "s" || w == "cs" || w == "ds" || w == "ts") { if (styleEntry_ >= 0) flushStyle(); styleEntry_ = w == "s" ? n : -1000 - n; }
                return;
            case Dest::ListTable:
                if (w == "listid") listIdNow_ = n, listNfc_[n] = levelNfc_ >= 0 ? levelNfc_ : 23;
                else if (w == "listlevel") ++levelCount_;
                else if (w == "levelnfc" || w == "levelnfcn") { if (levelCount_ <= 1) levelNfc_ = n; }
                else if (w == "list") { levelCount_ = 0; levelNfc_ = -1; }
                return;
            case Dest::ListOverride:
                if (w == "listid") overrideList_ = n;
                else if (w == "ls") lsToList_[n] = overrideList_;
                return;
            case Dest::Pict:
                if (w == "pngblip") pict_.type = "png";
                else if (w == "jpegblip") pict_.type = "jpeg";
                else if (w == "emfblip" || w == "wmetafile" || w == "macpict" || w == "dibitmap" || w == "wbitmap") pict_.type = "other";
                else if (w == "picwgoal") pict_.goalW = n;
                else if (w == "pichgoal") pict_.goalH = n;
                else if (w == "picscalex") pict_.scaleX = std::max(1, n);
                else if (w == "picscaley") pict_.scaleY = std::max(1, n);
                return;
            case Dest::ShapeInst:
                if (w == "shpleft") shape_.left = n;
                else if (w == "shptop") shape_.top = n;
                else if (w == "shpright") shape_.right = n;
                else if (w == "shpbottom") shape_.bottom = n;
                else if (w == "shpbxpage") shape_.xPage = true;
                else if (w == "shpbxmargin" || w == "shpbxcolumn") shape_.xPage = false;
                else if (w == "shpbypage") shape_.yPage = true;
                else if (w == "shpbypara" || w == "shpbymargin") shape_.yPage = false;
                else if (w == "shpfblwtxt") shape_.behind = n != 0;
                return;
            case Dest::FieldInst:
                return;
            default: break;
        }
        bool inHf = s.dest == Dest::Header || s.dest == Dest::Footer;
        // document and section properties
        if (w == "ansicpg") { ansiCp_ = n; return; }
        if (w == "deff") { defFont_ = n; return; }
        auto docProp = [&](int32_t SectionProps::*field) { docSect_.*field = n; if (!sectSeen_) sect_.*field = n; };
        if (w == "hyphauto") { d_->autoHyphen = !hasNum || n != 0; return; }
        if (w == "paperw") { docProp(&SectionProps::pageW); return; }
        if (w == "paperh") { docProp(&SectionProps::pageH); return; }
        if (w == "margl") { docProp(&SectionProps::marginL); return; }
        if (w == "margr") { docProp(&SectionProps::marginR); return; }
        if (w == "margt") { docProp(&SectionProps::marginT); return; }
        if (w == "margb") { docProp(&SectionProps::marginB); return; }
        if (w == "landscape") { docSect_.landscape = true; if (!sectSeen_) sect_.landscape = true; return; }
        if (w == "lndscpsxn") { sect_.landscape = true; return; }
        if (w == "pgwsxn") { sect_.pageW = n; return; }
        if (w == "pghsxn") { sect_.pageH = n; return; }
        if (w == "marglsxn") { sect_.marginL = n; return; }
        if (w == "margrsxn") { sect_.marginR = n; return; }
        if (w == "margtsxn") { sect_.marginT = n; return; }
        if (w == "margbsxn") { sect_.marginB = n; return; }
        if (w == "headery") { sect_.headerDist = n; return; }
        if (w == "footery") { sect_.footerDist = n; return; }
        if (w == "titlepg") { sect_.firstDifferent = true; return; }
        if (w == "sectd") {
            // a section starts from the document page setup
            sect_ = docSect_;
            sectSeen_ = true;
            return;
        }
        if (w == "sect") {
            if (hasCur_) finishPara(false);
            sections_.push_back(sect_);
            Block b;
            b.kind = BlockKind::SectionBreak;
            b.id = d_->newId();
            d_->blocks.push_back(b);
            return;
        }
        if (w == "page" && !inHf) {
            if (hasCur_ && cur_.length() > 0) finishPara(false);
            Block b;
            b.kind = BlockKind::PageBreak;
            b.id = d_->newId();
            d_->blocks.push_back(b);
            return;
        }
        // paragraphs
        if (w == "par") {
            if (inHf) { hfParas_.push_back({hfText_, pf_.align}); hfText_.clear(); return; }
            finishPara(false);
            return;
        }
        if (w == "pard") {
            pf_ = {};
            paraStyle_ = StyleId::Normal;
            sl_ = 0;
            slMult_ = false;
            curLs_ = 0;
            ilvl_ = 0;
            curNfc_ = -1;
            intbl_ = false;
            border_ = -1;
            inBorderB_ = false;
            pBdr_[0] = pBdr_[1] = {};
            bdrTo_ = nullptr;
            return;
        }
        // borders (ADR-0028): a word names the side, the words after it describe its line
        if (w.size() >= 5 && (w.compare(0, 4, "brdr") == 0 || w.compare(0, 6, "clbrdr") == 0 || w == "box")) {
            RtfBorder* side = w == "brdrt" ? &pBdr_[0] : w == "brdrb" ? &pBdr_[1] : w == "clbrdrt" ? &cBdr_.s[0] : w == "clbrdrl" ? &cBdr_.s[1] :
                              w == "clbrdrb" ? &cBdr_.s[2] : w == "clbrdrr" ? &cBdr_.s[3] : nullptr;
            if (side) { *side = {}; side->set = true; bdrTo_ = side; }
            else if (w == "brdrl" || w == "brdrr" || w == "box" || w == "brdrbtw" || w == "brdrbar") bdrTo_ = nullptr;
            else if (bdrTo_) {
                if (w == "brdrs" || w == "brdrhair") bdrTo_->kind = 0;
                else if (w == "brdrth") { bdrTo_->kind = 0; bdrTo_->thick = true; }
                else if (w == "brdrdb") bdrTo_->kind = 1;
                else if (w.compare(0, 8, "brdrdash") == 0) bdrTo_->kind = 2;
                else if (w == "brdrdot") bdrTo_->kind = 3;
                else if (w == "brdrnone" || w == "brdrnil") bdrTo_->kind = -1;
                else if (w == "brdrw") bdrTo_->w = std::max(1, n);
                else if (w == "brdrcf") bdrTo_->cf = n;
            }
            if (w.compare(0, 6, "clbrdr") == 0) return;
        }
        if (w == "brdrb") { inBorderB_ = true; border_ = 0; return; }
        if (w == "brdrt" || w == "brdrl" || w == "brdrr" || w == "box") { inBorderB_ = false; return; }
        if (inBorderB_ && (w == "brdrdb")) { border_ = 2; return; }
        if (inBorderB_ && (w == "brdrth")) { border_ = 1; return; }
        if (inBorderB_ && w == "brdrw" && n >= 30 && border_ == 0) { border_ = 1; return; }
        if (w == "plain") { s.fmt = {}; s.font = -1; return; }
        if (w == "s") {
            auto it = styleName_.find(n);
            std::string nm;
            if (it != styleName_.end()) nm = it->second;
            for (auto& ch : nm) ch = (char)tolower((unsigned char)ch);
            paraStyle_ = StyleId::Normal;
            if (nm == "title") paraStyle_ = StyleId::Title;
            else if (nm.rfind("heading ", 0) == 0 && nm.size() == 9 && nm[8] >= '1' && nm[8] <= '6') paraStyle_ = (StyleId)((int)StyleId::H1 + nm[8] - '1');
            else if (nm == "quote") paraStyle_ = StyleId::Quote;
            return;
        }
        if (w == "ql") { pf_.align = Align::Left; return; }
        if (w == "qc") { pf_.align = Align::Center; return; }
        if (w == "qr") { pf_.align = Align::Right; return; }
        if (w == "qj") { pf_.align = Align::Justify; return; }
        if (w == "li") { pf_.indentL = n; return; }
        if (w == "ri") { pf_.indentR = n; return; }
        if (w == "fi") { pf_.firstLine = n; return; }
        if (w == "sb") { pf_.spaceBefore = n; return; }
        if (w == "sa") { pf_.spaceAfter = n; return; }
        if (w == "sl") { sl_ = n; return; }
        if (w == "slmult") { slMult_ = n != 0; return; }
        if (w == "keepn") { pf_.keepNext = 1; return; }
        if (w == "keep") { pf_.keepLines = 1; return; }
        if (w == "pagebb") { pf_.pageBreakBefore = 1; return; }
        if (w == "ls") { curLs_ = n; return; }
        if (w == "ilvl") { ilvl_ = n; return; }
        if (w == "pnlvlblt") { curLs_ = curLs_ ? curLs_ : 9001; curNfc_ = 23; return; }
        if (w == "pnlvlbody" || w == "pndec") { if (!curLs_) curLs_ = 9002; curNfc_ = 0; return; }
        // tables
        if (w == "trowd") { rowDef_ = {}; cBdr_ = {}; bdrTo_ = nullptr; return; }
        if (w == "cellx") {
            rowDef_.cellx.push_back(n); rowDef_.vmerge.resize(rowDef_.cellx.size(), 0); rowDef_.shade.resize(rowDef_.cellx.size(), -1);
            rowDef_.borders.push_back(cBdr_);
            cBdr_ = {};
            bdrTo_ = nullptr;
            applyCellPending();
            return;
        }
        if (w == "clvmgf") { pendVm_ = 1; return; }
        if (w == "clvmrg") { pendVm_ = 2; return; }
        if (w == "clcbpat") { pendShade_ = n; return; }
        if (w == "trhdr") { rowDef_.header = true; return; }
        if (w == "intbl") { intbl_ = true; return; }
        if (w == "cell") { intbl_ = true; finishPara(true); return; }
        if (w == "row") { endRow(); return; }
        if (w == "itap" && n > 1) { res_->report.add("tables"); return; }
        if (w == "nestcell") { emit(u'\t'); return; }
        if (w == "nestrow") { return; }
        // characters
        if (w == "b") { s.fmt.bold = hasNum && n == 0 ? 0 : 1; return; }
        if (w == "i") { s.fmt.italic = hasNum && n == 0 ? 0 : 1; return; }
        if (w == "ul" || w == "uld" || w == "uldb" || w == "ulw") { s.fmt.underline = hasNum && n == 0 ? 0 : 1; return; }
        if (w == "ulnone") { s.fmt.underline = 0; return; }
        if (w == "strike" || w == "striked") { s.fmt.strike = hasNum && n == 0 ? 0 : 1; return; }
        if (w == "super") { s.fmt.vert = 1; return; }
        if (w == "sub") { s.fmt.vert = 2; return; }
        if (w == "nosupersub") { s.fmt.vert = 0; return; }
        if (w == "fs") { s.fmt.size = n * 10; return; }
        if (w == "f") { s.font = n; return; }
        if (w == "cf") { s.fmt.color = colorAt(n); return; }
        if (w == "highlight" || w == "cb" || w == "chcbpat") { int64_t c = colorAt(n); if (c != 0xFFFFFF || n) s.fmt.highlight = n ? c : -1; return; }
        if (w == "uc") { s.uc = n; return; }
        if (w == "line") { emit(inHf ? u' ' : kLineBreak); return; }
        if (w == "tab") { emit(u'\t'); return; }
        if (w == "emdash") { emit(0x2014); return; }
        if (w == "endash") { emit(0x2013); return; }
        if (w == "bullet") { emit(0x2022); return; }
        if (w == "lquote") { emit(0x2018); return; }
        if (w == "rquote") { emit(0x2019); return; }
        if (w == "ldblquote") { emit(0x201C); return; }
        if (w == "rdblquote") { emit(0x201D); return; }
        if (w == "emspace") { emit(0x2003); return; }
        if (w == "enspace") { emit(0x2002); return; }
        if (w == "chpgn") { if (inHf) hfText_ += kPageField; return; }
        if (w == "field") { return; }
        if (w == "object") { res_->report.add("shapes"); return; }
    }

    int listIdNow_ = 0, levelCount_ = 0, levelNfc_ = -1, overrideList_ = 0;
    int border_ = -1;
    bool inBorderB_ = false;
    RtfBorder pBdr_[2];              // the paragraph's line above and below
    CellBorders cBdr_;               // the lines of the cell being defined
    RtfBorder* bdrTo_ = nullptr;     // the side the border words describe now
    int8_t pendVm_ = 0;
    int pendShade_ = -1;

    void applyCellPending() {
        if (rowDef_.cellx.empty()) return;
        rowDef_.vmerge.back() = pendVm_;
        rowDef_.shade.back() = pendShade_ > 0 ? colorAt(pendShade_) : -1;
        pendVm_ = 0;
        pendShade_ = -1;
    }

    int64_t colorAt(int n) const {
        if (n <= 0 || n >= (int)colors_.size()) return -1;
        uint32_t c = colors_[(size_t)n];
        return c == 0xFFFFFFFFu ? -1 : (int64_t)c;
    }

    void skipFallback(int count) {
        // fallback characters after \uN: plain bytes, \'hh, or one control symbol each
        while (count > 0 && i_ < s_.size()) {
            u8 c = s_[i_];
            if (c == '{' || c == '}') break;
            if (c == '\\') {
                if (i_ + 1 < s_.size() && s_[i_ + 1] == '\'') { i_ += 4; --count; continue; }
                break;
            }
            if (c == '\r' || c == '\n') { ++i_; continue; }
            ++i_;
            --count;
        }
    }
};

// ---------------------------------------------------------------- writer

std::string hexOf(const Bytes& b) {
    static const char* H = "0123456789abcdef";
    std::string s;
    s.reserve(b.size() * 2 + b.size() / 64);
    for (size_t i = 0; i < b.size(); ++i) {
        s += H[b[i] >> 4];
        s += H[b[i] & 15];
        if (i % 64 == 63) s += "\r\n";
    }
    return s;
}

std::string rtfText(const Text& t) {
    std::string o;
    for (size_t i = 0; i < t.size(); ++i) {
        char16_t c = t[i];
        if (c == u'\\' || c == u'{' || c == u'}') { o += '\\'; o += (char)c; }
        else if (c == u'\t') o += "\\tab ";
        else if (c == kLineBreak || c == u'\n') o += "\\line ";
        else if (c == 0x00A0) o += "\\~";
        else if (c == 0x00AD) o += "\\-";
        else if (c == 0x2011) o += "\\_";
        else if (c == kObject) continue;
        else if (c < 0x80) o += (char)c;
        else o += "\\u" + std::to_string(c > 32767 ? (int)c - 65536 : (int)c) + "?";
    }
    return o;
}

class Writer {
public:
    Writer(const Document& d, const ExportStyle& st) : d_(d), st_(st), pr_(exportProfile(d, st)) {}

    std::string run(bool fragment) {
        labels_ = listLabels(d_.blocks);
        std::string listDefs = lists();
        std::string body;
        // body first: fonts and colours are collected on the way
        body += sectionProps(d_.firstSection, true);
        size_t i = 0;
        while (i < d_.blocks.size()) {
            const Block& b = d_.blocks[i];
            if (b.cell.in() && b.isText()) {
                TableOut t = collectTable(d_, i, d_.firstSection.width() - d_.firstSection.marginL - d_.firstSection.marginR);
                body += table(t);
                i = t.end;
                continue;
            }
            body += block(i, false, false);
            ++i;
        }
        std::string head = "{\\rtf1\\ansi\\ansicpg1252\\deff0\\uc1\r\n{\\fonttbl";
        for (size_t k = 0; k < fonts_.size(); ++k) head += "{\\f" + std::to_string(k) + "\\fnil\\fcharset0 " + fonts_[k] + ";}";
        head += "}\r\n{\\colortbl;";
        for (uint32_t c : colors_) head += "\\red" + std::to_string((c >> 16) & 255) + "\\green" + std::to_string((c >> 8) & 255) + "\\blue" + std::to_string(c & 255) + ";";
        head += "}\r\n{\\stylesheet{\\s0 Normal;}{\\s1 heading 1;}{\\s2 heading 2;}{\\s3 heading 3;}{\\s4 heading 4;}{\\s5 heading 5;}{\\s6 heading 6;}{\\s15 Title;}}\r\n";
        head += listDefs;
        if (!fragment) head += info();
        return head + body + "}";
    }

private:
    const Document& d_;
    const ExportStyle& st_;
    Profile pr_;
    std::vector<std::string> fonts_;
    std::vector<uint32_t> colors_;
    std::vector<Text> labels_;
    std::map<uint32_t, int> lsOf_;    // list id -> \ls index

    int fontIdx(const std::string& f) {
        for (size_t k = 0; k < fonts_.size(); ++k) if (fonts_[k] == f) return (int)k;
        fonts_.push_back(f);
        return (int)fonts_.size() - 1;
    }
    int colorIdx(uint32_t c) {
        if (!st_.themeColors) c = printColor(pr_, c);
        for (size_t k = 0; k < colors_.size(); ++k) if (colors_[k] == c) return (int)k + 1;
        colors_.push_back(c);
        return (int)colors_.size();
    }

    std::string info() {
        const Meta& m = d_.meta;
        std::string s;
        auto f = [&](const char* rtfKey, const char* key) {
            std::string v = m.get(key);
            if (!v.empty()) s += std::string("{\\") + rtfKey + " " + rtfText(textOf(v)) + "}";
        };
        f("title", "title");
        f("subject", "subject");
        f("author", "author");
        f("keywords", "keywords");
        f("doccomm", "description");
        f("company", "company");
        f("operator", "lastModifiedBy");
        f("manager", "manager");
        f("category", "category");
        auto date = [&](const char* rtfKey, const char* key) {
            std::string v = m.get(key);
            int y, mo, dd, h = 0, mi = 0;
            if (v.size() >= 10 && sscanf(v.c_str(), "%d-%d-%d", &y, &mo, &dd) == 3) {
                if (v.size() >= 16) sscanf(v.c_str() + 11, "%d:%d", &h, &mi);
                s += std::string("{\\") + rtfKey + "\\yr" + std::to_string(y) + "\\mo" + std::to_string(mo) + "\\dy" + std::to_string(dd) + "\\hr" +
                     std::to_string(h) + "\\min" + std::to_string(mi) + "}";
            }
        };
        date("creatim", "created");
        date("revtim", "modified");
        return s.empty() ? std::string() : "{\\info" + s + "}\r\n";   // ADR-0010: only what was filled in
    }

    std::string lists() {
        std::map<uint32_t, ListKind> kinds;
        std::map<uint32_t, int> starts;
        for (auto& b : d_.blocks)
            if (b.list.kind != ListKind::None && !kinds.count(b.list.id)) { kinds[b.list.id] = b.list.kind; starts[b.list.id] = std::max(1, b.list.start); }
        if (kinds.empty()) return {};
        std::string lt = "{\\*\\listtable", lo = "{\\*\\listoverridetable";
        int n = 0;
        for (auto& [id, kind] : kinds) {
            ++n;
            int lid = 1000 + n;
            lt += "{\\list\\listtemplateid" + std::to_string(lid);
            for (int lv = 0; lv < 9; ++lv) {
                int nfc = kind == ListKind::Bullet ? 23 : kind == ListKind::Decimal ? 0 : kind == ListKind::LowerLetter ? 4 : kind == ListKind::UpperLetter ? 3
                          : kind == ListKind::LowerRoman ? 2 : 1;
                std::string text = nfc == 23 ? "{\\leveltext\\'01\\u8226 ?;}{\\levelnumbers;}" : "{\\leveltext\\'02\\'0" + std::to_string(lv) + ".;}{\\levelnumbers\\'01;}";
                int ind = pr_.listIndent * (lv + 1);
                lt += "{\\listlevel\\levelnfc" + std::to_string(nfc) + "\\leveljc0\\levelfollow0\\levelstartat" + std::to_string(lv == 0 ? starts[id] : 1) + text + "\\fi-" +
                      std::to_string(pr_.listIndent) + "\\li" + std::to_string(ind) + "}";
            }
            lt += "\\listid" + std::to_string(lid) + "}";
            lo += "{\\listoverride\\listid" + std::to_string(lid) + "\\listoverridecount0\\ls" + std::to_string(n) + "}";
            lsOf_[id] = n;
        }
        return lt + "}\r\n" + lo + "}\r\n";
    }

    std::string sectionProps(const SectionProps& s, bool doc) {
        std::string o;
        if (doc) {
            o += "\\paperw" + std::to_string(s.width()) + "\\paperh" + std::to_string(s.height()) + "\\margl" + std::to_string(s.marginL) + "\\margr" +
                 std::to_string(s.marginR) + "\\margt" + std::to_string(s.marginT) + "\\margb" + std::to_string(s.marginB);
            if (s.landscape) o += "\\landscape";
            if (d_.autoHyphen) o += "\\hyphauto1";
            o += "\r\n";
        }
        o += "\\sectd\\pgwsxn" + std::to_string(s.width()) + "\\pghsxn" + std::to_string(s.height()) + "\\marglsxn" + std::to_string(s.marginL) +
             "\\margrsxn" + std::to_string(s.marginR) + "\\margtsxn" + std::to_string(s.marginT) + "\\margbsxn" + std::to_string(s.marginB) +
             "\\headery" + std::to_string(s.headerDist) + "\\footery" + std::to_string(s.footerDist);
        if (s.landscape) o += "\\lndscpsxn";
        if (s.firstDifferent) o += "\\titlepg";
        o += "\r\n";
        std::string hfCol = s.hfColor >= 0 ? "\\cf" + std::to_string(colorIdx((uint32_t)s.hfColor)) : std::string();
        bool hdr = !s.header.empty() || s.pageNumbers == 3 || hasAllPageFloats();
        bool ftr = !s.footer.empty() || s.pageNumbers == 1 || s.pageNumbers == 2;
        if (hdr) {
            o += std::string("{\\header\\pard\\plain") + hfAlign(s.headerAlign) + "\\fs20" + hfCol + " " + hfText(s.header);
            if (s.pageNumbers == 3) o += "\\par\\pard\\qr{\\field{\\*\\fldinst PAGE}{\\fldrslt 1}}";
            o += allPageFloats() + "\\par}\r\n";
        }
        if (ftr) {
            o += std::string("{\\footer\\pard\\plain") + hfAlign(s.footerAlign) + "\\fs20" + hfCol + " " + hfText(s.footer);
            if (s.pageNumbers == 1 || s.pageNumbers == 2) o += std::string(s.footer.empty() ? "" : "\\par") + "\\pard" + (s.pageNumbers == 2 ? "\\qr" : "\\qc") +
                                                           "{\\field{\\*\\fldinst PAGE}{\\fldrslt 1}}";
            o += "\\par}\r\n";
        }
        if (s.firstDifferent) {
            if (hdr) o += "{\\headerf\\pard\\plain\\par}";
            if (ftr) o += "{\\footerf\\pard\\plain\\par}";
        }
        return o;
    }

    static const char* hfAlign(int8_t a) { return a == 0 ? "\\ql" : a == 2 ? "\\qr" : "\\qc"; }
    // The lines of a header or footer; "{PAGE}" and "{PAGES}" are written as real fields.
    std::string hfText(const Text& t) {
        std::string o;
        size_t i = 0;
        while (true) {
            size_t e = t.find(u'\n', i);
            for (auto& p : splitPageFields(t.substr(i, e == Text::npos ? Text::npos : e - i))) {
                if (p.field == 0) o += rtfText(p.text);
                else o += std::string("{\\field{\\*\\fldinst ") + (p.field == 1 ? "PAGE" : "NUMPAGES") + "}{\\fldrslt 1}}";
            }
            if (e == Text::npos) break;
            o += "\\par ";
            i = e + 1;
        }
        return o;
    }

    bool hasAllPageFloats() const {
        for (auto& f : d_.floats) if (f.rule == FloatRule::All || f.rule == FloatRule::AllButFirst) return true;
        return false;
    }
    std::string allPageFloats() {
        std::string o;
        for (auto& f : d_.floats) if (f.rule == FloatRule::All || f.rule == FloatRule::AllButFirst) o += shape(f, true);
        return o;
    }

    std::string pict(uint64_t media, int32_t w, int32_t h) {
        auto it = d_.media.find(media);
        if (it == d_.media.end()) return {};
        const Media& m = it->second;
        std::string kind = m.mime == "image/jpeg" ? "\\jpegblip" : "\\pngblip";
        return "{\\pict" + kind + "\\picw" + std::to_string(m.pxW) + "\\pich" + std::to_string(m.pxH) + "\\picwgoal" + std::to_string(w) + "\\pichgoal" +
               std::to_string(h) + "\r\n" + hexOf(m.data) + "}";
    }

    std::string shape(const Float& f, bool pageRel) {
        const SectionProps& s = d_.firstSection;
        int32_t x = f.fromRight ? s.width() - f.x - f.w : f.x;
        int32_t y = f.fromBottom ? s.height() - f.y - f.h : f.y;
        bool yPage = pageRel || f.yFromPage || f.rule != FloatRule::Here;
        std::string o = "{\\shp{\\*\\shpinst\\shpleft" + std::to_string(x) + "\\shptop" + std::to_string(y) + "\\shpright" + std::to_string(x + f.w) +
                        "\\shpbottom" + std::to_string(y + f.h) + "\\shpfhdr" + (pageRel ? "1" : "0") + "\\shpbxpage\\shpbxignore" +
                        (yPage ? "\\shpbypage" : "\\shpbypara") + "\\shpbyignore\\shpwr3\\shpwrk0\\shpfblwtxt" + (f.behind ? "1" : "0") + "\\shpz0" +
                        "{\\sp{\\sn shapeType}{\\sv 75}}{\\sp{\\sn fBehindDocument}{\\sv " + (f.behind ? "1" : "0") + "}}" +
                        "{\\sp{\\sn pib}{\\sv " + pict(f.media, f.w, f.h) + "}}}}";
        return o;
    }

    std::string runs(const Block& b) {
        std::string o;
        int acc = 0;
        for (auto& r : b.runs) {
            if (r.len <= 0) continue;   // the format mark of an empty paragraph
            Text t = b.text.substr((size_t)acc, (size_t)r.len);
            acc += r.len;
            ResolvedChar rc = resolveChar(pr_, b.style, r.fmt);
            std::string f = "{\\f" + std::to_string(fontIdx(rc.font)) + "\\fs" + std::to_string(std::max(2, rc.size / 10));
            if (rc.bold) f += "\\b";
            if (rc.italic) f += "\\i";
            if (rc.underline) f += "\\ul";
            if (rc.strike) f += "\\strike";
            if (rc.vert == 1) f += "\\super";
            if (rc.vert == 2) f += "\\sub";
            if (rc.color != 0 && rc.color != pr_.text) f += "\\cf" + std::to_string(colorIdx(rc.color));
            if (r.fmt.highlight >= 0) f += "\\chcbpat" + std::to_string(colorIdx((uint32_t)r.fmt.highlight));
            f += " ";
            std::string body;
            if (r.fmt.img) {
                for (char16_t c : t) if (c == kObject) body += pict(r.fmt.img, r.fmt.imgW, r.fmt.imgH);
            } else {
                body = rtfText(t);
            }
            if (!r.fmt.link.empty()) o += "{\\field{\\*\\fldinst HYPERLINK \"" + r.fmt.link + "\"}{\\fldrslt " + f + body + "}}}";
            else o += f + body + "}";
        }
        return o;
    }

    // the words of one border line: kind, width in twips, colour
    std::string bdr(const BorderLine& l, int64_t color) {
        static const char* kinds[] = {"\\brdrs", "\\brdrdb", "\\brdrdash", "\\brdrdot"};
        std::string o = std::string(kinds[l.kind & 3]) + "\\brdrw" + std::to_string(std::max(1, l.w * 20 / 8));
        if (color >= 0) o += "\\brdrcf" + std::to_string(colorIdx((uint32_t)color));
        return o;
    }

    std::string paraProps(const Block& b, size_t index, bool inTable) {
        ResolvedPara rp = resolvePara(pr_, b);
        int sNum = b.style >= StyleId::H1 && b.style <= StyleId::H6 ? (int)b.style - (int)StyleId::H1 + 1 : b.style == StyleId::Title ? 15 : 0;
        std::string o = "\\pard\\plain" + std::string(inTable ? "\\intbl" : "") + "\\s" + std::to_string(sNum);
        if (sNum >= 1 && sNum <= 6) o += "\\outlinelevel" + std::to_string(sNum - 1);
        o += rp.align == Align::Center ? "\\qc" : rp.align == Align::Right ? "\\qr" : rp.align == Align::Justify ? "\\qj" : "\\ql";
        int32_t li = rp.indentL, fi = rp.firstLine;
        if (b.list.kind != ListKind::None) {
            li = pr_.listIndent * (b.list.level + 1) + (rp.indentL > 0 ? rp.indentL : 0);
            fi = -pr_.listIndent;
            auto it = lsOf_.find(b.list.id);
            if (it != lsOf_.end()) o += "\\ls" + std::to_string(it->second) + "\\ilvl" + std::to_string(b.list.level);
        }
        o += "\\li" + std::to_string(li) + "\\ri" + std::to_string(rp.indentR) + "\\fi" + std::to_string(fi) + "\\sb" + std::to_string(rp.spaceBefore) +
             "\\sa" + std::to_string(rp.spaceAfter);
        if (rp.lineSpacing != 100) o += "\\sl" + std::to_string(rp.lineSpacing * 240 / 100) + "\\slmult1";
        if (rp.keepNext) o += "\\keepn";
        if (rp.keepLines) o += "\\keep";
        if (rp.pageBreakBefore) o += "\\pagebb";
        if (b.pf.ruleTop.on()) o += "\\brdrt" + bdr(b.pf.ruleTop, b.pf.ruleColor) + "\\brsp20";
        if (b.pf.ruleBottom.on()) o += "\\brdrb" + bdr(b.pf.ruleBottom, b.pf.ruleColor) + "\\brsp20";
        o += " ";
        if (b.list.kind != ListKind::None && index < labels_.size())
            o += "{\\listtext\\pard\\plain " + rtfText(labels_[index]) + "\\tab}";
        return o;
    }

    std::string block(size_t i, bool inTable, bool cellEnd) {
        const Block& b = d_.blocks[i];
        switch (b.kind) {
            case BlockKind::PageBreak: return "\\page\r\n";
            case BlockKind::SectionBreak: return "\\sect" + sectionProps(b.sect, false);
            case BlockKind::Separator: {
                const char* brd = b.sepKind == 2 ? "\\brdrdb\\brdrw10" : b.sepKind == 1 ? "\\brdrs\\brdrw30" : "\\brdrs\\brdrw10";
                return std::string("\\pard\\plain\\brdrb") + brd + "\\brsp20\\sb120\\sa240\\fs8 \\par\r\n";
            }
            default: break;
        }
        std::string o = paraProps(b, i, inTable);
        // floats anchored here ("only here") travel with this paragraph
        for (auto& f : d_.floats) {
            bool here = f.rule == FloatRule::Here && f.anchor == b.id;
            bool byPage = false;
            for (auto& pl : st_.placements) if (pl.floatId == f.id && pl.anchorBlock == i && f.rule != FloatRule::Here && f.rule != FloatRule::All && f.rule != FloatRule::AllButFirst) byPage = true;
            if (here || byPage) o += shape(f, false);
        }
        o += runs(b);
        o += cellEnd ? "\\cell\r\n" : "\\par\r\n";
        return o;
    }

    std::string table(const TableOut& t) {
        std::string o;
        for (auto& row : t.rows) {
            std::string def = "\\trowd\\trgaph108\\trleft0";
            if (row.header) def += "\\trhdr";
            int32_t x = 0;
            for (auto& c : row.cells) {
                for (int k = c.col; k < c.col + c.span && k < (int)t.grid.size(); ++k) x += t.grid[(size_t)k];
                if (c.vmerge == 1) def += "\\clvmgf";
                if (c.vmerge == 2) def += "\\clvmrg";
                if (c.shade >= 0) def += "\\clcbpat" + std::to_string(colorIdx((uint32_t)c.shade));
                if (c.ref.bT.on()) def += "\\clbrdrt" + bdr(c.ref.bT, c.ref.lineColor(c.ref.bT));
                if (c.ref.bL.on()) def += "\\clbrdrl" + bdr(c.ref.bL, c.ref.lineColor(c.ref.bL));
                if (c.ref.bB.on()) def += "\\clbrdrb" + bdr(c.ref.bB, c.ref.lineColor(c.ref.bB));
                if (c.ref.bR.on()) def += "\\clbrdrr" + bdr(c.ref.bR, c.ref.lineColor(c.ref.bR));
                def += "\\cellx" + std::to_string(x);
            }
            o += def + "\r\n";
            for (auto& c : row.cells) {
                if (c.blocks.empty()) { o += "\\pard\\intbl\\cell\r\n"; continue; }
                for (size_t k = 0; k < c.blocks.size(); ++k) o += block(c.blocks[k], true, k + 1 == c.blocks.size());
            }
            o += def + "\\row\r\n";
        }
        return o;
    }
};

}  // namespace

ImportResult importRtf(const Bytes& data) {
    Reader r(data);
    ImportResult res = r.run();
    if (res.ok) {
        for (auto& [k, v] : res.sourceProps) res.doc.meta.set(k, std::string());   // shown in properties, taken only on request
    }
    return res;
}

std::string exportRtf(const Document& d, const ExportStyle& st, bool fragment) {
    Writer w(d, st);
    return w.run(fragment);
}

}  // namespace sc::fmt
