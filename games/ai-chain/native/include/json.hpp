#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace chain_json {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
    using Array = std::vector<Value>;
    using Object = std::map<std::string, Value>;

    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    Array arr_val;
    Object obj_val;

    Value() = default;
    static Value make_null() { return Value{}; }
    static Value make_bool(bool b) {
        Value v;
        v.type = Type::Bool;
        v.bool_val = b;
        return v;
    }
    static Value make_number(double d) {
        Value v;
        v.type = Type::Number;
        v.num_val = std::isfinite(d) ? d : 0.0;
        return v;
    }
    static Value make_int(int64_t i) {
        Value v;
        v.type = Type::Number;
        v.num_val = static_cast<double>(i);
        return v;
    }
    static Value make_string(std::string s) {
        Value v;
        v.type = Type::String;
        v.str_val = std::move(s);
        return v;
    }
    static Value make_array(Array a = {}) {
        Value v;
        v.type = Type::Array;
        v.arr_val = std::move(a);
        return v;
    }
    static Value make_object(Object o = {}) {
        Value v;
        v.type = Type::Object;
        v.obj_val = std::move(o);
        return v;
    }

    bool is_null() const { return type == Type::Null; }
    bool is_bool() const { return type == Type::Bool; }
    bool is_number() const { return type == Type::Number; }
    bool is_string() const { return type == Type::String; }
    bool is_array() const { return type == Type::Array; }
    bool is_object() const { return type == Type::Object; }

    const Value* find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = obj_val.find(key);
        return it == obj_val.end() ? nullptr : &it->second;
    }

    double get_number(const std::string& key, double fallback = 0.0) const {
        const Value* v = find(key);
        if (!v || !v->is_number()) return fallback;
        return std::isfinite(v->num_val) ? v->num_val : fallback;
    }

    int64_t get_int(const std::string& key, int64_t fallback = 0) const {
        const Value* v = find(key);
        if (!v || !v->is_number() || !std::isfinite(v->num_val)) return fallback;
        // Clamp before rounding: llround of a value outside int64 range is undefined.
        const double lim = 9.0e18;
        const double d = v->num_val > lim ? lim : (v->num_val < -lim ? -lim : v->num_val);
        return static_cast<int64_t>(std::llround(d));
    }

    bool get_bool(const std::string& key, bool fallback = false) const {
        const Value* v = find(key);
        if (!v || !v->is_bool()) return fallback;
        return v->bool_val;
    }

    std::string get_string(const std::string& key, const std::string& fallback = "") const {
        const Value* v = find(key);
        if (!v || !v->is_string()) return fallback;
        return v->str_val;
    }
};

class Parser {
public:
    explicit Parser(const std::string& src) : s_(src) {}

    Value parse() {
        skip_ws();
        Value v = parse_value();
        skip_ws();
        if (pos_ != s_.size()) {
            throw std::runtime_error("Unexpected trailing characters in JSON");
        }
        return v;
    }

private:
    // Untrusted input (bot replies relayed by the runner) must never crash the referee:
    // nesting is capped, numbers never throw, and the non-standard tokens NaN / Infinity /
    // -Infinity that Python's json module emits are accepted and stored as 0 by make_number.
    static constexpr int kMaxDepth = 256;
    const std::string& s_;
    size_t pos_ = 0;
    int depth_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    char peek() const {
        if (pos_ >= s_.size()) throw std::runtime_error("Unexpected end of JSON");
        return s_[pos_];
    }

    char next() {
        char c = peek();
        ++pos_;
        return c;
    }

    Value parse_value() {
        skip_ws();
        char c = peek();
        if (c == '{') return parse_object();
        if (c == '[') return parse_array();
        if (c == '"') return Value::make_string(parse_string());
        if (c == 't') {
            expect("true");
            return Value::make_bool(true);
        }
        if (c == 'f') {
            expect("false");
            return Value::make_bool(false);
        }
        if (c == 'n') {
            expect("null");
            return Value::make_null();
        }
        if (c == 'N') {
            expect("NaN");
            return Value::make_number(0.0);
        }
        if (c == 'I') {
            expect("Infinity");
            return Value::make_number(0.0);
        }
        if (c == '-' && pos_ + 1 < s_.size() && s_[pos_ + 1] == 'I') {
            ++pos_;
            expect("Infinity");
            return Value::make_number(0.0);
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parse_number();
        }
        throw std::runtime_error(std::string("Unexpected JSON token: ") + c);
    }

    void expect(const char* lit) {
        for (const char* p = lit; *p; ++p) {
            if (next() != *p) throw std::runtime_error("Invalid JSON literal");
        }
    }

    std::string parse_string() {
        if (next() != '"') throw std::runtime_error("Expected '\"'");
        std::string out;
        while (pos_ < s_.size()) {
            char c = next();
            if (c == '"') return out;
            if (c == '\\') {
                char esc = next();
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) throw std::runtime_error("Truncated unicode escape");
                        unsigned int cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = next();
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                            else throw std::runtime_error("Invalid hex in \\u escape");
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default:
                        throw std::runtime_error("Invalid escape sequence");
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("Unterminated string");
    }

    Value parse_number() {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
            throw std::runtime_error("Invalid JSON number");
        }
        if (s_[pos_] == '0') {
            ++pos_;
        } else {
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                throw std::runtime_error("Invalid fraction in JSON number");
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                throw std::runtime_error("Invalid exponent in JSON number");
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        // strtod never throws: out-of-range values become +-HUGE_VAL (stored as 0 by make_number)
        // and subnormals stay finite, unlike std::stod which throws std::out_of_range for both.
        const std::string text = s_.substr(start, pos_ - start);
        double d = std::strtod(text.c_str(), nullptr);
        return Value::make_number(d);
    }

    void enter() {
        if (++depth_ > kMaxDepth) throw std::runtime_error("JSON nested too deeply");
    }

    Value parse_array() {
        next();  // '['
        enter();
        Value::Array arr;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            --depth_;
            return Value::make_array(std::move(arr));
        }
        while (true) {
            arr.push_back(parse_value());
            skip_ws();
            char c = next();
            if (c == ']') break;
            if (c != ',') throw std::runtime_error("Expected ',' or ']' in array");
        }
        --depth_;
        return Value::make_array(std::move(arr));
    }

    Value parse_object() {
        next();  // '{'
        enter();
        Value::Object obj;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            --depth_;
            return Value::make_object(std::move(obj));
        }
        while (true) {
            skip_ws();
            std::string key = parse_string();
            skip_ws();
            if (next() != ':') throw std::runtime_error("Expected ':' in object");
            obj[std::move(key)] = parse_value();
            skip_ws();
            char c = next();
            if (c == '}') break;
            if (c != ',') throw std::runtime_error("Expected ',' or '}' in object");
        }
        --depth_;
        return Value::make_object(std::move(obj));
    }
};

inline Value parse(const std::string& src) {
    return Parser(src).parse();
}

inline void write_escaped(std::ostringstream& oss, const std::string& s) {
    oss.put('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    oss << buf;
                } else {
                    oss.put(static_cast<char>(c));
                }
        }
    }
    oss.put('"');
}

inline void dump_into(std::ostringstream& oss, const Value& v) {
    switch (v.type) {
        case Type::Null:
            oss << "null";
            break;
        case Type::Bool:
            oss << (v.bool_val ? "true" : "false");
            break;
        case Type::Number: {
            double d = std::isfinite(v.num_val) ? v.num_val : 0.0;
            if (std::abs(d) < 1e-12) d = 0.0;
            double rounded = std::round(d);
            if (std::abs(d - rounded) < 1e-9 && std::abs(rounded) < 9e15) {
                oss << static_cast<int64_t>(rounded);
            } else {
                std::ostringstream num;
                num << std::setprecision(10) << d;
                oss << num.str();
            }
            break;
        }
        case Type::String:
            write_escaped(oss, v.str_val);
            break;
        case Type::Array:
            oss.put('[');
            for (size_t i = 0; i < v.arr_val.size(); ++i) {
                if (i > 0) oss.put(',');
                dump_into(oss, v.arr_val[i]);
            }
            oss.put(']');
            break;
        case Type::Object:
            oss.put('{');
            bool first = true;
            for (const auto& kv : v.obj_val) {
                if (!first) oss.put(',');
                first = false;
                write_escaped(oss, kv.first);
                oss.put(':');
                dump_into(oss, kv.second);
            }
            oss.put('}');
            break;
    }
}

inline std::string dump(const Value& v) {
    std::ostringstream oss;
    dump_into(oss, v);
    return oss.str();
}

}  // namespace chain_json
