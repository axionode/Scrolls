// Spreadsheet formulas (ADR-0026): a tokenizer that keeps the original text (so references can be moved without
// touching the rest), a small parser and an evaluator with the everyday functions. A formula that uses anything else
// keeps the value Excel stored for it, so opening and saving never changes a number we cannot compute.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <unordered_map>

#include "core/text.h"
#include "formats/sheet.h"

namespace sc::sheet {

namespace {

// ---------------------------------------------------------------- tokens

enum class T { Num, Str, Ref, Func, Name, Op, LParen, RParen, Comma, Err, Space, End };

struct CellAddr {
    int row = -1, col = -1;            // -1: whole column / whole row part missing
    bool absRow = false, absCol = false;
};
struct RefTok {
    std::string sheet;                 // empty: own sheet
    bool hasSheet = false;
    CellAddr a, b;
    bool range = false;
    bool bad = false;                  // #REF!
};
struct Tok {
    T t = T::End;
    std::string text;                  // source text
    double num = 0;
    RefTok ref;
};

bool isLetter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isNameChar(char c) { return isLetter(c) || isDigit(c) || c == '_' || c == '.' || (unsigned char)c >= 0x80; }

// "A1", "$A$1", "A", "$A", "1", "$1"; returns chars used or 0
size_t parseAddr(const std::string& s, size_t i, CellAddr& a, bool allowColOnly, bool allowRowOnly) {
    size_t p = i;
    a = {};
    bool ac = false;
    if (p < s.size() && s[p] == '$') { ac = true; ++p; }
    size_t ls = p;
    while (p < s.size() && isLetter(s[p]) && p - ls < 3) ++p;
    int col = -1;
    if (p > ls) {
        col = 0;
        for (size_t k = ls; k < p; ++k) col = col * 26 + (toupper((unsigned char)s[k]) - 'A' + 1);
        col -= 1;
        if (col >= kMaxCols) return 0;
    } else if (ac) {
        // "$1" is a row
        p = ls - 1;
    }
    bool ar = false;
    size_t q = p;
    if (q < s.size() && s[q] == '$') { ar = true; ++q; }
    size_t ds = q;
    while (q < s.size() && isDigit(s[q]) && q - ds < 8) ++q;
    int row = -1;
    if (q > ds) {
        long long v = std::atoll(s.substr(ds, q - ds).c_str());
        if (v < 1 || v > kMaxRows) return 0;
        row = (int)v - 1;
    }
    if (col < 0 && row < 0) return 0;
    if (col >= 0 && row < 0) {
        if (!allowColOnly) return 0;
        q = p;   // no row part
        ar = false;
    }
    if (col < 0 && !allowRowOnly) return 0;
    if (col < 0) ac = false;
    // a name like "LOG10(" or "A1B" is not an address
    if (q < s.size() && (isNameChar(s[q]) && s[q] != '.')) return 0;
    a.row = row;
    a.col = col;
    a.absRow = ar;
    a.absCol = ac;
    return q - i;
}

std::string addrText(const CellAddr& a) {
    std::string o;
    if (a.col >= 0) { if (a.absCol) o += '$'; o += colName(a.col); }
    if (a.row >= 0) { if (a.absRow) o += '$'; o += std::to_string(a.row + 1); }
    return o;
}

bool needsQuote(const std::string& n) {
    if (n.empty()) return true;
    if (isDigit(n[0])) return true;
    for (char c : n) if (!isNameChar(c) || c == '.') return true;
    // a sheet named like a cell must be quoted
    CellAddr a;
    if (parseAddr(n, 0, a, false, false) == n.size()) return true;
    return false;
}

std::string refText(const RefTok& r) {
    if (r.bad) return "#REF!";
    std::string o;
    if (r.hasSheet) {
        if (needsQuote(r.sheet)) {
            o += '\'';
            for (char c : r.sheet) { if (c == '\'') o += '\''; o += c; }
            o += '\'';
        } else {
            o += r.sheet;
        }
        o += '!';
    }
    o += addrText(r.a);
    if (r.range) { o += ':'; o += addrText(r.b); }
    return o;
}

std::vector<Tok> tokenize(const std::string& s) {
    std::vector<Tok> out;
    size_t i = 0;
    auto push = [&](T t, size_t from, size_t to) {
        Tok k;
        k.t = t;
        k.text = s.substr(from, to - from);
        out.push_back(std::move(k));
    };
    while (i < s.size()) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            size_t j = i;
            while (j < s.size() && (s[j] == ' ' || s[j] == '\t' || s[j] == '\r' || s[j] == '\n')) ++j;
            push(T::Space, i, j);
            i = j;
            continue;
        }
        if (c == '"') {
            size_t j = i + 1;
            std::string v;
            while (j < s.size()) {
                if (s[j] == '"') {
                    if (j + 1 < s.size() && s[j + 1] == '"') { v += '"'; j += 2; continue; }
                    ++j;
                    break;
                }
                v += s[j++];
            }
            Tok k;
            k.t = T::Str;
            k.text = s.substr(i, j - i);
            k.ref.sheet = v;   // the string value
            out.push_back(std::move(k));
            i = j;
            continue;
        }
        if (c == '#') {
            static const char* errs[] = {"#DIV/0!", "#N/A", "#NAME?", "#NULL!", "#NUM!", "#REF!", "#VALUE!", "#SPILL!", "#CALC!", "#GETTING_DATA"};
            bool found = false;
            for (auto e : errs) {
                size_t n = strlen(e);
                if (s.compare(i, n, e) == 0) { push(T::Err, i, i + n); i += n; found = true; break; }
            }
            if (!found) { push(T::Err, i, i + 1); ++i; }
            continue;
        }
        // sheet-qualified reference: 'Name'!A1 or Name!A1
        size_t refStart = i;
        std::string sheetName;
        bool hasSheet = false;
        size_t p = i;
        if (c == '\'') {
            size_t j = i + 1;
            std::string v;
            while (j < s.size()) {
                if (s[j] == '\'') {
                    if (j + 1 < s.size() && s[j + 1] == '\'') { v += '\''; j += 2; continue; }
                    break;
                }
                v += s[j++];
            }
            if (j + 1 < s.size() && s[j] == '\'' && s[j + 1] == '!') { sheetName = v; hasSheet = true; p = j + 2; }
        } else if (isLetter(c) || c == '_' || (unsigned char)c >= 0x80) {
            size_t j = i;
            while (j < s.size() && isNameChar(s[j])) ++j;
            if (j < s.size() && s[j] == '!') { sheetName = s.substr(i, j - i); hasSheet = true; p = j + 1; }
        }
        if (hasSheet || c == '$' || isLetter(c) || isDigit(c)) {
            CellAddr a, b;
            size_t n = parseAddr(s, p, a, true, true);
            bool ok = false;
            RefTok r;
            if (n) {
                size_t q = p + n;
                if (q < s.size() && s[q] == ':') {
                    size_t m = parseAddr(s, q + 1, b, true, true);
                    if (m && ((a.row >= 0) == (b.row >= 0)) && ((a.col >= 0) == (b.col >= 0))) {
                        r.a = a; r.b = b; r.range = true; ok = true; q = q + 1 + m;
                    }
                }
                // a lone column ("A") or row ("1") is not a reference
                if (!ok && a.row >= 0 && a.col >= 0) { r.a = a; ok = true; }
                if (ok) {
                    // "SUM(" style names were rejected by parseAddr; numbers like 1E5 never reach here as cells
                    r.sheet = sheetName;
                    r.hasSheet = hasSheet;
                    Tok k;
                    k.t = T::Ref;
                    k.text = s.substr(refStart, q - refStart);
                    k.ref = r;
                    out.push_back(std::move(k));
                    i = q;
                    continue;
                }
            }
            if (hasSheet) {
                // Sheet!#REF! and friends
                if (s.compare(p, 5, "#REF!") == 0) {
                    Tok k;
                    k.t = T::Ref;
                    k.ref.bad = true;
                    k.text = s.substr(refStart, p + 5 - refStart);
                    out.push_back(std::move(k));
                    i = p + 5;
                    continue;
                }
            }
        }
        if (isDigit(c) || (c == '.' && i + 1 < s.size() && isDigit(s[i + 1]))) {
            size_t j = i;
            while (j < s.size() && (isDigit(s[j]) || s[j] == '.')) ++j;
            if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
                size_t k = j + 1;
                if (k < s.size() && (s[k] == '+' || s[k] == '-')) ++k;
                if (k < s.size() && isDigit(s[k])) { j = k; while (j < s.size() && isDigit(s[j])) ++j; }
            }
            Tok k;
            k.t = T::Num;
            k.text = s.substr(i, j - i);
            k.num = std::strtod(k.text.c_str(), nullptr);
            out.push_back(std::move(k));
            i = j;
            continue;
        }
        if (isLetter(c) || c == '_' || (unsigned char)c >= 0x80) {
            size_t j = i;
            while (j < s.size() && isNameChar(s[j])) ++j;
            size_t k = j;
            while (k < s.size() && s[k] == ' ') ++k;
            push(k < s.size() && s[k] == '(' ? T::Func : T::Name, i, j);
            i = j;
            continue;
        }
        if (c == '(') { push(T::LParen, i, i + 1); ++i; continue; }
        if (c == ')') { push(T::RParen, i, i + 1); ++i; continue; }
        if (c == ',' || c == ';') { push(T::Comma, i, i + 1); ++i; continue; }
        if ((c == '<' || c == '>') && i + 1 < s.size() && (s[i + 1] == '=' || (c == '<' && s[i + 1] == '>'))) { push(T::Op, i, i + 2); i += 2; continue; }
        if (strchr("+-*/^&=<>%:", c)) { push(T::Op, i, i + 1); ++i; continue; }
        // anything else: keep it as an operator the parser will reject
        size_t j = i + 1;
        while (j < s.size() && ((unsigned char)s[j] & 0xC0) == 0x80) ++j;
        push(T::Op, i, j);
        i = j;
    }
    return out;
}

std::string join(const std::vector<Tok>& v) {
    std::string o;
    for (auto& t : v) o += t.text;
    return o;
}

// ---------------------------------------------------------------- AST

struct Node {
    enum K { Num, Str, Bool, Err, Ref, Func, Neg, Pct, Bin, Missing } k = Num;
    double num = 0;
    std::string s;          // string / error / function name / operator
    RefTok ref;
    std::vector<std::unique_ptr<Node>> kids;
};
using NodeP = std::unique_ptr<Node>;

struct Parser {
    std::vector<Tok> t;
    size_t i = 0;
    bool fail = false;
    const Tok& peek() {
        while (i < t.size() && t[i].t == T::Space) ++i;
        static Tok end;
        return i < t.size() ? t[i] : end;
    }
    bool isOp(const char* o) { const Tok& k = peek(); return k.t == T::Op && k.text == o; }
    NodeP mk(Node::K k) { auto n = std::make_unique<Node>(); n->k = k; return n; }
    NodeP bin(const std::string& op, NodeP a, NodeP b) {
        auto n = mk(Node::Bin);
        n->s = op;
        n->kids.push_back(std::move(a));
        n->kids.push_back(std::move(b));
        return n;
    }
    NodeP compare() {
        NodeP a = concat();
        while (!fail) {
            const Tok& k = peek();
            if (k.t == T::Op && (k.text == "=" || k.text == "<>" || k.text == "<" || k.text == ">" || k.text == "<=" || k.text == ">=")) {
                std::string op = k.text;
                ++i;
                a = bin(op, std::move(a), concat());
            } else break;
        }
        return a;
    }
    NodeP concat() {
        NodeP a = additive();
        while (!fail && isOp("&")) { ++i; a = bin("&", std::move(a), additive()); }
        return a;
    }
    NodeP additive() {
        NodeP a = mult();
        while (!fail && (isOp("+") || isOp("-"))) { std::string op = peek().text; ++i; a = bin(op, std::move(a), mult()); }
        return a;
    }
    NodeP mult() {
        NodeP a = power();
        while (!fail && (isOp("*") || isOp("/"))) { std::string op = peek().text; ++i; a = bin(op, std::move(a), power()); }
        return a;
    }
    NodeP power() {
        NodeP a = unary();
        while (!fail && isOp("^")) { ++i; a = bin("^", std::move(a), unary()); }
        return a;
    }
    NodeP unary() {
        if (isOp("-")) { ++i; auto n = mk(Node::Neg); n->kids.push_back(unary()); return n; }
        if (isOp("+")) { ++i; return unary(); }
        NodeP a = primary();
        while (!fail && isOp("%")) { ++i; auto n = mk(Node::Pct); n->kids.push_back(std::move(a)); a = std::move(n); }
        return a;
    }
    NodeP primary() {
        const Tok& k = peek();
        switch (k.t) {
            case T::Num: { auto n = mk(Node::Num); n->num = k.num; ++i; return n; }
            case T::Str: { auto n = mk(Node::Str); n->s = k.ref.sheet; ++i; return n; }
            case T::Err: { auto n = mk(Node::Err); n->s = k.text; ++i; return n; }
            case T::Ref: { auto n = mk(Node::Ref); n->ref = k.ref; ++i; return n; }
            case T::Name: {
                std::string u = toUtf8(upper(fromUtf8(k.text)));
                ++i;
                if (u == "TRUE" || u == "FALSE") { auto n = mk(Node::Bool); n->num = u == "TRUE"; return n; }
                auto n = mk(Node::Err);
                n->s = "#NAME?";
                return n;
            }
            case T::Func: {
                auto n = mk(Node::Func);
                n->s = toUtf8(upper(fromUtf8(k.text)));
                if (n->s.rfind("_XLFN.", 0) == 0) n->s = n->s.substr(6);
                ++i;
                if (peek().t != T::LParen) { fail = true; return n; }
                ++i;
                if (peek().t == T::RParen) { ++i; return n; }
                while (!fail) {
                    if (peek().t == T::Comma || peek().t == T::RParen) n->kids.push_back(mk(Node::Missing));
                    else n->kids.push_back(compare());
                    if (peek().t == T::Comma) { ++i; continue; }
                    if (peek().t == T::RParen) { ++i; break; }
                    fail = true;
                }
                return n;
            }
            case T::LParen: {
                ++i;
                NodeP a = compare();
                if (peek().t != T::RParen) fail = true;
                else ++i;
                return a;
            }
            default: fail = true; return mk(Node::Err);
        }
    }
};

// ---------------------------------------------------------------- values

struct Val {
    VType t = VType::Empty;
    double n = 0;
    std::string s;
    static Val num(double v) { Val x; x.t = VType::Num; x.n = v; return x; }
    static Val str(std::string v) { Val x; x.t = VType::Str; x.s = std::move(v); return x; }
    static Val boolean(bool v) { Val x; x.t = VType::Bool; x.n = v ? 1 : 0; return x; }
    static Val err(const char* e) { Val x; x.t = VType::Err; x.s = e; return x; }
    bool isErr() const { return t == VType::Err; }
};

bool toNumber(const std::string& s, double& v) {
    std::string t;
    for (char c : s) if (c != ' ') t += c;
    if (t.empty()) return false;
    char* end = nullptr;
    v = std::strtod(t.c_str(), &end);
    return end && *end == 0 && std::isfinite(v);
}

// numeric value of an operand: errors pass through as the return
bool num(const Val& v, double& out, Val& err) {
    switch (v.t) {
        case VType::Empty: out = 0; return true;
        case VType::Num: case VType::Bool: out = v.n; return true;
        case VType::Str:
            if (toNumber(v.s, out)) return true;
            err = Val::err("#VALUE!");
            return false;
        case VType::Err: err = v; return false;
    }
    return false;
}

std::string text(const Val& v) {
    switch (v.t) {
        case VType::Num: return numberText(v.n, '.');
        case VType::Bool: return v.n ? "TRUE" : "FALSE";
        case VType::Str: case VType::Err: return v.s;
        default: return "";
    }
}

std::wstring ci(const std::string& s) { return lower(fromUtf8(s)); }

int cmpVals(const Val& a, const Val& b) {
    // Excel order: numbers < text < logical; blanks act as 0 or ""
    auto rank = [](const Val& v, const Val& other) {
        if (v.t == VType::Empty) return other.t == VType::Str ? 1 : other.t == VType::Bool ? 2 : 0;
        return v.t == VType::Num ? 0 : v.t == VType::Str ? 1 : 2;
    };
    int ra = rank(a, b), rb = rank(b, a);
    if (ra != rb) return ra < rb ? -1 : 1;
    if (ra == 1) {
        std::wstring x = a.t == VType::Empty ? L"" : ci(a.s), y = b.t == VType::Empty ? L"" : ci(b.s);
        return x < y ? -1 : x > y ? 1 : 0;
    }
    double x = a.t == VType::Empty ? 0 : a.n, y = b.t == VType::Empty ? 0 : b.n;
    return x < y ? -1 : x > y ? 1 : 0;
}

bool wildMatch(const std::wstring& p, size_t pi, const std::wstring& s, size_t si) {
    while (pi < p.size()) {
        wchar_t c = p[pi];
        if (c == L'~' && pi + 1 < p.size()) {
            if (si >= s.size() || s[si] != p[pi + 1]) return false;
            pi += 2; ++si; continue;
        }
        if (c == L'*') {
            for (size_t k = si; k <= s.size(); ++k) if (wildMatch(p, pi + 1, s, k)) return true;
            return false;
        }
        if (si >= s.size()) return false;
        if (c != L'?' && c != s[si]) return false;
        ++pi; ++si;
    }
    return si == s.size();
}

// SUMIF / COUNTIF criteria
struct Criteria {
    std::string op = "=";
    Val v;
    bool wildcard = false;
    explicit Criteria(const Val& c) {
        if (c.t != VType::Str) { v = c; return; }
        std::string s = c.s;
        for (const char* o : {"<=", ">=", "<>", "<", ">", "="})
            if (s.rfind(o, 0) == 0) { op = o; s = s.substr(strlen(o)); break; }
        double d;
        if (toNumber(s, d)) v = Val::num(d);
        else if (s.empty()) v = Val{};
        else { v = Val::str(s); wildcard = s.find_first_of("*?") != std::string::npos; }
    }
    bool match(const Val& x) const {
        if (op == "=" && v.t == VType::Empty) return x.t == VType::Empty || (x.t == VType::Str && x.s.empty());
        if (op == "<>" && v.t == VType::Empty) return !(x.t == VType::Empty || (x.t == VType::Str && x.s.empty()));
        if (v.t == VType::Str && (op == "=" || op == "<>")) {
            bool eq = x.t == VType::Str && (wildcard ? wildMatch(ci(v.s), 0, ci(x.s), 0) : ci(v.s) == ci(x.s));
            return op == "=" ? eq : !eq;
        }
        if (v.t == VType::Num) {
            double d;
            if (x.t == VType::Num) d = x.n;
            else if (x.t == VType::Str && toNumber(x.s, d)) {}
            else return op == "<>";
            int c = d < v.n ? -1 : d > v.n ? 1 : 0;
            if (op == "=") return c == 0;
            if (op == "<>") return c != 0;
            if (op == "<") return c < 0;
            if (op == ">") return c > 0;
            if (op == "<=") return c <= 0;
            return c >= 0;
        }
        if (x.t != v.t) return op == "<>";
        int c = cmpVals(x, v);
        if (op == "=") return c == 0;
        if (op == "<>") return c != 0;
        if (op == "<") return c < 0;
        if (op == ">") return c > 0;
        if (op == "<=") return c <= 0;
        return c >= 0;
    }
};

const char* kFunctions[] = {"SUM", "AVERAGE", "MIN", "MAX", "COUNT", "COUNTA", "COUNTBLANK", "PRODUCT", "IF", "IFERROR", "IFNA", "AND",
                            "OR", "NOT", "ROUND", "ROUNDUP", "ROUNDDOWN", "INT", "ABS", "MOD", "POWER", "SQRT", "LEN", "LEFT", "RIGHT",
                            "MID", "UPPER", "LOWER", "TRIM", "CONCATENATE", "CONCAT", "TODAY", "NOW", "SUMIF", "COUNTIF", "AVERAGEIF",
                            "VLOOKUP", "INDEX", "MATCH", "DATE", "YEAR", "MONTH", "DAY", "PI", "ISBLANK", "ISNUMBER", "ISTEXT",
                            "ISERROR", "TRUE", "FALSE", "MEDIAN", "SIGN", "EXP", "LN", "LOG10", "VALUE"};

// ---------------------------------------------------------------- evaluation

struct Eval {
    Workbook& wb;
    std::unordered_map<std::string, std::shared_ptr<Node>> parsed;   // by formula text
    std::unordered_map<uint64_t, uint8_t> state;                     // 1 in progress, 2 done
    int deferred = 0;
    int depth = 0;
    bool unknownFn = false;

    explicit Eval(Workbook& w) : wb(w) {}

    std::shared_ptr<Node> parse(const std::string& f) {
        auto it = parsed.find(f);
        if (it != parsed.end()) return it->second;
        Parser p;
        p.t = tokenize(f);
        std::shared_ptr<Node> n = p.compare();
        if (p.fail || p.peek().t != T::End) n = nullptr;
        parsed[f] = n;
        return n;
    }

    static uint64_t sk(int sheet, uint64_t k) { return ((uint64_t)sheet << 40) | k; }

    Val cellValue(int sheet, int r, int c) {
        if (sheet < 0 || sheet >= (int)wb.sheets.size()) return Val::err("#REF!");
        Sheet& sh = wb.sheets[(size_t)sheet];
        auto it = sh.cells.find(key(r, c));
        if (it == sh.cells.end()) return Val{};
        Cell& cell = it->second;
        if (!cell.formula.empty()) computeCell(sheet, it->first, cell);
        Val v;
        v.t = cell.type;
        v.n = cell.num;
        v.s = cell.str;
        return v;
    }

    void computeCell(int sheet, uint64_t k, Cell& cell) {
        uint64_t id = sk(sheet, k);
        uint8_t& st = state[id];
        if (st == 2) return;
        if (st == 1) {
            // circular reference
            cell.type = VType::Err;
            cell.str = "#REF!";
            return;
        }
        if (depth > 200) { ++deferred; return; }
        st = 1;
        int before = deferred;
        bool unkBefore = unknownFn;
        unknownFn = false;
        ++depth;
        std::shared_ptr<Node> n = parse(cell.formula);
        Val v = n ? eval(*n, sheet) : Val::err("#NAME?");
        --depth;
        bool unk = unknownFn;
        unknownFn = unkBefore;
        if (deferred != before) { state[id] = 0; return; }
        state[id] = 2;
        if (unk && cell.keepCached) return;   // keep what the file had
        if (unk) v = Val::err("#NAME?");
        cell.type = v.t == VType::Empty ? VType::Num : v.t;
        cell.num = v.t == VType::Empty ? 0 : v.n;
        cell.str = v.t == VType::Str || v.t == VType::Err ? v.s : std::string();
    }

    int sheetOf(const RefTok& r, int own) {
        if (!r.hasSheet) return own;
        return wb.sheetIndex(r.sheet);
    }

    // the cells of a reference, normalised to a rectangle
    bool area(const RefTok& r, int own, int& sheet, Range& out) {
        if (r.bad) return false;
        sheet = sheetOf(r, own);
        if (sheet < 0) return false;
        CellAddr a = r.a, b = r.range ? r.b : r.a;
        int maxR = std::max(0, wb.sheets[(size_t)sheet].usedRows() - 1);
        int maxC = std::max(0, wb.sheets[(size_t)sheet].usedCols() - 1);
        int r0 = a.row < 0 ? 0 : a.row, r1 = b.row < 0 ? maxR : b.row;
        int c0 = a.col < 0 ? 0 : a.col, c1 = b.col < 0 ? maxC : b.col;
        out = {std::min(r0, r1), std::min(c0, c1), std::max(r0, r1), std::max(c0, c1)};
        return true;
    }

    // every value in a range, blanks included only when asked
    void each(int sheet, const Range& rg, bool blanks, const std::function<void(int, int, const Val&)>& fn) {
        Sheet& sh = wb.sheets[(size_t)sheet];
        if (blanks) {
            long long cells = (long long)(rg.r1 - rg.r0 + 1) * (rg.c1 - rg.c0 + 1);
            if (cells > 2000000) return;
            for (int r = rg.r0; r <= rg.r1; ++r)
                for (int c = rg.c0; c <= rg.c1; ++c) fn(r, c, cellValue(sheet, r, c));
            return;
        }
        int last = std::min(rg.r1, sh.usedRows() - 1);
        for (int r = rg.r0; r <= last; ++r) {
            auto it = sh.cells.lower_bound(key(r, rg.c0));
            auto end = sh.cells.upper_bound(key(r, rg.c1));
            std::vector<uint64_t> ks;
            for (; it != end; ++it) ks.push_back(it->first);
            for (uint64_t k : ks) fn(keyRow(k), keyCol(k), cellValue(sheet, keyRow(k), keyCol(k)));
        }
    }

    Val eval(const Node& n, int own) {
        switch (n.k) {
            case Node::Num: return Val::num(n.num);
            case Node::Str: return Val::str(n.s);
            case Node::Bool: return Val::boolean(n.num != 0);
            case Node::Err: { Val v; v.t = VType::Err; v.s = n.s; return v; }
            case Node::Missing: return Val{};
            case Node::Ref: {
                int sheet;
                Range rg;
                if (!area(n.ref, own, sheet, rg)) return Val::err("#REF!");
                if (rg.r0 != rg.r1 || rg.c0 != rg.c1) return Val::err("#VALUE!");
                return cellValue(sheet, rg.r0, rg.c0);
            }
            case Node::Neg: {
                Val a = eval(*n.kids[0], own), e;
                double x;
                if (!num(a, x, e)) return e;
                return Val::num(-x);
            }
            case Node::Pct: {
                Val a = eval(*n.kids[0], own), e;
                double x;
                if (!num(a, x, e)) return e;
                return Val::num(x / 100);
            }
            case Node::Bin: return binary(n, own);
            case Node::Func: return func(n, own);
        }
        return Val::err("#VALUE!");
    }

    Val binary(const Node& n, int own) {
        Val a = eval(*n.kids[0], own), b = eval(*n.kids[1], own);
        const std::string& op = n.s;
        if (op == "&") {
            if (a.isErr()) return a;
            if (b.isErr()) return b;
            return Val::str(text(a) + text(b));
        }
        if (op == "=" || op == "<>" || op == "<" || op == ">" || op == "<=" || op == ">=") {
            if (a.isErr()) return a;
            if (b.isErr()) return b;
            int c = cmpVals(a, b);
            bool r = op == "=" ? c == 0 : op == "<>" ? c != 0 : op == "<" ? c < 0 : op == ">" ? c > 0 : op == "<=" ? c <= 0 : c >= 0;
            return Val::boolean(r);
        }
        double x, y;
        Val e;
        if (!num(a, x, e) || !num(b, y, e)) return e;
        double r = 0;
        if (op == "+") r = x + y;
        else if (op == "-") r = x - y;
        else if (op == "*") r = x * y;
        else if (op == "/") { if (y == 0) return Val::err("#DIV/0!"); r = x / y; }
        else if (op == "^") r = std::pow(x, y);
        if (!std::isfinite(r)) return Val::err("#NUM!");
        return Val::num(r);
    }

    // collect numbers from arguments the way SUM does: ranges skip text and logicals, direct values convert
    bool numbers(const Node& n, int own, std::vector<double>& out, Val& err, bool countText = false) {
        for (auto& k : n.kids) {
            if (k->k == Node::Ref) {
                int sheet;
                Range rg;
                if (!area(k->ref, own, sheet, rg)) { err = Val::err("#REF!"); return false; }
                bool bad = false;
                each(sheet, rg, false, [&](int, int, const Val& v) {
                    if (bad) return;
                    if (v.t == VType::Err) { err = v; bad = true; return; }
                    if (v.t == VType::Num) out.push_back(v.n);
                    else if (countText && (v.t == VType::Str || v.t == VType::Bool)) out.push_back(0);
                });
                if (bad) return false;
                continue;
            }
            Val v = eval(*k, own);
            if (v.t == VType::Err) { err = v; return false; }
            if (v.t == VType::Empty && k->k == Node::Missing) continue;
            double d;
            if (v.t == VType::Str) {
                if (!toNumber(v.s, d)) { if (countText) continue; err = Val::err("#VALUE!"); return false; }
                out.push_back(d);
            } else {
                out.push_back(v.t == VType::Empty ? 0 : v.n);
            }
        }
        return true;
    }

    Val arg(const Node& n, size_t i, int own) { return i < n.kids.size() ? eval(*n.kids[i], own) : Val{}; }
    bool argNum(const Node& n, size_t i, int own, double& d, Val& e, double def = 0) {
        if (i >= n.kids.size() || n.kids[i]->k == Node::Missing) { d = def; return true; }
        return num(eval(*n.kids[i], own), d, e);
    }
    bool truthy(const Val& v, bool& b, Val& e) {
        if (v.t == VType::Err) { e = v; return false; }
        if (v.t == VType::Str) {
            std::wstring s = ci(v.s);
            if (s == L"true") { b = true; return true; }
            if (s == L"false") { b = false; return true; }
            e = Val::err("#VALUE!");
            return false;
        }
        b = v.n != 0;
        return true;
    }

    static double roundTo(double x, int digits, int mode) {
        double p = std::pow(10.0, digits);
        double y = x * p;
        // tame binary noise (2.675 * 100 = 267.49999...)
        double ny = std::nearbyint(y);
        if (std::fabs(y - ny) < 1e-9 * std::max(1.0, std::fabs(y))) y = ny;
        double r;
        if (mode == 0) r = y < 0 ? -std::floor(-y + 0.5) : std::floor(y + 0.5);
        else if (mode == 1) r = y < 0 ? -std::ceil(-y) : std::ceil(y);
        else r = y < 0 ? -std::floor(-y) : std::floor(y);
        return r / p;
    }

    static std::u32string u32(const std::string& s) {
        std::wstring w = fromUtf8(s);
        std::u32string o;
        for (size_t i = 0; i < w.size(); ++i) {
            char32_t c = w[i];
            if (c >= 0xD800 && c < 0xDC00 && i + 1 < w.size()) { c = 0x10000 + ((c - 0xD800) << 10) + (w[i + 1] - 0xDC00); ++i; }
            o.push_back(c);
        }
        return o;
    }
    static std::string fromU32(const std::u32string& s) {
        std::wstring w;
        for (char32_t c : s) {
            if (c >= 0x10000) { c -= 0x10000; w.push_back((wchar_t)(0xD800 + (c >> 10))); w.push_back((wchar_t)(0xDC00 + (c & 0x3FF))); }
            else w.push_back((wchar_t)c);
        }
        return toUtf8(w);
    }

    Val lookupCell(int sheet, int r, int c) { return cellValue(sheet, r, c); }

    Val func(const Node& n, int own) {
        const std::string& f = n.s;
        Val e;
        double a, b, c;
        if (f == "SUM" || f == "AVERAGE" || f == "MIN" || f == "MAX" || f == "COUNT" || f == "PRODUCT" || f == "MEDIAN") {
            std::vector<double> v;
            if (!numbers(n, own, v, e)) return f == "COUNT" && e.s != "#REF!" ? Val::num((double)v.size()) : e;
            if (f == "SUM") { double s = 0; for (double x : v) s += x; return Val::num(s); }
            if (f == "PRODUCT") { double s = 1; for (double x : v) s *= x; return Val::num(v.empty() ? 0 : s); }
            if (f == "COUNT") return Val::num((double)v.size());
            if (f == "AVERAGE") { if (v.empty()) return Val::err("#DIV/0!"); double s = 0; for (double x : v) s += x; return Val::num(s / v.size()); }
            if (v.empty()) return f == "MEDIAN" ? Val::err("#NUM!") : Val::num(0);
            if (f == "MIN") return Val::num(*std::min_element(v.begin(), v.end()));
            if (f == "MAX") return Val::num(*std::max_element(v.begin(), v.end()));
            std::sort(v.begin(), v.end());
            size_t m = v.size() / 2;
            return Val::num(v.size() % 2 ? v[m] : (v[m - 1] + v[m]) / 2);
        }
        if (f == "COUNTA" || f == "COUNTBLANK") {
            double cnt = 0;
            for (auto& k : n.kids) {
                if (k->k == Node::Ref) {
                    int sheet;
                    Range rg;
                    if (!area(k->ref, own, sheet, rg)) return Val::err("#REF!");
                    if (f == "COUNTA") {
                        each(sheet, rg, false, [&](int, int, const Val& v) { if (v.t != VType::Empty) cnt += 1; });
                    } else {
                        double filled = 0;
                        each(sheet, rg, false, [&](int, int, const Val& v) { if (v.t != VType::Empty && !(v.t == VType::Str && v.s.empty())) filled += 1; });
                        cnt += (double)(rg.r1 - rg.r0 + 1) * (rg.c1 - rg.c0 + 1) - filled;
                    }
                } else if (f == "COUNTA") {
                    if (k->k != Node::Missing) cnt += 1;
                }
            }
            return Val::num(cnt);
        }
        if (f == "IF") {
            if (n.kids.empty()) return Val::err("#VALUE!");
            bool t;
            if (!truthy(arg(n, 0, own), t, e)) return e;
            if (t) return n.kids.size() > 1 ? (n.kids[1]->k == Node::Missing ? Val::num(0) : eval(*n.kids[1], own)) : Val::boolean(true);
            return n.kids.size() > 2 ? (n.kids[2]->k == Node::Missing ? Val::num(0) : eval(*n.kids[2], own)) : Val::boolean(false);
        }
        if (f == "IFERROR" || f == "IFNA") {
            Val v = arg(n, 0, own);
            bool hit = f == "IFERROR" ? v.isErr() : (v.isErr() && v.s == "#N/A");
            return hit ? arg(n, 1, own) : v;
        }
        if (f == "AND" || f == "OR") {
            bool acc = f == "AND";
            bool any = false;
            for (auto& k : n.kids) {
                auto take = [&](const Val& v) -> bool {
                    if (v.t == VType::Err) { e = v; return false; }
                    if (v.t == VType::Num || v.t == VType::Bool) {
                        any = true;
                        if (f == "AND") acc = acc && v.n != 0;
                        else acc = acc || v.n != 0;
                    }
                    return true;
                };
                if (k->k == Node::Ref) {
                    int sheet;
                    Range rg;
                    if (!area(k->ref, own, sheet, rg)) return Val::err("#REF!");
                    bool ok = true;
                    each(sheet, rg, false, [&](int, int, const Val& v) { if (ok) ok = take(v); });
                    if (!ok) return e;
                } else {
                    Val v = eval(*k, own);
                    bool b2;
                    if (v.t == VType::Str) { if (!truthy(v, b2, e)) return e; v = Val::boolean(b2); }
                    if (!take(v)) return e;
                }
            }
            if (!any) return Val::err("#VALUE!");
            return Val::boolean(acc);
        }
        if (f == "NOT") { bool t; if (!truthy(arg(n, 0, own), t, e)) return e; return Val::boolean(!t); }
        if (f == "TRUE") return Val::boolean(true);
        if (f == "FALSE") return Val::boolean(false);
        if (f == "ROUND" || f == "ROUNDUP" || f == "ROUNDDOWN") {
            if (!argNum(n, 0, own, a, e) || !argNum(n, 1, own, b, e)) return e;
            return Val::num(roundTo(a, (int)b, f == "ROUND" ? 0 : f == "ROUNDUP" ? 1 : 2));
        }
        if (f == "INT") { if (!argNum(n, 0, own, a, e)) return e; return Val::num(std::floor(a)); }
        if (f == "ABS") { if (!argNum(n, 0, own, a, e)) return e; return Val::num(std::fabs(a)); }
        if (f == "SIGN") { if (!argNum(n, 0, own, a, e)) return e; return Val::num(a > 0 ? 1 : a < 0 ? -1 : 0); }
        if (f == "SQRT") { if (!argNum(n, 0, own, a, e)) return e; if (a < 0) return Val::err("#NUM!"); return Val::num(std::sqrt(a)); }
        if (f == "EXP") { if (!argNum(n, 0, own, a, e)) return e; return Val::num(std::exp(a)); }
        if (f == "LN" || f == "LOG10") {
            if (!argNum(n, 0, own, a, e)) return e;
            if (a <= 0) return Val::err("#NUM!");
            return Val::num(f == "LN" ? std::log(a) : std::log10(a));
        }
        if (f == "PI") return Val::num(3.14159265358979323846);
        if (f == "MOD") {
            if (!argNum(n, 0, own, a, e) || !argNum(n, 1, own, b, e)) return e;
            if (b == 0) return Val::err("#DIV/0!");
            return Val::num(a - b * std::floor(a / b));
        }
        if (f == "POWER") {
            if (!argNum(n, 0, own, a, e) || !argNum(n, 1, own, b, e)) return e;
            double r = std::pow(a, b);
            if (!std::isfinite(r)) return Val::err("#NUM!");
            return Val::num(r);
        }
        if (f == "LEN") { Val v = arg(n, 0, own); if (v.isErr()) return v; return Val::num((double)u32(text(v)).size()); }
        if (f == "UPPER" || f == "LOWER") {
            Val v = arg(n, 0, own);
            if (v.isErr()) return v;
            std::wstring w = fromUtf8(text(v));
            return Val::str(toUtf8(f == "UPPER" ? upper(w) : lower(w)));
        }
        if (f == "TRIM") {
            Val v = arg(n, 0, own);
            if (v.isErr()) return v;
            std::string s = text(v), o;
            for (char ch : s) { if (ch == ' ' && (o.empty() || o.back() == ' ')) continue; o += ch; }
            while (!o.empty() && o.back() == ' ') o.pop_back();
            return Val::str(o);
        }
        if (f == "LEFT" || f == "RIGHT") {
            Val v = arg(n, 0, own);
            if (v.isErr()) return v;
            if (!argNum(n, 1, own, a, e, 1)) return e;
            if (a < 0) return Val::err("#VALUE!");
            std::u32string s = u32(text(v));
            size_t k = std::min(s.size(), (size_t)a);
            return Val::str(fromU32(f == "LEFT" ? s.substr(0, k) : s.substr(s.size() - k)));
        }
        if (f == "MID") {
            Val v = arg(n, 0, own);
            if (v.isErr()) return v;
            if (!argNum(n, 1, own, a, e) || !argNum(n, 2, own, b, e)) return e;
            if (a < 1 || b < 0) return Val::err("#VALUE!");
            std::u32string s = u32(text(v));
            size_t st = (size_t)a - 1;
            if (st >= s.size()) return Val::str("");
            return Val::str(fromU32(s.substr(st, (size_t)b)));
        }
        if (f == "CONCATENATE" || f == "CONCAT") {
            std::string o;
            for (auto& k : n.kids) {
                if (k->k == Node::Ref && f == "CONCAT") {
                    int sheet;
                    Range rg;
                    if (!area(k->ref, own, sheet, rg)) return Val::err("#REF!");
                    bool bad = false;
                    each(sheet, rg, false, [&](int, int, const Val& v) { if (v.isErr()) { e = v; bad = true; } else o += text(v); });
                    if (bad) return e;
                    continue;
                }
                Val v = eval(*k, own);
                if (v.isErr()) return v;
                o += text(v);
            }
            return Val::str(o);
        }
        if (f == "VALUE") {
            Val v = arg(n, 0, own);
            if (v.isErr()) return v;
            if (v.t == VType::Num) return v;
            double d;
            if (toNumber(text(v), d)) return Val::num(d);
            return Val::err("#VALUE!");
        }
        if (f == "TODAY" || f == "NOW") {
            time_t t = time(nullptr);
            struct tm lt {};
#if defined(_WIN32)
            localtime_s(&lt, &t);
#else
            localtime_r(&t, &lt);
#endif
            double d = dateSerial(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
            if (f == "NOW") d += (lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec) / 86400.0;
            return Val::num(d);
        }
        if (f == "DATE") {
            if (!argNum(n, 0, own, a, e) || !argNum(n, 1, own, b, e) || !argNum(n, 2, own, c, e)) return e;
            int y = (int)a;
            if (y < 1900) y += 1900;
            return Val::num(dateSerial(y, (int)b, (int)c));
        }
        if (f == "YEAR" || f == "MONTH" || f == "DAY") {
            if (!argNum(n, 0, own, a, e)) return e;
            if (a < 0) return Val::err("#NUM!");
            int y, m, d, hh, mm, ss;
            serialToDate(a, y, m, d, hh, mm, ss);
            return Val::num(f == "YEAR" ? y : f == "MONTH" ? m : d);
        }
        if (f == "ISBLANK") { Val v = arg(n, 0, own); return Val::boolean(v.t == VType::Empty); }
        if (f == "ISNUMBER") { Val v = arg(n, 0, own); return Val::boolean(v.t == VType::Num); }
        if (f == "ISTEXT") { Val v = arg(n, 0, own); return Val::boolean(v.t == VType::Str); }
        if (f == "ISERROR") { Val v = arg(n, 0, own); return Val::boolean(v.t == VType::Err); }
        if (f == "SUMIF" || f == "COUNTIF" || f == "AVERAGEIF") {
            if (n.kids.size() < 2 || n.kids[0]->k != Node::Ref) return Val::err("#VALUE!");
            int sheet, sheet2 = -1;
            Range rg, rg2;
            if (!area(n.kids[0]->ref, own, sheet, rg)) return Val::err("#REF!");
            Val cv = eval(*n.kids[1], own);
            if (cv.isErr()) return cv;
            Criteria cr(cv);
            bool hasSum = f != "COUNTIF" && n.kids.size() > 2 && n.kids[2]->k == Node::Ref;
            if (hasSum && !area(n.kids[2]->ref, own, sheet2, rg2)) return Val::err("#REF!");
            double sum = 0, cnt = 0;
            bool blanks = cr.v.t == VType::Empty || (cr.op == "<>");
            each(sheet, rg, blanks, [&](int r, int col, const Val& v) {
                if (!cr.match(v)) return;
                cnt += 1;
                if (f == "COUNTIF") return;
                Val sv = hasSum ? cellValue(sheet2, rg2.r0 + (r - rg.r0), rg2.c0 + (col - rg.c0)) : v;
                if (sv.t == VType::Num) sum += sv.n;
                else if (f == "AVERAGEIF") cnt -= 1;
            });
            if (f == "COUNTIF") return Val::num(cnt);
            if (f == "SUMIF") return Val::num(sum);
            if (cnt <= 0) return Val::err("#DIV/0!");
            return Val::num(sum / cnt);
        }
        if (f == "VLOOKUP") {
            if (n.kids.size() < 3 || n.kids[1]->k != Node::Ref) return Val::err("#VALUE!");
            Val key = arg(n, 0, own);
            if (key.isErr()) return key;
            int sheet;
            Range rg;
            if (!area(n.kids[1]->ref, own, sheet, rg)) return Val::err("#REF!");
            if (!argNum(n, 2, own, a, e)) return e;
            int col = (int)a;
            if (col < 1 || rg.c0 + col - 1 > rg.c1) return Val::err("#REF!");
            bool approx = true;
            if (n.kids.size() > 3) { if (!truthy(arg(n, 3, own), approx, e)) return e; }
            int found = -1;
            for (int r = rg.r0; r <= std::min(rg.r1, wb.sheets[(size_t)sheet].usedRows() - 1); ++r) {
                Val v = cellValue(sheet, r, rg.c0);
                if (approx) {
                    if (v.t == VType::Empty) continue;
                    if (cmpVals(v, key) <= 0 && (v.t == key.t || (key.t == VType::Num && v.t == VType::Num))) found = r;
                    else if (v.t == key.t) break;
                } else {
                    bool eq = key.t == VType::Str && v.t == VType::Str ? wildMatch(ci(key.s), 0, ci(v.s), 0) : (v.t == key.t && cmpVals(v, key) == 0);
                    if (eq) { found = r; break; }
                }
            }
            if (found < 0) return Val::err("#N/A");
            return cellValue(sheet, found, rg.c0 + col - 1);
        }
        if (f == "MATCH") {
            if (n.kids.size() < 2 || n.kids[1]->k != Node::Ref) return Val::err("#N/A");
            Val key = arg(n, 0, own);
            if (key.isErr()) return key;
            int sheet;
            Range rg;
            if (!area(n.kids[1]->ref, own, sheet, rg)) return Val::err("#REF!");
            if (!argNum(n, 2, own, a, e, 1)) return e;
            int type = (int)a;
            bool vertical = rg.c0 == rg.c1;
            int len = vertical ? rg.r1 - rg.r0 + 1 : rg.c1 - rg.c0 + 1;
            len = std::min(len, 1048576);
            int found = -1;
            for (int i = 0; i < len; ++i) {
                Val v = vertical ? cellValue(sheet, rg.r0 + i, rg.c0) : cellValue(sheet, rg.r0, rg.c0 + i);
                if (vertical && rg.r0 + i >= wb.sheets[(size_t)sheet].usedRows()) break;
                if (type == 0) {
                    bool eq = key.t == VType::Str && v.t == VType::Str ? wildMatch(ci(key.s), 0, ci(v.s), 0) : (v.t == key.t && cmpVals(v, key) == 0);
                    if (eq) { found = i; break; }
                } else if (v.t != VType::Empty) {
                    int cmp = cmpVals(v, key);
                    if (type > 0) { if (cmp <= 0) found = i; else break; }
                    else { if (cmp >= 0) found = i; else break; }
                }
            }
            if (found < 0) return Val::err("#N/A");
            return Val::num(found + 1);
        }
        if (f == "INDEX") {
            if (n.kids.empty() || n.kids[0]->k != Node::Ref) return Val::err("#VALUE!");
            int sheet;
            Range rg;
            if (!area(n.kids[0]->ref, own, sheet, rg)) return Val::err("#REF!");
            if (!argNum(n, 1, own, a, e, 0) || !argNum(n, 2, own, b, e, 0)) return e;
            int r = (int)a, col = (int)b;
            if (rg.r0 == rg.r1 && n.kids.size() == 2) { col = r; r = 1; }
            if (r == 0) r = 1;
            if (col == 0) col = 1;
            if (r < 1 || col < 1 || rg.r0 + r - 1 > rg.r1 || rg.c0 + col - 1 > rg.c1) return Val::err("#REF!");
            return cellValue(sheet, rg.r0 + r - 1, rg.c0 + col - 1);
        }
        unknownFn = true;
        return Val::err("#NAME?");
    }
};

// rewrite every reference of a formula with fn; other text stays byte for byte
std::string mapRefs(const std::string& f, const std::function<void(RefTok&)>& fn) {
    std::vector<Tok> t = tokenize(f);
    bool any = false;
    for (auto& k : t) {
        if (k.t != T::Ref || k.ref.bad) continue;
        RefTok before = k.ref;
        fn(k.ref);
        std::string nt = refText(k.ref);
        // keep the original spelling when nothing changed
        if (k.ref.bad || nt != refText(before)) { k.text = nt; any = true; }
    }
    return any ? join(t) : f;
}

}  // namespace

bool knownFunction(const std::string& upperName) {
    for (auto f : kFunctions) if (upperName == f) return true;
    return false;
}

std::string shiftFormula(const std::string& f, int dr, int dc) {
    return mapRefs(f, [&](RefTok& r) {
        auto mv = [&](CellAddr& a) {
            if (a.row >= 0 && !a.absRow) { a.row += dr; if (a.row < 0 || a.row >= kMaxRows) r.bad = true; }
            if (a.col >= 0 && !a.absCol) { a.col += dc; if (a.col < 0 || a.col >= kMaxCols) r.bad = true; }
        };
        mv(r.a);
        if (r.range) mv(r.b);
    });
}

std::string adjustFormula(const std::string& f, const std::string& own, const std::string& target, bool rows, int at, int n) {
    return mapRefs(f, [&](RefTok& r) {
        std::string sh = r.hasSheet ? r.sheet : own;
        if (toUtf8(lower(fromUtf8(sh))) != toUtf8(lower(fromUtf8(target)))) return;
        auto get = [&](CellAddr& a) -> int& { return rows ? a.row : a.col; };
        int& x0 = get(r.a);
        if (x0 < 0) return;   // whole columns when rows move (or the reverse): unchanged
        if (!r.range) {
            if (n > 0) { if (x0 >= at) x0 += n; }
            else {
                int d = -n;
                if (x0 >= at && x0 < at + d) r.bad = true;
                else if (x0 >= at + d) x0 -= d;
            }
            return;
        }
        int& x1 = get(r.b);
        int lo = std::min(x0, x1), hi = std::max(x0, x1);
        if (n > 0) {
            if (lo >= at) lo += n;
            if (hi >= at) hi += n;
        } else {
            int d = -n, end = at + d;   // deleted [at, end)
            if (lo >= at && hi < end) { r.bad = true; return; }
            auto mapEdge = [&](int v, bool isLo) {
                if (v < at) return v;
                if (v >= end) return v - d;
                return isLo ? at : at - 1;
            };
            lo = mapEdge(lo, true);
            hi = mapEdge(hi, false);
            if (hi < lo) { r.bad = true; return; }
        }
        if (x0 <= x1) { x0 = lo; x1 = hi; }
        else { x0 = hi; x1 = lo; }
    });
}

std::string renameInFormula(const std::string& f, const std::string& from, const std::string& to) {
    return mapRefs(f, [&](RefTok& r) {
        if (r.hasSheet && toUtf8(lower(fromUtf8(r.sheet))) == toUtf8(lower(fromUtf8(from)))) r.sheet = to;
    });
}

std::string normalizeFormula(const std::string& f) {
    // typed by a person: ';' separators and lower-case names are fine; files want ',' and upper case
    std::vector<Tok> t = tokenize(f);
    bool semis = false;
    for (auto& k : t) if (k.t == T::Comma && k.text == ";") semis = true;
    for (size_t i = 0; i < t.size(); ++i) {
        Tok& k = t[i];
        if (k.t == T::Func) k.text = toUtf8(upper(fromUtf8(k.text)));
        else if (k.t == T::Name) {
            std::string u = toUtf8(upper(fromUtf8(k.text)));
            if (u == "TRUE" || u == "FALSE") k.text = u;
        } else if (k.t == T::Ref) {
            if (!k.ref.bad) k.text = refText(k.ref);
        } else if (k.t == T::Comma) {
            if (semis && k.text == ",") {
                // with ';' separators a comma between digits is a decimal comma: 1,5
                bool numL = i > 0 && t[i - 1].t == T::Num, numR = i + 1 < t.size() && t[i + 1].t == T::Num;
                if (numL && numR) {
                    t[i - 1].text += "." + t[i + 1].text;
                    k.text.clear();
                    t[i + 1].text.clear();
                    t[i + 1].t = T::Space;
                    continue;
                }
            }
            k.text = ",";
        }
    }
    return join(t);
}

void Workbook::recalc() {
    Eval ev(*this);
    for (int pass = 0; pass < 64; ++pass) {
        ev.deferred = 0;
        for (size_t s = 0; s < sheets.size(); ++s)
            for (auto& [k, c] : sheets[s].cells)
                if (!c.formula.empty()) ev.computeCell((int)s, k, c);
        if (!ev.deferred) break;
    }
}

}  // namespace sc::sheet
