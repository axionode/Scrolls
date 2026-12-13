#include "core/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace sc::json {

Value& Value::set(const std::string& k, Value v) {
    t = T::Obj;
    for (auto& [kk, vv] : o) if (kk == k) { vv = std::move(v); return *this; }
    o.emplace_back(k, std::move(v));
    return *this;
}
const Value* Value::get(const std::string& k) const {
    for (auto& [kk, vv] : o) if (kk == k) return &vv;
    return nullptr;
}
double Value::getNum(const std::string& k, double def) const { auto v = get(k); return v && v->t == T::Num ? v->n : def; }
std::string Value::getStr(const std::string& k, const std::string& def) const { auto v = get(k); return v && v->t == T::Str ? v->s : def; }
bool Value::getBool(const std::string& k, bool def) const { auto v = get(k); return v && v->t == T::Bool ? v->b : def; }

static void esc(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, 8, "\\u%04x", c); out += b; }
                else out += (char)c;
        }
    }
    out += '"';
}

static void wr(std::string& out, const Value& v) {
    switch (v.t) {
        case Value::T::Null: out += "null"; break;
        case Value::T::Bool: out += v.b ? "true" : "false"; break;
        case Value::T::Num: {
            char b[32];
            if (std::fabs(v.n - std::round(v.n)) < 1e-9 && std::fabs(v.n) < 9e15) std::snprintf(b, 32, "%lld", (long long)std::llround(v.n));
            else std::snprintf(b, 32, "%.10g", v.n);
            out += b;
            break;
        }
        case Value::T::Str: esc(out, v.s); break;
        case Value::T::Arr:
            out += '[';
            for (size_t i = 0; i < v.a.size(); ++i) { if (i) out += ','; wr(out, v.a[i]); }
            out += ']';
            break;
        case Value::T::Obj:
            out += '{';
            for (size_t i = 0; i < v.o.size(); ++i) { if (i) out += ','; esc(out, v.o[i].first); out += ':'; wr(out, v.o[i].second); }
            out += '}';
            break;
    }
}

std::string write(const Value& v) { std::string o; wr(o, v); return o; }

namespace {
struct P {
    const std::string& s;
    size_t i = 0;
    int depth = 0;
    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i; }
    bool lit(const char* w) {
        size_t n = 0; while (w[n]) ++n;
        if (s.compare(i, n, w) != 0) return false;
        i += n; return true;
    }
    static void putUtf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }
    bool hex4(unsigned& v) {
        if (i + 4 > s.size()) return false;
        v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    bool str(std::string& o) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\') {
                if (i >= s.size()) return false;
                char e = s[i++];
                switch (e) {
                    case 'n': o += '\n'; break;
                    case 'r': o += '\r'; break;
                    case 't': o += '\t'; break;
                    case 'b': o += '\b'; break;
                    case 'f': o += '\f'; break;
                    case 'u': {
                        unsigned cp;
                        if (!hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                            i += 2;
                            unsigned lo;
                            if (!hex4(lo)) return false;
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                        putUtf8(o, cp);
                        break;
                    }
                    default: o += e;
                }
            } else {
                o += c;
            }
        }
        return false;
    }
    bool val(Value& v) {
        if (++depth > 64) return false;
        ws();
        if (i >= s.size()) return false;
        char c = s[i];
        bool ok = false;
        if (c == '{') {
            v = Value::obj(); ++i; ws();
            if (i < s.size() && s[i] == '}') { ++i; ok = true; }
            else for (;;) {
                ws(); std::string k;
                if (!str(k)) break;
                ws(); if (i >= s.size() || s[i] != ':') break; ++i;
                Value x; if (!val(x)) break;
                v.o.emplace_back(std::move(k), std::move(x));
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; ok = true; }
                break;
            }
        } else if (c == '[') {
            v = Value::arr(); ++i; ws();
            if (i < s.size() && s[i] == ']') { ++i; ok = true; }
            else for (;;) {
                Value x; if (!val(x)) break;
                v.a.push_back(std::move(x)); ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; ok = true; }
                break;
            }
        } else if (c == '"') {
            v = Value::str({}); ok = str(v.s);
        } else if (lit("true")) { v = Value::boolean(true); ok = true; }
        else if (lit("false")) { v = Value::boolean(false); ok = true; }
        else if (lit("null")) { v = Value(); ok = true; }
        else {
            const char* b = s.c_str() + i;
            char* e = nullptr;
            double d = std::strtod(b, &e);
            if (e != b) { i += (size_t)(e - b); v = Value::num(d); ok = true; }
        }
        --depth;
        return ok;
    }
};
}  // namespace

bool parse(const std::string& text, Value& out) {
    P p{text};
    Value v;
    if (!p.val(v)) return false;
    p.ws();
    if (p.i != text.size()) return false;
    out = std::move(v);
    return true;
}

}  // namespace sc::json
