#pragma once

#include "fyre/bridge/geometry.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/imgui/diagnostics.hpp"
#include "fyre/imgui/safe_attributes.hpp"
#include "fyre/imgui/style_parser.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace fyre::imgui {

struct PendingScrollTo {
    double x = 0.0;
    double y = 0.0;
    bool animated = false;
};

struct PendingScrollIntoView {
    bridge::ScrollAnchor anchor = bridge::ScrollAnchor::Top;
    bool animated = false;
};

struct FyreNode {
    bridge::NodeId id = bridge::kInvalidNodeId;
    bridge::NodeKind kind = bridge::NodeKind::Element;
    std::string tagName;
    std::string textValue;
    AttributeMap attributes;
    bridge::ControlState controlState;
    uint32_t interactionStates = 0;
    std::optional<std::vector<std::string>> resolvedStyleStatements;
    bridge::NodeId parentId = bridge::kInvalidNodeId;
    std::vector<bridge::NodeId> childIds;

    // Fine-grained style cache & live UI interaction state
    mutable uint64_t cachedStyleVersion = 0;
    mutable uint64_t cachedModifierGeneration = 0;
    mutable bool hasCachedStyle = false;
    mutable ResolvedImGuiStyle cachedStyle;
    uint64_t styleRevision = 1;

    // Scroll & programmatic focus sync
    std::optional<PendingScrollTo> pendingScrollTo;
    std::optional<PendingScrollIntoView> pendingScrollIntoView;

    [[nodiscard]] std::string summary() const {
        if (kind == bridge::NodeKind::Element) {
            return "<" + tagName + "#" + std::to_string(id) + ">";
        }
        return "node#" + std::to_string(id);
    }

    [[nodiscard]] std::optional<std::string_view> attribute(std::string_view name) const noexcept {
        const auto it = attributes.find(std::string(name));
        if (it == attributes.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    void invalidateStyleCache() noexcept {
        hasCachedStyle = false;
        ++styleRevision;
    }
};

// Immutable deep value snapshot of FyreNodeStore for swipe-back / offline preview (SPEC.md §4.1 & §9.1)
struct FyreNodeSnapshot {
    std::optional<bridge::NodeId> rootId;
    std::unordered_map<bridge::NodeId, FyreNode> nodes;
    std::string entryKey;
    std::string url;
    std::string title;

    [[nodiscard]] bool empty() const noexcept { return !rootId.has_value() || nodes.empty(); }
};

class FyreNodeStore {
public:
    FyreNodeStore() = default;

    // Applies an atomic RenderCommit (all 13 RenderOps, sequence wraparound, DAG/dup-ID check).
    // Returns false and sets `outNeedsResync = true` on any protocol error (FYRE-BRIDGE-001).
    bool applyCommit(
        const bridge::RenderCommit& commit,
        FyreDiagnostics* diag,
        bridge::GeometrySnapshot* geometry,
        bool reducedMotion,
        bool& outNeedsResync);

    void clear(bridge::GeometrySnapshot* geometry = nullptr);
    void shrinkIfNeeded();

    [[nodiscard]] std::optional<bridge::NodeId> rootId() const noexcept { return m_rootId; }
    [[nodiscard]] std::optional<bridge::NodeId> focusedNodeId() const noexcept { return m_focusedNodeId; }
    [[nodiscard]] uint64_t focusGeneration() const noexcept { return m_focusGeneration; }
    [[nodiscard]] uint64_t documentGeneration() const noexcept { return m_documentGeneration; }
    [[nodiscard]] uint64_t lastAppliedSequence() const noexcept { return m_lastAppliedSequence; }
    [[nodiscard]] bool hasRenderedBody() const noexcept { return m_rootId.has_value() && !m_nodes.empty(); }
    [[nodiscard]] size_t nodeCount() const noexcept { return m_nodes.size(); }

    [[nodiscard]] const FyreNode* findNode(bridge::NodeId id) const noexcept;
    [[nodiscard]] FyreNode* findNodeMutable(bridge::NodeId id) noexcept;
    [[nodiscard]] const FyreNode* findByAttrId(std::string_view idAttr) const noexcept;
    [[nodiscard]] const std::unordered_map<bridge::NodeId, FyreNode>& nodes() const noexcept { return m_nodes; }

    // Optimistic local focus/attribute updates
    void setLocalFocus(std::optional<bridge::NodeId> id) noexcept { m_focusedNodeId = id; }
    void setLocalAttribute(bridge::NodeId id, std::string name, std::string value);

    // Collect flattened visible text under `nodeId` (iterative DFS)
    [[nodiscard]] std::string collectText(bridge::NodeId nodeId) const;

    // Capture immutable deep snapshot iteratively (safe at 2,000+ depth)
    [[nodiscard]] FyreNodeSnapshot captureSnapshot(
        std::string entryKey = {},
        std::string url = {},
        std::string title = {}) const;

    // Reset sequence expectation (used when resyncing / loading standalone lifecycle templates)
    void resetSequence() noexcept { m_lastAppliedSequence = 0; }

private:
    bool insertSubtreeIterative(
        const bridge::SubtreeNode& root,
        bridge::NodeId parentId,
        std::optional<bridge::NodeId> prevSiblingId,
        bool replaceWholeTree,
        FyreDiagnostics* diag);

    void removeSubtreeIterative(bridge::NodeId nodeId, bridge::GeometrySnapshot* geometry);

    std::optional<bridge::NodeId> m_rootId;
    std::unordered_map<bridge::NodeId, FyreNode> m_nodes;
    std::optional<bridge::NodeId> m_focusedNodeId;
    uint64_t m_focusGeneration = 0;
    uint64_t m_documentGeneration = 1;
    uint64_t m_lastAppliedSequence = 0;
    size_t m_peakNodeCount = 0;
};

} // namespace fyre::imgui
