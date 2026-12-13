#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace fyre::imgui {

struct JsonValue {
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

    Storage data{nullptr};

    JsonValue() = default;
    JsonValue(std::nullptr_t) : data(nullptr) {}
    JsonValue(bool b) : data(b) {}
    JsonValue(int v) : data(static_cast<double>(v)) {}
    JsonValue(int64_t v) : data(static_cast<double>(v)) {}
    JsonValue(uint64_t v) : data(static_cast<double>(v)) {}
    JsonValue(double v) : data(v) {}
    JsonValue(std::string s) : data(std::move(s)) {}
    JsonValue(const char* s) : data(std::string(s != nullptr ? s : "")) {}
    JsonValue(Array arr) : data(std::move(arr)) {}
    JsonValue(Object obj) : data(std::move(obj)) {}

    [[nodiscard]] bool isNull() const noexcept { return std::holds_alternative<std::nullptr_t>(data); }
    [[nodiscard]] bool isBool() const noexcept { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool isNumber() const noexcept { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool isString() const noexcept { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool isArray() const noexcept { return std::holds_alternative<Array>(data); }
    [[nodiscard]] bool isObject() const noexcept { return std::holds_alternative<Object>(data); }

    [[nodiscard]] const Object* asObject() const noexcept { return std::get_if<Object>(&data); }
    [[nodiscard]] const Array* asArray() const noexcept { return std::get_if<Array>(&data); }
    [[nodiscard]] const std::string* asString() const noexcept { return std::get_if<std::string>(&data); }
    [[nodiscard]] std::optional<double> asNumber() const noexcept {
        if (const auto* d = std::get_if<double>(&data)) {
            return *d;
        }
        return std::nullopt;
    }
    [[nodiscard]] std::optional<bool> asBool() const noexcept {
        if (const auto* b = std::get_if<bool>(&data)) {
            return *b;
        }
        return std::nullopt;
    }

    [[nodiscard]] const JsonValue* field(std::string_view key) const noexcept {
        const auto* obj = asObject();
        if (obj == nullptr) {
            return nullptr;
        }
        const auto it = obj->find(key);
        return it != obj->end() ? &it->second : nullptr;
    }
};

// Strict UTF-8 JSON parser rejecting NaN/Infinity, control chars, trailing bytes, depth > 64.
[[nodiscard]] std::optional<JsonValue> parseJson(std::string_view input);

// Strict validation helper used for CustomEvent / AttributeMutation detail_json (FYRE-EVT-001).
[[nodiscard]] bool validateStrictJson(std::string_view input);

// Compact deterministic JSON serializer (returns std::nullopt if any number is non-finite).
[[nodiscard]] std::optional<std::string> serializeJson(const JsonValue& value);

[[nodiscard]] std::string escapeJsonString(std::string_view raw);

} // namespace fyre::imgui
