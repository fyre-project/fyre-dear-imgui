#pragma once

#include "fyre/bridge/geometry.hpp"
#include "fyre/bridge/node_store.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/imgui/diagnostics.hpp"
#include "fyre/imgui/safe_attributes.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fyre::imgui {

using FyreNode = bridge::FyreNode;
using FyreNodeSnapshot = bridge::FyreNodeSnapshot;
using CommitApplyResult = bridge::CommitApplyResult;
using CommitApplyStatus = bridge::CommitApplyStatus;

struct PendingScrollTo {
    double x = 0.0;
    double y = 0.0;
    bool animated = false;
};

struct PendingScrollIntoView {
    bridge::ScrollAnchor anchor = bridge::ScrollAnchor::Top;
    bool animated = false;
};

// Layer-2 document store backed by shared hardened fyre::bridge::NodeStore (SPEC.md §4.1 & §4.4).
// Strictly unidirectional: exposes ZERO local DOM attribute mutation methods.
class FyreNodeStore {
public:
    FyreNodeStore() = default;

    // Applies an atomic RenderCommit and returns the full CommitApplyResult (including removedNodes & documentReset).
    [[nodiscard]] CommitApplyResult applyCommitEx(
        const bridge::RenderCommit& commit,
        FyreDiagnostics* diag = nullptr,
        bridge::GeometrySnapshot* geometry = nullptr,
        bool reducedMotion = false);

    // Backwards-compatible wrapper returning true if applied or idempotently ignored duplicate,
    // false with outNeedsResync = true on protocol error (FYRE-BRIDGE-001).
    bool applyCommit(
        const bridge::RenderCommit& commit,
        FyreDiagnostics* diag,
        bridge::GeometrySnapshot* geometry,
        bool reducedMotion,
        bool& outNeedsResync);

    void clear(bridge::GeometrySnapshot* geometry = nullptr);
    void shrinkIfNeeded();

    [[nodiscard]] std::optional<bridge::NodeId> rootId() const noexcept { return m_store.rootId(); }
    [[nodiscard]] std::optional<bridge::NodeId> focusedNodeId() const noexcept { return m_store.focusedNodeId(); }
    [[nodiscard]] uint64_t focusGeneration() const noexcept { return m_store.focusGeneration(); }
    [[nodiscard]] uint64_t documentGeneration() const noexcept { return m_store.documentGeneration(); }
    [[nodiscard]] uint64_t lastAppliedSequence() const noexcept { return m_store.lastAppliedSequence(); }
    [[nodiscard]] bool hasRenderedBody() const noexcept { return m_store.hasRenderedBody(); }
    [[nodiscard]] size_t nodeCount() const noexcept { return m_store.nodeCount(); }

    [[nodiscard]] const FyreNode* findNode(bridge::NodeId id) const noexcept { return m_store.findNode(id); }
    [[nodiscard]] const FyreNode* findByAttrId(std::string_view idAttr) const noexcept {
        return m_store.findByAttrId(idAttr);
    }
    [[nodiscard]] const std::unordered_map<bridge::NodeId, FyreNode>& nodes() const noexcept {
        return m_store.nodes();
    }

    // Unidirectional local draft ControlState tracking (SPEC.md §4.4 #5):
    // Increments monotonic per-node edit_revision without touching DOM attributes.
    [[nodiscard]] uint64_t recordLocalControlEdit(bridge::NodeId id, bridge::ControlState draftState) {
        return m_store.recordLocalControlEdit(id, std::move(draftState));
    }
    void setImeComposing(bridge::NodeId id, bool composing) noexcept {
        m_store.setImeComposing(id, composing);
    }

    // Local focus tracking (no DOM attribute mutation).
    void setLocalFocus(std::optional<bridge::NodeId> id) noexcept { m_store.setLocalFocus(id); }

    // Pending ScrollTo / ScrollIntoView consumption (automatically pruned on node removal/reset).
    [[nodiscard]] std::optional<PendingScrollTo> takePendingScrollTo(bridge::NodeId id);
    [[nodiscard]] std::optional<PendingScrollIntoView> takePendingScrollIntoView(bridge::NodeId id);
    [[nodiscard]] bool hasPendingScrollTo(bridge::NodeId id) const noexcept {
        return m_pendingScrollTo.contains(id);
    }
    [[nodiscard]] bool hasPendingScrollIntoView(bridge::NodeId id) const noexcept {
        return m_pendingScrollIntoView.contains(id);
    }
    [[nodiscard]] size_t pendingScrollCount() const noexcept {
        return m_pendingScrollTo.size() + m_pendingScrollIntoView.size();
    }

    // Collect flattened visible text under `nodeId` (iterative DFS, safe at 2,000+ depth).
    [[nodiscard]] std::string collectText(bridge::NodeId nodeId) const {
        return m_store.collectText(nodeId);
    }

    // Capture immutable deep snapshot iteratively (safe at 2,000+ depth).
    [[nodiscard]] FyreNodeSnapshot captureSnapshot(
        std::string entryKey = {},
        std::string url = {},
        std::string title = {}) const {
        return m_store.captureSnapshot(std::move(entryKey), std::move(url), std::move(title));
    }

    // Reset sequence expectation (used when resyncing / loading standalone lifecycle templates).
    void resetSequence() noexcept { m_store.resetSequence(); }

    [[nodiscard]] bridge::NodeStore& rawStore() noexcept { return m_store; }
    [[nodiscard]] const bridge::NodeStore& rawStore() const noexcept { return m_store; }

private:
    bridge::NodeStore m_store;
    std::unordered_map<bridge::NodeId, PendingScrollTo> m_pendingScrollTo;
    std::unordered_map<bridge::NodeId, PendingScrollIntoView> m_pendingScrollIntoView;
};

} // namespace fyre::imgui
