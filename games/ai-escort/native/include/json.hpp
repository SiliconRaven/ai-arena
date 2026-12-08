#pragma once
// Minimal zero-dependency JSON parser and serializer for AI Escort.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace json {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<Value> a;
    std::map<std::string, Value> o;

    static Value make_null() { return Value(); }
    static Value make_bool(bool v) { Value x; x.type = Type::Bool; x.b = v; return x; }
    static Value make_num(double v) { Value x; x.type = Type::Number; x.n = v; return x; }
    static Value make_int(int64_t v) { return make_num(static_cast<double>(v)); }
    static Value make_str(std::string v) { Value x; x.type = Type::String; x.s = std::move(v); return x; }
    static Value make_arr() { Value x; x.type = Type::Array; return x; }
    static Value make_obj() { Value x; x.type = Type::Object; return x; }

    bool is_null() const { return type == Type::Null; }
    bool is_obj() const { return type == Type::Object; }
    bool is_arr() const { return type == Type::Array; }

    bool has(const std::string& k) const {
        return type == Type::Object && o.find(k) != o.end();
    }
    const Value& at(const std::string& k) const {
        auto it = o.find(k);
        if (it == o.end()) throw std::runtime_error("missing JSON key: " + k);
        return it->second;
    }
    double num(const std::string& k, double def = 0.0) const {
        auto it = o.find(k);
        return (it != o.end() && it->second.type == Type::Number) ? it->second.n : def;
    }
    int integer(const std::string& k, int def = 0) const {
        return static_cast<int>(std::llround(num(k, static_cast<double>(def))));
    }
    bool boolean(const std::string& k, bool def = false) const {
        auto it = o.find(k);
        return (it != o.end() && it->second.type == Type::Bool) ? it->second.b : def;
    }
    std::string str(const std::string& k, const std::string& def = "") const {
        auto it = o.find(k);
        return (it != o.end() && it->second.type == Type::String) ? it->second.s : def;
    }
};

class Parser {
    const std::string& src;
    size_t pos = 0;

    void skip_ws() {
        while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n'))
            ++pos;
    }
    char peek() {
        skip_ws();
        if (pos >= src.size()) throw std::runtime_error("unexpected EOF in JSON");
        return src[pos];
    }
    void expect(char c) {
        if (peek() != c) throw std::runtime_error(std::string("expected '") + c + "' in JSON");
        ++pos;
    }
    std::string parse_string() {
        expect('"');
        std::string out;
        while (pos < src.size()) {
            char c = src[pos++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos >= src.size()) throw std::runtime_error("bad escape in JSON");
                char e = src[pos++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos + 4 > src.size()) throw std::runtime_error("bad unicode escape");
                        unsigned code = std::stoul(src.substr(pos, 4), nullptr, 16);
                        pos += 4;
                        if (code < 0x80) {
                            out.push_back(static_cast<char>(code));
                        } else if (code < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("unterminated JSON string");
    }
    Value parse_number() {
        skip_ws();
        size_t start = pos;
        if (src[pos] == '-') ++pos;
        while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])) ||
               src[pos] == '.' || src[pos] == 'e' || src[pos] == 'E' || src[pos] == '+' || src[pos] == '-')) {
            if ((src[pos] == '+' || src[pos] == '-') && pos > start && src[pos - 1] != 'e' && src[pos - 1] != 'E')
                break;
            ++pos;
        }
        return Value::make_num(std::stod(src.substr(start, pos - start)));
    }
    Value parse_array() {
        expect('[');
        Value arr = Value::make_arr();
        if (peek() == ']') { ++pos; return arr; }
        while (true) {
            arr.a.push_back(parse_value());
            char c = peek();
            if (c == ']') { ++pos; break; }
            expect(',');
        }
        return arr;
    }
    Value parse_object() {
        expect('{');
        Value obj = Value::make_obj();
        if (peek() == '}') { ++pos; return obj; }
        while (true) {
            std::string k = parse_string();
            expect(':');
            obj.o[std::move(k)] = parse_value();
            char c = peek();
            if (c == '}') { ++pos; break; }
            expect(',');
        }
        return obj;
    }

public:
    explicit Parser(const std::string& s) : src(s) {}
    Value parse_value() {
        char c = peek();
        if (c == '"') return Value::make_str(parse_string());
        if (c == '[') return parse_array();
        if (c == '{') return parse_object();
        if (c == 't' && src.compare(pos, 4, "true") == 0) { pos += 4; return Value::make_bool(true); }
        if (c == 'f' && src.compare(pos, 5, "false") == 0) { pos += 5; return Value::make_bool(false); }
        if (c == 'n' && src.compare(pos, 4, "null") == 0) { pos += 4; return Value::make_null(); }
        return parse_number();
    }
};

inline Value parse(const std::string& text) {
    Parser p(text);
    return p.parse_value();
}

inline std::string escape_str(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

inline std::string fmt_num(double v) {
    if (!std::isfinite(v)) return "0";
    double r = std::round(v * 1000.0) / 1000.0;
    if (std::fabs(r) < 1e-9) r = 0.0;
    if (std::fabs(r - std::round(r)) < 1e-9) {
        return std::to_string(static_cast<int64_t>(std::llround(r)));
    }
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.3f", r);
    std::string s(buf);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

}  // namespace json
