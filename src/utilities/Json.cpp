#include "utilities/Json.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <sstream>

namespace titans::util {

namespace {

void appendEscapedString(std::string& out, const std::string& str) {
    out.push_back('"');
    for (unsigned char c : str) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        throw JsonParseError("Invalid Unicode code point");
    }
}

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input) {}

    Json parseDocument() {
        skipWhitespace();
        Json root = parseValue(0);
        skipWhitespace();
        if (pos_ != input_.size()) {
            throw JsonParseError("Unexpected trailing characters after JSON document", pos_);
        }
        return root;
    }

private:
    static constexpr int kMaxDepth = 128;

    std::string_view input_;
    std::size_t pos_ = 0;

    void skipWhitespace() noexcept {
        while (pos_ < input_.size()) {
            char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    char peek() const {
        if (pos_ >= input_.size()) {
            throw JsonParseError("Unexpected end of JSON input", pos_);
        }
        return input_[pos_];
    }

    char get() {
        char c = peek();
        ++pos_;
        return c;
    }

    Json parseValue(int depth) {
        if (depth > kMaxDepth) {
            throw JsonParseError("JSON maximum nesting depth exceeded", pos_);
        }
        skipWhitespace();
        char c = peek();
        if (c == '{') return parseObject(depth + 1);
        if (c == '[') return parseArray(depth + 1);
        if (c == '"') return Json(parseString());
        if (c == 't') return parseLiteral("true", Json(true));
        if (c == 'f') return parseLiteral("false", Json(false));
        if (c == 'n') return parseLiteral("null", Json(nullptr));
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        throw JsonParseError(std::string("Unexpected character '") + c + "'", pos_);
    }

    Json parseLiteral(std::string_view lit, Json result) {
        if (input_.substr(pos_, lit.size()) != lit) {
            throw JsonParseError("Invalid JSON literal", pos_);
        }
        pos_ += lit.size();
        return result;
    }

    Json parseObject(int depth) {
        get();
        Json::Object obj;
        skipWhitespace();
        if (peek() == '}') {
            get();
            return Json(std::move(obj));
        }
        while (true) {
            skipWhitespace();
            if (peek() != '"') {
                throw JsonParseError("Expected string key in JSON object", pos_);
            }
            std::string key = parseString();
            skipWhitespace();
            if (get() != ':') {
                throw JsonParseError("Expected ':' after object key", pos_);
            }
            Json val = parseValue(depth);
            obj.insert_or_assign(std::move(key), std::move(val));
            skipWhitespace();
            char next = get();
            if (next == '}') break;
            if (next != ',') {
                throw JsonParseError("Expected ',' or '}' in JSON object", pos_);
            }
        }
        return Json(std::move(obj));
    }

    Json parseArray(int depth) {
        get();
        Json::Array arr;
        skipWhitespace();
        if (peek() == ']') {
            get();
            return Json(std::move(arr));
        }
        while (true) {
            arr.push_back(parseValue(depth));
            skipWhitespace();
            char next = get();
            if (next == ']') break;
            if (next != ',') {
                throw JsonParseError("Expected ',' or ']' in JSON array", pos_);
            }
        }
        return Json(std::move(arr));
    }

    std::uint16_t parseHex4() {
        if (pos_ + 4 > input_.size()) {
            throw JsonParseError("Incomplete \\uXXXX escape sequence", pos_);
        }
        std::uint16_t val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = input_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<std::uint16_t>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<std::uint16_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') val |= static_cast<std::uint16_t>(10 + (c - 'A'));
            else throw JsonParseError("Invalid hex digit in \\uXXXX escape", pos_ - 1);
        }
        return val;
    }

    std::string parseString() {
        if (get() != '"') {
            throw JsonParseError("Expected '\"' at start of string", pos_);
        }
        std::string out;
        while (pos_ < input_.size()) {
            unsigned char c = static_cast<unsigned char>(input_[pos_++]);
            if (c == '"') return out;
            if (c < 0x20) {
                throw JsonParseError("Unescaped control character in string", pos_ - 1);
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            char esc = get();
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
                    std::uint16_t high = parseHex4();
                    if (high >= 0xD800 && high <= 0xDBFF) {
                        if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') {
                            throw JsonParseError("Missing low surrogate in Unicode escape", pos_);
                        }
                        pos_ += 2;
                        std::uint16_t low = parseHex4();
                        if (low < 0xDC00 || low > 0xDFFF) {
                            throw JsonParseError("Invalid low surrogate in Unicode escape", pos_);
                        }
                        std::uint32_t cp = 0x10000 + ((static_cast<std::uint32_t>(high - 0xD800) << 10) |
                                                      static_cast<std::uint32_t>(low - 0xDC00));
                        appendUtf8(out, cp);
                    } else if (high >= 0xDC00 && high <= 0xDFFF) {
                        throw JsonParseError("Unexpected unpaired low surrogate", pos_);
                    } else {
                        appendUtf8(out, high);
                    }
                    break;
                }
                default:
                    throw JsonParseError("Invalid escape sequence in string", pos_ - 1);
            }
        }
        throw JsonParseError("Unterminated JSON string", pos_);
    }

    Json parseNumber() {
        const std::size_t start = pos_;
        bool isFloat = false;
        if (input_[pos_] == '-') ++pos_;
        if (pos_ >= input_.size()) throw JsonParseError("Incomplete number", pos_);
        if (input_[pos_] == '0') {
            ++pos_;
            if (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                throw JsonParseError("Leading zero in number", pos_);
            }
        } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
        } else {
            throw JsonParseError("Invalid number", pos_);
        }
        if (pos_ < input_.size() && input_[pos_] == '.') {
            isFloat = true;
            ++pos_;
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                throw JsonParseError("Invalid fraction", pos_);
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            isFloat = true;
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) ++pos_;
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                throw JsonParseError("Invalid exponent", pos_);
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
        }
        std::string_view token = input_.substr(start, pos_ - start);
        if (isFloat) {
            double value = 0.0;
            auto result = std::from_chars(token.data(), token.data() + token.size(), value, std::chars_format::general);
            if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) {
                throw JsonParseError("Invalid floating-point number", start);
            }
            return Json(value);
        }
        std::int64_t value = 0;
        auto result = std::from_chars(token.data(), token.data() + token.size(), value);
        if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) {
            throw JsonParseError("Integer out of range", start);
        }
        return Json(value);
    }
};

} // namespace

Json::Type Json::type() const noexcept {
    return std::visit([](const auto& value) -> Type {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, std::nullptr_t>) return Type::Null;
        if constexpr (std::is_same_v<T, bool>) return Type::Bool;
        if constexpr (std::is_same_v<T, std::int64_t>) return Type::Int;
        if constexpr (std::is_same_v<T, double>) return Type::Double;
        if constexpr (std::is_same_v<T, std::string>) return Type::String;
        if constexpr (std::is_same_v<T, Array>) return Type::Array;
        if constexpr (std::is_same_v<T, Object>) return Type::Object;
    }, value_);
}

bool Json::asBool() const {
    if (!isBool()) throw std::runtime_error("Json value is not a boolean");
    return std::get<bool>(value_);
}

std::int64_t Json::asInt() const {
    if (isInt()) return std::get<std::int64_t>(value_);
    if (type() == Type::Double) return static_cast<std::int64_t>(std::get<double>(value_));
    throw std::runtime_error("Json value is not an integer");
}

double Json::asDouble() const {
    if (type() == Type::Double) return std::get<double>(value_);
    if (isInt()) return static_cast<double>(std::get<std::int64_t>(value_));
    throw std::runtime_error("Json value is not a number");
}

const std::string& Json::asString() const {
    if (!isString()) throw std::runtime_error("Json value is not a string");
    return std::get<std::string>(value_);
}

const Json::Array& Json::asArray() const {
    if (!isArray()) throw std::runtime_error("Json value is not an array");
    return std::get<Array>(value_);
}

Json::Array& Json::asArray() {
    if (!isArray()) throw std::runtime_error("Json value is not an array");
    return std::get<Array>(value_);
}

const Json::Object& Json::asObject() const {
    if (!isObject()) throw std::runtime_error("Json value is not an object");
    return std::get<Object>(value_);
}

Json::Object& Json::asObject() {
    if (!isObject()) throw std::runtime_error("Json value is not an object");
    return std::get<Object>(value_);
}

bool Json::contains(const std::string& key) const noexcept {
    if (!isObject()) return false;
    return std::get<Object>(value_).contains(key);
}

const Json* Json::find(const std::string& key) const noexcept {
    if (!isObject()) return nullptr;
    const auto& obj = std::get<Object>(value_);
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}

Json& Json::operator[](const std::string& key) {
    if (!isObject()) value_ = Object{};
    return std::get<Object>(value_)[key];
}

const Json& Json::at(const std::string& key) const {
    if (!isObject()) throw std::out_of_range("Json value is not an object");
    const auto& obj = std::get<Object>(value_);
    auto it = obj.find(key);
    if (it == obj.end()) throw std::out_of_range("Json object key not found");
    return it->second;
}

void Json::pushBack(Json value) {
    if (!isArray()) value_ = Array{};
    std::get<Array>(value_).push_back(std::move(value));
}

void Json::dumpImpl(std::string& out, int indent, int currentDepth) const {
    auto appendIndent = [&](int depth) {
        for (int i = 0; i < depth * indent; ++i) out.push_back(' ');
    };
    switch (type()) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += std::get<bool>(value_) ? "true" : "false"; break;
        case Type::Int: out += std::to_string(std::get<std::int64_t>(value_)); break;
        case Type::Double: {
            const double d = std::get<double>(value_);
            if (!std::isfinite(d)) throw std::runtime_error("Cannot serialize non-finite number");
            std::ostringstream ss;
            ss << std::setprecision(std::numeric_limits<double>::max_digits10) << d;
            out += ss.str();
            break;
        }
        case Type::String: appendEscapedString(out, std::get<std::string>(value_)); break;
        case Type::Array: {
            const auto& arr = std::get<Array>(value_);
            if (arr.empty()) { out += "[]"; break; }
            out.push_back('[');
            if (indent >= 0) out.push_back('\n');
            for (std::size_t i = 0; i < arr.size(); ++i) {
                if (indent >= 0) appendIndent(currentDepth + 1);
                arr[i].dumpImpl(out, indent, currentDepth + 1);
                if (i + 1 < arr.size()) out.push_back(',');
                if (indent >= 0) out.push_back('\n');
            }
            if (indent >= 0) appendIndent(currentDepth);
            out.push_back(']');
            break;
        }
        case Type::Object: {
            const auto& obj = std::get<Object>(value_);
            if (obj.empty()) { out += "{}"; break; }
            out.push_back('{');
            if (indent >= 0) out.push_back('\n');
            std::size_t idx = 0;
            for (const auto& [k, v] : obj) {
                if (indent >= 0) appendIndent(currentDepth + 1);
                appendEscapedString(out, k);
                out += indent >= 0 ? ": " : ":";
                v.dumpImpl(out, indent, currentDepth + 1);
                if (++idx < obj.size()) out.push_back(',');
                if (indent >= 0) out.push_back('\n');
            }
            if (indent >= 0) appendIndent(currentDepth);
            out.push_back('}');
            break;
        }
    }
}

std::string Json::dump(int indent) const {
    std::string out;
    dumpImpl(out, indent, 0);
    return out;
}

Json Json::parse(std::string_view input) {
    return Parser(input).parseDocument();
}

std::optional<Json> Json::tryParse(std::string_view input, std::string* errorOut) {
    try {
        return parse(input);
    } catch (const JsonParseError& ex) {
        if (errorOut) *errorOut = ex.what();
        return std::nullopt;
    }
}

} // namespace titans::util
