#include "fyre/bridge/bridge.hpp"

#include "crane_mock.h"

namespace fyre::bridge {

namespace {

struct OwnedBytes {
    crane_owned_bytes_t raw{nullptr, 0};

    OwnedBytes() = default;
    ~OwnedBytes() { reset(); }
    OwnedBytes(const OwnedBytes&) = delete;
    OwnedBytes& operator=(const OwnedBytes&) = delete;

    void reset() noexcept {
        if (raw.ptr != nullptr || raw.len != 0) {
            crane_bytes_free(raw);
            raw = {nullptr, 0};
        }
    }

    [[nodiscard]] crane_owned_bytes_t* out() noexcept {
        reset();
        return &raw;
    }

    [[nodiscard]] std::string toString() const {
        if (raw.ptr == nullptr || raw.len == 0) {
            return {};
        }
        return std::string(reinterpret_cast<const char*>(raw.ptr), raw.len);
    }

    [[nodiscard]] std::span<const uint8_t> span() const noexcept {
        return raw.ptr != nullptr ? std::span<const uint8_t>(raw.ptr, raw.len) : std::span<const uint8_t>{};
    }
};

crane_bytes_t toCraneBytes(std::string_view sv) noexcept {
    if (sv.empty()) {
        return {nullptr, 0};
    }
    return {reinterpret_cast<const uint8_t*>(sv.data()), sv.size()};
}

crane_bytes_t toCraneBytes(std::span<const uint8_t> sp) noexcept {
    if (sp.empty()) {
        return {nullptr, 0};
    }
    return {sp.data(), sp.size()};
}

bool statelessProbeTrampoline(void* ctx, crane_bytes_t stmt) {
    if (ctx == nullptr) {
        return false;
    }
    const auto* fn = static_cast<const SupportsProbeFn*>(ctx);
    if (!(*fn)) {
        return false;
    }
    const std::string_view sv = (stmt.ptr != nullptr && stmt.len > 0)
        ? std::string_view(reinterpret_cast<const char*>(stmt.ptr), stmt.len)
        : std::string_view{};
    return (*fn)(sv);
}

} // namespace

std::string craneMockVersion() {
    const char* v = crane_mock_version();
    return v != nullptr ? std::string(v) : std::string{};
}

std::optional<SubtreeNode> parseVmlRaw(
    std::string_view vml,
    NodeId& ioNextNodeId,
    VmlParseError* outError) {
    crane_node_id cursor = ioNextNodeId;
    OwnedBytes wireOut;
    OwnedBytes errOut;
    uint32_t line = 0;
    uint32_t col = 0;

    const crane_mock_status st = crane_vml_parse_ex(
        toCraneBytes(vml),
        &cursor,
        /*extract_envelope=*/false,
        wireOut.out(),
        errOut.out(),
        &line,
        &col);

    if (st != CRANE_MOCK_OK) {
        if (outError != nullptr) {
            outError->status = static_cast<Status>(st);
            outError->message = errOut.toString();
            outError->line = line;
            outError->column = col;
        }
        return std::nullopt;
    }

    WireDecoder dec(wireOut.span());
    SubtreeNode root;
    if (!dec.readSubtreeNode(root)) {
        if (outError != nullptr) {
            outError->status = Status::ParseFailed;
            outError->message = "Failed to decode FYRE_WIRE_V1 SubtreeNode from crane_vml_parse_ex";
        }
        return std::nullopt;
    }
    ioNextNodeId = cursor;
    return root;
}

std::optional<VmlEnvelopeResult> parseVmlEnvelope(
    std::string_view vml,
    NodeId& ioNextNodeId,
    VmlParseError* outError) {
    crane_node_id cursor = ioNextNodeId;
    OwnedBytes wireOut;
    OwnedBytes errOut;
    uint32_t line = 0;
    uint32_t col = 0;

    const crane_mock_status st = crane_vml_parse_ex(
        toCraneBytes(vml),
        &cursor,
        /*extract_envelope=*/true,
        wireOut.out(),
        errOut.out(),
        &line,
        &col);

    if (st != CRANE_MOCK_OK) {
        if (outError != nullptr) {
            outError->status = static_cast<Status>(st);
            outError->message = errOut.toString();
            outError->line = line;
            outError->column = col;
        }
        return std::nullopt;
    }

    WireDecoder dec(wireOut.span());
    VmlEnvelopeResult env;
    if (!dec.readVmlEnvelopeResult(env)) {
        if (outError != nullptr) {
            outError->status = Status::ParseFailed;
            outError->message = "Failed to decode FYRE_WIRE_V1 VmlEnvelopeResult";
        }
        return std::nullopt;
    }
    ioNextNodeId = cursor;
    return env;
}

std::optional<std::string> serializeVml(const SubtreeNode& node) {
    WireEncoder enc;
    if (!enc.writeSubtreeNode(node)) {
        return std::nullopt;
    }
    OwnedBytes out;
    if (crane_vml_serialize(toCraneBytes(enc.span()), out.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    return out.toString();
}

std::optional<std::string> stripVssComments(std::string_view css) {
    OwnedBytes out;
    if (crane_vss_strip_comments(toCraneBytes(css), out.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    return out.toString();
}

std::optional<std::string> resolveVssUrl(
    std::string_view rawUrl,
    std::string_view baseUrl,
    bool allowDataScheme) {
    OwnedBytes out;
    if (crane_vss_resolve_url_ex(toCraneBytes(rawUrl), toCraneBytes(baseUrl), allowDataScheme, out.out())
        != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    return out.toString();
}

std::optional<VssParsedStylesheet> parseVssStylesheet(std::string_view css, std::string_view baseUrl) {
    OwnedBytes wireOut;
    if (crane_vss_parse(toCraneBytes(css), toCraneBytes(baseUrl), wireOut.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    WireDecoder dec(wireOut.span());
    VssParsedStylesheet parsed;
    if (!dec.readVssParsedStylesheet(parsed)) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<VssInlineStyle> parseVssInlineStyle(std::string_view styleText) {
    OwnedBytes wireOut;
    if (crane_vss_parse_inline_style(toCraneBytes(styleText), wireOut.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    WireDecoder dec(wireOut.span());
    VssInlineStyle parsed;
    if (!dec.readVssInlineStyle(parsed)) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<VssResolveResult> resolveVss(
    const VssResolveRequest& request,
    const SupportsProbeFn& probe) {
    WireEncoder enc;
    if (!enc.writeVssResolveRequest(request)) {
        return std::nullopt;
    }
    OwnedBytes wireOut;
    const crane_supports_probe_fn cProbe = probe ? &statelessProbeTrampoline : nullptr;
    void* probeCtx = probe ? const_cast<SupportsProbeFn*>(&probe) : nullptr;
    if (crane_vss_resolve(toCraneBytes(enc.span()), cProbe, probeCtx, wireOut.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    WireDecoder dec(wireOut.span());
    VssResolveResult res;
    if (!dec.readVssResolveResult(res)) {
        return std::nullopt;
    }
    return res;
}

std::optional<AcceptParseResult> parseAcceptHeader(
    std::string_view header,
    std::string_view dialectFilter) {
    OwnedBytes wireOut;
    double q = 1.0;
    if (crane_accept_parse_detailed(
            toCraneBytes(header),
            toCraneBytes(dialectFilter),
            wireOut.out(),
            &q)
        != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    WireDecoder dec(wireOut.span());
    AcceptParseResult res;
    res.quality = q;
    if (!dec.readClientProfile(res.profile)) {
        return std::nullopt;
    }
    return res;
}

std::optional<std::string> formatAcceptHeader(const ClientProfile& profile) {
    WireEncoder enc;
    enc.writeClientProfile(profile);
    OwnedBytes out;
    if (crane_accept_format(toCraneBytes(enc.span()), out.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    return out.toString();
}

std::optional<std::string> wireToJson(WireJsonKind kind, std::span<const uint8_t> wireBytes) {
    OwnedBytes out;
    if (crane_wire_to_json(static_cast<uint32_t>(kind), toCraneBytes(wireBytes), out.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    return out.toString();
}

} // namespace fyre::bridge
