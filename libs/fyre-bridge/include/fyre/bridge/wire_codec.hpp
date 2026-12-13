#pragma once

#include "fyre/bridge/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace fyre::bridge {

// Validates that `root` has zero duplicate NodeIDs (iterative O(N), stack-safe to 2,000+ depth).
[[nodiscard]] bool validateSubtreeUniqueIds(const SubtreeNode& root);

// Validates a shared-pointer graph for DAG/cycles or duplicate NodeIDs in O(N) time without exponential blowup.
[[nodiscard]] bool validateSharedSubtreeDag(const std::shared_ptr<SharedSubtreeNode>& root);

// Converts a validated shared-pointer tree to a value SubtreeNode iteratively; returns std::nullopt on DAG/dup IDs.
[[nodiscard]] std::optional<SubtreeNode> materializeSharedSubtree(const std::shared_ptr<SharedSubtreeNode>& root);

class WireEncoder {
public:
    void writeU8(uint8_t v);
    void writeBool(bool v);
    void writeU16(uint16_t v);
    void writeU32(uint32_t v);
    void writeI32(int32_t v);
    void writeU64(uint64_t v);
    void writeI64(int64_t v);
    void writeF64(double v);
    void writeStr(std::string_view s);
    void writeOptStr(const std::optional<std::string>& s);
    void writeOptU64(const std::optional<uint64_t>& v);
    void writeOptI32(const std::optional<int32_t>& v);
    void writeOptF64(const std::optional<double>& v);
    void writeStrList(const std::vector<std::string>& list);
    void writeOptStrList(const std::optional<std::vector<std::string>>& list);
    void writeKVList(const std::vector<KeyValue>& list);

    void writeControlState(const ControlState& cs);
    // Iterative pre-order encode; returns false if duplicate NodeIDs or > kMaxWireTreeNodes detected.
    [[nodiscard]] bool writeSubtreeNode(const SubtreeNode& root);
    [[nodiscard]] bool writeSharedSubtreeNode(const std::shared_ptr<SharedSubtreeNode>& root);
    [[nodiscard]] bool writeRenderOp(const RenderOp& op);
    [[nodiscard]] bool writeRenderCommit(const RenderCommit& commit);
    [[nodiscard]] bool writeRenderOpList(const std::vector<RenderOp>& ops);

    void writeNavigationEvent(const NavigationEvent& ev);
    void writeNavigationFailure(const NavigationFailure& fail);
    void writeConnectionState(const ConnectionState& state);
    void writeDialogRequest(const DialogRequest& req);
    void writeDialogResponse(const DialogResponse& resp);
    void writeFontFacePayload(const FontFacePayload& ff);
    void writeInputEvent(const InputEvent& ev);
    void writeClientProfile(const ClientProfile& prof);
    void writeDialectCapabilities(const DialectCapabilities& caps);
    void writeUserPreferences(const UserPreferences& prefs);
    void writeCssEnv(const CssEnv& env);
    void writeReachabilityState(const ReachabilityState& state);
    void writeElementDefinitionSpec(const ElementDefinitionSpec& spec);
    void writeDialectManifest(const DialectManifest& manifest);
    void writeDevToolsOptions(const DevToolsOptions& opts);
    void writeDevToolsInfo(const DevToolsInfo& info);
    [[nodiscard]] bool writeVssResolveRequest(const VssResolveRequest& req);

    [[nodiscard]] const std::vector<uint8_t>& bytes() const noexcept { return m_buf; }
    [[nodiscard]] std::span<const uint8_t> span() const noexcept { return m_buf; }
    void clear() noexcept { m_buf.clear(); }

private:
    std::vector<uint8_t> m_buf;
};

class WireDecoder {
public:
    explicit WireDecoder(std::span<const uint8_t> data) noexcept : m_data(data) {}
    WireDecoder(const uint8_t* ptr, size_t len) noexcept
        : m_data(ptr != nullptr ? std::span<const uint8_t>(ptr, len) : std::span<const uint8_t>{}) {}

    [[nodiscard]] size_t position() const noexcept { return m_pos; }
    [[nodiscard]] size_t remaining() const noexcept { return m_data.size() - m_pos; }

    [[nodiscard]] bool readU8(uint8_t& out);
    [[nodiscard]] bool readBool(bool& out);
    [[nodiscard]] bool readU16(uint16_t& out);
    [[nodiscard]] bool readU32(uint32_t& out);
    [[nodiscard]] bool readI32(int32_t& out);
    [[nodiscard]] bool readU64(uint64_t& out);
    [[nodiscard]] bool readI64(int64_t& out);
    [[nodiscard]] bool readF64(double& out);
    [[nodiscard]] bool readStr(std::string& out);
    [[nodiscard]] bool readOptStr(std::optional<std::string>& out);
    [[nodiscard]] bool readOptU64(std::optional<uint64_t>& out);
    [[nodiscard]] bool readOptI32(std::optional<int32_t>& out);
    [[nodiscard]] bool readOptF64(std::optional<double>& out);
    [[nodiscard]] bool readStrList(std::vector<std::string>& out);
    [[nodiscard]] bool readOptStrList(std::optional<std::vector<std::string>>& out);
    [[nodiscard]] bool readKVList(std::vector<KeyValue>& out);

    [[nodiscard]] bool readControlState(ControlState& out);
    // Iterative pre-order decode + duplicate-ID check (safe at 2,000+ depth!).
    [[nodiscard]] bool readSubtreeNode(SubtreeNode& out, bool enforceUniqueIds = true);
    [[nodiscard]] bool readRenderOp(RenderOp& out);
    [[nodiscard]] bool readRenderCommit(RenderCommit& out);
    [[nodiscard]] bool readNavigationEvent(NavigationEvent& out);
    [[nodiscard]] bool readNavigationFailure(NavigationFailure& out);
    [[nodiscard]] bool readConnectionState(ConnectionState& out);
    [[nodiscard]] bool readDialogRequest(DialogRequest& out);
    [[nodiscard]] bool readDialogResponse(DialogResponse& out);
    [[nodiscard]] bool readConsoleMessage(ConsoleMessage& out);
    [[nodiscard]] bool readFontFacePayload(FontFacePayload& out);
    [[nodiscard]] bool readInputEvent(InputEvent& out);
    [[nodiscard]] bool readClientProfile(ClientProfile& out);
    [[nodiscard]] bool readUserPreferences(UserPreferences& out);
    [[nodiscard]] bool readReachabilityState(ReachabilityState& out);
    [[nodiscard]] bool readElementDefinitionSpec(ElementDefinitionSpec& out);
    [[nodiscard]] bool readDialectManifest(DialectManifest& out);
    [[nodiscard]] bool readDevToolsOptions(DevToolsOptions& out);
    [[nodiscard]] bool readDevToolsInfo(DevToolsInfo& out);

    [[nodiscard]] bool readVmlEnvelopeResult(VmlEnvelopeResult& out);
    [[nodiscard]] bool readVssParsedStylesheet(VssParsedStylesheet& out);
    [[nodiscard]] bool readVssInlineStyle(VssInlineStyle& out);
    [[nodiscard]] bool readVssResolveResult(VssResolveResult& out);
    [[nodiscard]] bool readHostQuerySummary(HostQuerySummary& out);
    [[nodiscard]] bool readTabHistory(TabHistory& out);

private:
    std::span<const uint8_t> m_data;
    size_t m_pos = 0;
};

} // namespace fyre::bridge
