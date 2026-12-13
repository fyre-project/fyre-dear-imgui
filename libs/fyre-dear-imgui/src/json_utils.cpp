#include "fyre/imgui/json_utils.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>

namespace fyre::imgui {

namespace {

bool isValidUtf8(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c <= 0x7Fu) {
            ++i;
        } else if ((c & 0xE0u) == 0xC0u) {
            if (i + 1 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0u) != 0x80u || c < 0xC2u) {
                return false;
            }
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            if (i + 2 >= s.size()) {
                return false;
            }
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u) {
                return false;
            }
            if ((c == 0xE0u && c1 < 0xA0u) || (c == 0xEDu && c1 >= 0xA0u)) {
                return false;
            }
            i += 3;
        } else if ((c & 0xF8u) == 0xF0u) {
            if (i + 3 >= s.size() || c > 0xF4u) {
                return false;
            }
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            const unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u || (c3 & 0xC0u) != 0x80u) {
                return false;
            }
            if ((c == 0xF0u && c1 < 0x90u) || (c == 0xF4u && c1 > 0x8Fu)) {
                return false;
            }
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

void appendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

class Parser {
public:
    static constexpr int kMaxDepth = 64;

    explicit Parser(std::string_view input) : m_in(input) {}

    std::optional<JsonValue> parseRoot() {
        skipWs();
        auto val = parseValue(0);
        if (!val.has_value()) {
            return std::nullopt;
        }
        skipWs();
        if (m_pos != m_in.size()) {
            return std::nullopt;
        }
        return val;
    }

private:
    void skipWs() {
        while (m_pos < m_in.size()) {
            const char c = m_in[m_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    bool parseHex4(uint32_t& out) {
        if (m_pos + 4 > m_in.size()) {
            return false;
        }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = m_in[m_pos++];
            v <<= 4u;
            if (c >= '0' && c <= '9') {
                v |= static_cast<uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                v |= static_cast<uint32_t>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                v |= static_cast<uint32_t>(c - 'A' + 10);
            } else {
                return false;
            }
        }
        out = v;
        return true;
    }

    std::optional<std::string> parseString() {
        if (m_pos >= m_in.size() || m_in[m_pos] != '"') {
            return std::nullopt;
        }
        ++m_pos;
        std::string out;
        while (m_pos < m_in.size()) {
            const unsigned char ch = static_cast<unsigned char>(m_in[m_pos++]);
            if (ch == '"') {
                return out;
            }
            if (ch < 0x20u) {
                return std::nullopt;
            }
            if (ch == '\\') {
                if (m_pos >= m_in.size()) {
                    return std::nullopt;
                }
                const char esc = m_in[m_pos++];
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
                    uint32_t cp = 0;
                    if (!parseHex4(cp)) {
                        return std::nullopt;
                    }
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (m_pos + 2 > m_in.size() || m_in[m_pos] != '\\' || m_in[m_pos + 1] != 'u') {
                            return std::nullopt;
                        }
                        m_pos += 2;
                        uint32_t low = 0;
                        if (!parseHex4(low) || low < 0xDC00u || low > 0xDFFFu) {
                            return std::nullopt;
                        }
                        cp = 0x10000u + (((cp - 0xD800u) << 10u) | (low - 0xDC00u));
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        return std::nullopt;
                    }
                    appendUtf8Codepoint(out, cp);
                    break;
                }
                default:
                    return std::nullopt;
                }
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
        return std::nullopt;
    }

    std::optional<JsonValue> parseNumber() {
        const size_t start = m_pos;
        if (m_pos < m_in.size() && m_in[m_pos] == '-') {
            ++m_pos;
        }
        if (m_pos >= m_in.size()) {
            return std::nullopt;
        }
        if (m_in[m_pos] == '0') {
            ++m_pos;
        } else if (m_in[m_pos] >= '1' && m_in[m_pos] <= '9') {
            while (m_pos < m_in.size() && m_in[m_pos] >= '0' && m_in[m_pos] <= '9') {
                ++m_pos;
            }
        } else {
            return std::nullopt;
        }
        if (m_pos < m_in.size() && m_in[m_pos] == '.') {
            ++m_pos;
            if (m_pos >= m_in.size() || m_in[m_pos] < '0' || m_in[m_pos] > '9') {
                return std::nullopt;
            }
            while (m_pos < m_in.size() && m_in[m_pos] >= '0' && m_in[m_pos] <= '9') {
                ++m_pos;
            }
        }
        if (m_pos < m_in.size() && (m_in[m_pos] == 'e' || m_in[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_in.size() && (m_in[m_pos] == '+' || m_in[m_pos] == '-')) {
                ++m_pos;
            }
            if (m_pos >= m_in.size() || m_in[m_pos] < '0' || m_in[m_pos] > '9') {
                return std::nullopt;
            }
            while (m_pos < m_in.size() && m_in[m_pos] >= '0' && m_in[m_pos] <= '9') {
                ++m_pos;
            }
        }

        const std::string token(m_in.substr(start, m_pos - start));
        char* endPtr = nullptr;
        const double val = std::strtod(token.c_str(), &endPtr);
        if (endPtr != token.c_str() + token.size() || !std::isfinite(val)) {
            return std::nullopt;
        }
        return JsonValue{val};
    }

    std::optional<JsonValue> parseValue(int depth) {
        if (depth > kMaxDepth) {
            return std::nullopt;
        }
        skipWs();
        if (m_pos >= m_in.size()) {
            return std::nullopt;
        }
        const char c = m_in[m_pos];
        if (c == '"') {
            auto s = parseString();
            if (!s.has_value()) {
                return std::nullopt;
            }
            return JsonValue{std::move(*s)};
        }
        if (c == '{') {
            ++m_pos;
            skipWs();
            JsonValue::Object obj;
            if (m_pos < m_in.size() && m_in[m_pos] == '}') {
                ++m_pos;
                return JsonValue{std::move(obj)};
            }
            while (true) {
                skipWs();
                auto key = parseString();
                if (!key.has_value()) {
                    return std::nullopt;
                }
                skipWs();
                if (m_pos >= m_in.size() || m_in[m_pos] != ':') {
                    return std::nullopt;
                }
                ++m_pos;
                auto val = parseValue(depth + 1);
                if (!val.has_value()) {
                    return std::nullopt;
                }
                obj.insert_or_assign(std::move(*key), std::move(*val));
                skipWs();
                if (m_pos >= m_in.size()) {
                    return std::nullopt;
                }
                if (m_in[m_pos] == '}') {
                    ++m_pos;
                    return JsonValue{std::move(obj)};
                }
                if (m_in[m_pos] != ',') {
                    return std::nullopt;
                }
                ++m_pos;
            }
        }
        if (c == '[') {
            ++m_pos;
            skipWs();
            JsonValue::Array arr;
            if (m_pos < m_in.size() && m_in[m_pos] == ']') {
                ++m_pos;
                return JsonValue{std::move(arr)};
            }
            while (true) {
                auto val = parseValue(depth + 1);
                if (!val.has_value()) {
                    return std::nullopt;
                }
                arr.push_back(std::move(*val));
                skipWs();
                if (m_pos >= m_in.size()) {
                    return std::nullopt;
                }
                if (m_in[m_pos] == ']') {
                    ++m_pos;
                    return JsonValue{std::move(arr)};
                }
                if (m_in[m_pos] != ',') {
                    return std::nullopt;
                }
                ++m_pos;
            }
        }
        if (m_in.substr(m_pos, 4) == "true") {
            m_pos += 4;
            return JsonValue{true};
        }
        if (m_in.substr(m_pos, 5) == "false") {
            m_pos += 5;
            return JsonValue{false};
        }
        if (m_in.substr(m_pos, 4) == "null") {
            m_pos += 4;
            return JsonValue{nullptr};
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber();
        }
        return std::nullopt;
    }

    std::string_view m_in;
    size_t m_pos = 0;
};

bool serializeInto(const JsonValue& val, std::string& out, int depth) {
    if (depth > 64) {
        return false;
    }
    if (val.isNull()) {
        out.append("null");
        return true;
    }
    if (const auto* b = std::get_if<bool>(&val.data)) {
        out.append(*b ? "true" : "false");
        return true;
    }
    if (const auto* d = std::get_if<double>(&val.data)) {
        if (!std::isfinite(*d)) {
            return false;
        }
        const double rounded = std::trunc(*d);
        if (rounded == *d && std::abs(*d) < 9007199254740992.0) {
            out.append(std::to_string(static_cast<int64_t>(rounded)));
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.15g", *d);
            out.append(buf);
        }
        return true;
    }
    if (const auto* s = std::get_if<std::string>(&val.data)) {
        out.append(escapeJsonString(*s));
        return true;
    }
    if (const auto* arr = std::get_if<JsonValue::Array>(&val.data)) {
        out.push_back('[');
        for (size_t i = 0; i < arr->size(); ++i) {
            if (i > 0) {
                out.push_back(',');
            }
            if (!serializeInto((*arr)[i], out, depth + 1)) {
                return false;
            }
        }
        out.push_back(']');
        return true;
    }
    if (const auto* obj = std::get_if<JsonValue::Object>(&val.data)) {
        out.push_back('{');
        bool first = true;
        for (const auto& [k, v] : *obj) {
            if (!first) {
                out.push_back(',');
            }
            first = false;
            out.append(escapeJsonString(k));
            out.push_back(':');
            if (!serializeInto(v, out, depth + 1)) {
                return false;
            }
        }
        out.push_back('}');
        return true;
    }
    return false;
}

} // namespace

std::string escapeJsonString(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 2);
    out.push_back('"');
    for (unsigned char c : raw) {
        switch (c) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (c < 0x20u) {
                char hex[7];
                std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(c));
                out.append(hex);
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::optional<JsonValue> parseJson(std::string_view input) {
    if (!isValidUtf8(input)) {
        return std::nullopt;
    }
    Parser parser(input);
    return parser.parseRoot();
}

bool validateStrictJson(std::string_view input) {
    return parseJson(input).has_value();
}

std::optional<std::string> serializeJson(const JsonValue& value) {
    std::string out;
    if (!serializeInto(value, out, 0)) {
        return std::nullopt;
    }
    return out;
}

} // namespace fyre::imgui
