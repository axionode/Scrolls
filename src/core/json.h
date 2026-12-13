#pragma once
// Minimal JSON for small internal payloads (journal changes, recurrence, saved views). UTF-8 strings.
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace sc::json {

struct Value {
    enum class T { Null, Bool, Num, Str, Arr, Obj } t = T::Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Value> a;
    std::vector<std::pair<std::string, Value>> o;

    static Value str(std::string v) { Value x; x.t = T::Str; x.s = std::move(v); return x; }
    static Value num(double v) { Value x; x.t = T::Num; x.n = v; return x; }
    static Value boolean(bool v) { Value x; x.t = T::Bool; x.b = v; return x; }
    static Value arr() { Value x; x.t = T::Arr; return x; }
    static Value obj() { Value x; x.t = T::Obj; return x; }

    Value& set(const std::string& k, Value v);
    Value& push(Value v) { a.push_back(std::move(v)); return *this; }
    const Value* get(const std::string& k) const;
    double getNum(const std::string& k, double def = 0) const;
    std::string getStr(const std::string& k, const std::string& def = {}) const;
    bool getBool(const std::string& k, bool def = false) const;
};

std::string write(const Value& v);
bool parse(const std::string& text, Value& out);  // false on malformed input, never throws

}  // namespace sc::json
