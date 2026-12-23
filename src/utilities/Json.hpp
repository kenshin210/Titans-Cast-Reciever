#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace titans::util {

class JsonParseError : public std::runtime_error {
public:
    explicit JsonParseError(const std::string& message, std::size_t offset = 0)
        : std::runtime_error(message), offset_(offset) {}

    [[nodiscard]] std::size_t offset() const noexcept { return offset_; }

private:
    std::size_t offset_;
};

class Json {
public:
    using Object = std::map<std::string, Json>;
    using Array = std::vector<Json>;

    enum class Type {
        Null,
        Bool,
        Int,
        Double,
        String,
        Array,
        Object
    };

    Json() noexcept : value_(std::nullptr_t{}) {}
    Json(std::nullptr_t) noexcept : value_(std::nullptr_t{}) {}
    Json(bool b) noexcept : value_(b) {}
    Json(int i) noexcept : value_(static_cast<std::int64_t>(i)) {}
    Json(std::int64_t i) noexcept : value_(i) {}
    Json(std::uint64_t i) noexcept : value_(static_cast<std::int64_t>(i)) {}
    Json(double d) noexcept : value_(d) {}
    Json(const char* s) : value_(std::string(s ? s : "")) {}
    Json(std::string s) : value_(std::move(s)) {}
    Json(std::string_view sv) : value_(std::string(sv)) {}
    Json(Array arr) : value_(std::move(arr)) {}
    Json(Object obj) : value_(std::move(obj)) {}

    [[nodiscard]] static Json object() { return Json(Object{}); }
    [[nodiscard]] static Json array() { return Json(Array{}); }

    [[nodiscard]] Type type() const noexcept;
    [[nodiscard]] bool isNull() const noexcept { return type() == Type::Null; }
    [[nodiscard]] bool isBool() const noexcept { return type() == Type::Bool; }
    [[nodiscard]] bool isInt() const noexcept { return type() == Type::Int; }
    [[nodiscard]] bool isNumber() const noexcept { return type() == Type::Int || type() == Type::Double; }
    [[nodiscard]] bool isString() const noexcept { return type() == Type::String; }
    [[nodiscard]] bool isArray() const noexcept { return type() == Type::Array; }
    [[nodiscard]] bool isObject() const noexcept { return type() == Type::Object; }

    [[nodiscard]] bool asBool() const;
    [[nodiscard]] std::int64_t asInt() const;
    [[nodiscard]] double asDouble() const;
    [[nodiscard]] const std::string& asString() const;
    [[nodiscard]] const Array& asArray() const;
    [[nodiscard]] Array& asArray();
    [[nodiscard]] const Object& asObject() const;
    [[nodiscard]] Object& asObject();

    [[nodiscard]] bool contains(const std::string& key) const noexcept;
    [[nodiscard]] const Json* find(const std::string& key) const noexcept;
    Json& operator[](const std::string& key);
    const Json& at(const std::string& key) const;
    void pushBack(Json value);

    [[nodiscard]] bool operator==(const Json& other) const noexcept = default;

    [[nodiscard]] std::string dump(int indent = -1) const;
    [[nodiscard]] static Json parse(std::string_view input);
    [[nodiscard]] static std::optional<Json> tryParse(std::string_view input, std::string* errorOut = nullptr);

private:
    using Variant = std::variant<
        std::nullptr_t,
        bool,
        std::int64_t,
        double,
        std::string,
        Array,
        Object>;

    Variant value_;

    void dumpImpl(std::string& out, int indent, int currentDepth) const;
};

} // namespace titans::util
