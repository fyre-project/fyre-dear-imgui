#include "fyre/imgui/store.hpp"

#include <algorithm>
#include <cmath>

namespace fyre::imgui {

CommitApplyResult FyreNodeStore::applyCommitEx(
    const bridge::RenderCommit& commit,
    FyreDiagnostics* diag,
    bridge::GeometrySnapshot* geometry,
    bool reducedMotion) {
    CommitApplyResult result = m_store.applyCommit(commit, geometry, reducedMotion);

    if (!result.diagnosticCode.empty() && diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Error,
            DiagnosticCategory::Bridge,
            result.diagnosticCode,
            result.diagnosticMessage.empty() ? "RenderCommit protocol violation" : result.diagnosticMessage);
    }

    if (result.documentReset) {
        m_pendingScrollTo.clear();
        m_pendingScrollIntoView.clear();
    } else if (!result.removedNodes.empty()) {
        for (bridge::NodeId rid : result.removedNodes) {
            m_pendingScrollTo.erase(rid);
            m_pendingScrollIntoView.erase(rid);
        }
    }

    if (result.applied) {
        for (const auto& req : result.scrollRequests) {
            if (req.isIntoView) {
                m_pendingScrollIntoView.insert_or_assign(
                    req.nodeId,
                    PendingScrollIntoView{req.anchor, req.animated && !reducedMotion});
            } else {
                const double sx = std::isfinite(req.x) ? std::max(0.0, req.x) : 0.0;
                const double sy = std::isfinite(req.y) ? std::max(0.0, req.y) : 0.0;
                m_pendingScrollTo.insert_or_assign(
                    req.nodeId,
                    PendingScrollTo{sx, sy, req.animated && !reducedMotion});
            }
        }
    }

    return result;
}

bool FyreNodeStore::applyCommit(
    const bridge::RenderCommit& commit,
    FyreDiagnostics* diag,
    bridge::GeometrySnapshot* geometry,
    bool reducedMotion,
    bool& outNeedsResync) {
    const CommitApplyResult result = applyCommitEx(commit, diag, geometry, reducedMotion);
    outNeedsResync = result.needsResync;
    return result.status != CommitApplyStatus::Rejected;
}

void FyreNodeStore::clear(bridge::GeometrySnapshot* geometry) {
    m_store.clear(geometry);
    m_pendingScrollTo.clear();
    m_pendingScrollIntoView.clear();
}

void FyreNodeStore::shrinkIfNeeded() {
    m_store.shrinkIfNeeded();
}

std::optional<PendingScrollTo> FyreNodeStore::takePendingScrollTo(bridge::NodeId id) {
    const auto it = m_pendingScrollTo.find(id);
    if (it == m_pendingScrollTo.end()) {
        return std::nullopt;
    }
    PendingScrollTo value = it->second;
    m_pendingScrollTo.erase(it);
    return value;
}

std::optional<PendingScrollIntoView> FyreNodeStore::takePendingScrollIntoView(bridge::NodeId id) {
    const auto it = m_pendingScrollIntoView.find(id);
    if (it == m_pendingScrollIntoView.end()) {
        return std::nullopt;
    }
    PendingScrollIntoView value = it->second;
    m_pendingScrollIntoView.erase(it);
    return value;
}

} // namespace fyre::imgui
