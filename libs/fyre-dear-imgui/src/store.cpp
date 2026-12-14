#include "fyre/imgui/store.hpp"

#include "fyre/bridge/wire_codec.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace fyre::imgui {

bool FyreNodeStore::insertSubtreeIterative(
    const bridge::SubtreeNode& root,
    bridge::NodeId parentId,
    std::optional<bridge::NodeId> prevSiblingId,
    bool replaceWholeTree,
    FyreDiagnostics* diag) {
    // 1. Validate unique IDs iteratively across incoming subtree AND against existing store
    std::unordered_set<bridge::NodeId> incomingIds;
    std::vector<const bridge::SubtreeNode*> checkStack;
    checkStack.push_back(&root);

    while (!checkStack.empty()) {
        const bridge::SubtreeNode* cur = checkStack.back();
        checkStack.pop_back();
        if (cur->id == bridge::kInvalidNodeId) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::Bridge,
                    diag_code::kBridgeProtocol,
                    "Subtree contains invalid NodeID 0");
            }
            return false;
        }
        if (!incomingIds.insert(cur->id).second) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::Bridge,
                    diag_code::kBridgeProtocol,
                    "Duplicate NodeID #" + std::to_string(cur->id) + " inside subtree (DAG rejected)");
            }
            return false;
        }
        if (!replaceWholeTree && m_nodes.contains(cur->id)) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::Bridge,
                    diag_code::kBridgeProtocol,
                    "Duplicate NodeID #" + std::to_string(cur->id) + " already exists in store");
            }
            return false;
        }
        for (size_t i = cur->children.size(); i > 0; --i) {
            checkStack.push_back(&cur->children[i - 1]);
        }
    }

    if (!replaceWholeTree) {
        if (!m_nodes.contains(parentId)) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::Bridge,
                    diag_code::kBridgeProtocol,
                    "InsertSubtree target parent #" + std::to_string(parentId) + " does not exist");
            }
            return false;
        }
    } else {
        m_nodes.clear();
        m_rootId.reset();
        m_focusedNodeId.reset();
    }

    // 2. Materialize nodes iteratively (safe at 2,000+ depth!)
    struct BuildItem {
        const bridge::SubtreeNode* src;
        bridge::NodeId parent;
    };
    std::vector<BuildItem> stack;
    stack.push_back({&root, replaceWholeTree ? bridge::kInvalidNodeId : parentId});

    while (!stack.empty()) {
        const auto [src, pId] = stack.back();
        stack.pop_back();

        FyreNode node;
        node.id = src->id;
        node.kind = src->kind;
        node.tagName = src->tagName;
        node.textValue = src->textValue;
        node.attributes.reserve(src->attributes.size());
        for (const auto& kv : src->attributes) {
            node.attributes.insert_or_assign(kv.key, kv.value);
        }
        node.controlState = src->controlState;
        node.interactionStates = src->interactionStates;
        node.resolvedStyleStatements = src->resolvedStyleStatements;
        node.parentId = pId;
        node.childIds.reserve(src->children.size());
        for (const auto& ch : src->children) {
            node.childIds.push_back(ch.id);
        }

        m_nodes.insert_or_assign(node.id, std::move(node));

        for (size_t i = src->children.size(); i > 0; --i) {
            stack.push_back({&src->children[i - 1], src->id});
        }
    }

    if (replaceWholeTree) {
        m_rootId = root.id;
    } else {
        auto& parent = m_nodes.at(parentId);
        if (!prevSiblingId.has_value()) {
            parent.childIds.insert(parent.childIds.begin(), root.id);
        } else {
            const auto it = std::find(parent.childIds.begin(), parent.childIds.end(), *prevSiblingId);
            if (it != parent.childIds.end()) {
                parent.childIds.insert(it + 1, root.id);
            } else {
                parent.childIds.push_back(root.id);
            }
        }
    }

    m_peakNodeCount = std::max(m_peakNodeCount, m_nodes.size());
    return true;
}

void FyreNodeStore::removeSubtreeIterative(bridge::NodeId nodeId, bridge::GeometrySnapshot* geometry) {
    const auto rootIt = m_nodes.find(nodeId);
    if (rootIt == m_nodes.end()) {
        return;
    }

    const bridge::NodeId pId = rootIt->second.parentId;
    if (pId != bridge::kInvalidNodeId) {
        if (const auto pIt = m_nodes.find(pId); pIt != m_nodes.end()) {
            auto& children = pIt->second.childIds;
            children.erase(std::remove(children.begin(), children.end(), nodeId), children.end());
        }
    }
    if (m_rootId.has_value() && *m_rootId == nodeId) {
        m_rootId.reset();
    }

    std::vector<bridge::NodeId> stack;
    stack.push_back(nodeId);
    while (!stack.empty()) {
        const bridge::NodeId cur = stack.back();
        stack.pop_back();
        const auto it = m_nodes.find(cur);
        if (it == m_nodes.end()) {
            continue;
        }
        for (bridge::NodeId cid : it->second.childIds) {
            stack.push_back(cid);
        }
        if (m_focusedNodeId.has_value() && *m_focusedNodeId == cur) {
            m_focusedNodeId.reset();
        }
        if (geometry != nullptr) {
            geometry->removeNode(cur);
        }
        m_nodes.erase(it);
    }
}

bool FyreNodeStore::applyCommit(
    const bridge::RenderCommit& commit,
    FyreDiagnostics* diag,
    bridge::GeometrySnapshot* geometry,
    bool reducedMotion,
    bool& outNeedsResync) {
    outNeedsResync = false;

    // 1. Sequence validation (SPEC.md §4.4)
    if (commit.sequence == 0u) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Error,
                DiagnosticCategory::Bridge,
                diag_code::kBridgeProtocol,
                "Rejected RenderCommit with invalid sequence == 0");
        }
        outNeedsResync = true;
        return false;
    }

    const bool startsWithReset = !commit.ops.empty()
        && commit.ops.front().tag == bridge::RenderOpTag::ResetDocument;

    if (m_lastAppliedSequence != 0u && !startsWithReset) {
        const uint64_t expected = (m_lastAppliedSequence == std::numeric_limits<uint64_t>::max())
            ? 1u
            : (m_lastAppliedSequence + 1u);
        if (commit.sequence != expected) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::Bridge,
                    diag_code::kBridgeProtocol,
                    "RenderCommit sequence gap: expected " + std::to_string(expected)
                        + ", got " + std::to_string(commit.sequence));
            }
            outNeedsResync = true;
            return false;
        }
    } else if (m_lastAppliedSequence != 0u && startsWithReset) {
        // ResetDocument may arrive as a resync snapshot with any strictly advancing or wrapped seq;
        // still guard exact stale duplicate sequence unless wrapping from UINT64_MAX -> 1.
        const uint64_t expected = (m_lastAppliedSequence == std::numeric_limits<uint64_t>::max())
            ? 1u
            : (m_lastAppliedSequence + 1u);
        if (commit.sequence < expected && m_lastAppliedSequence != std::numeric_limits<uint64_t>::max()) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::Bridge,
                    diag_code::kBridgeProtocol,
                    "Stale ResetDocument sequence " + std::to_string(commit.sequence)
                        + " (last applied " + std::to_string(m_lastAppliedSequence) + ")");
            }
            outNeedsResync = true;
            return false;
        }
    }

    // 2. Apply all 13 RenderOps
    for (const auto& op : commit.ops) {
        switch (op.tag) {
        case bridge::RenderOpTag::ResetDocument:
            if (geometry != nullptr) {
                geometry->reset();
            }
            if (!insertSubtreeIterative(op.subtree, bridge::kInvalidNodeId, std::nullopt, true, diag)) {
                outNeedsResync = true;
                return false;
            }
            ++m_documentGeneration;
            break;

        case bridge::RenderOpTag::InsertSubtree:
            if (!insertSubtreeIterative(op.subtree, op.parentId, op.optionalNodeId, false, diag)) {
                outNeedsResync = true;
                return false;
            }
            break;

        case bridge::RenderOpTag::RemoveNode:
            removeSubtreeIterative(op.nodeId, geometry);
            break;

        case bridge::RenderOpTag::SetAttribute:
            if (auto* node = findNodeMutable(op.nodeId)) {
                node->attributes.insert_or_assign(op.name, op.value);
                node->invalidateStyleCache();
            }
            break;

        case bridge::RenderOpTag::RemoveAttribute:
            if (auto* node = findNodeMutable(op.nodeId)) {
                node->attributes.erase(op.name);
                node->invalidateStyleCache();
            }
            break;

        case bridge::RenderOpTag::SetText:
            if (auto* node = findNodeMutable(op.nodeId)) {
                node->textValue = op.value;
            }
            break;

        case bridge::RenderOpTag::SetControlState:
            if (auto* node = findNodeMutable(op.nodeId)) {
                node->controlState = op.controlState;
            }
            break;

        case bridge::RenderOpTag::SetFocus:
            if (!op.optionalNodeId.has_value() || m_nodes.contains(*op.optionalNodeId)) {
                m_focusedNodeId = op.optionalNodeId;
                ++m_focusGeneration;
            }
            break;

        case bridge::RenderOpTag::SetInteractionStates:
            if (auto* node = findNodeMutable(op.nodeId)) {
                node->interactionStates = op.interactionStates;
            }
            break;

        case bridge::RenderOpTag::ScrollTo:
            if (auto* node = findNodeMutable(op.nodeId)) {
                const double sx = std::isfinite(op.scrollX) ? std::max(0.0, op.scrollX) : 0.0;
                const double sy = std::isfinite(op.scrollY) ? std::max(0.0, op.scrollY) : 0.0;
                node->pendingScrollTo = PendingScrollTo{sx, sy, op.animated && !reducedMotion};
            }
            break;

        case bridge::RenderOpTag::ScrollIntoView:
            if (auto* node = findNodeMutable(op.nodeId)) {
                node->pendingScrollIntoView = PendingScrollIntoView{op.scrollAnchor, op.animated && !reducedMotion};
            }
            break;

        case bridge::RenderOpTag::SetResolvedStyles:
            if (auto* node = findNodeMutable(op.nodeId)) {
                node->resolvedStyleStatements = op.styleStatements;
                node->invalidateStyleCache();
            }
            break;

        case bridge::RenderOpTag::SetInternedStyles:
            if (auto* node = findNodeMutable(op.nodeId)) {
                std::vector<std::string> resolved;
                resolved.reserve(op.styleIndices.size());
                for (uint32_t idx : op.styleIndices) {
                    if (idx < commit.styleTable.size()) {
                        resolved.push_back(commit.styleTable[idx]);
                    } else if (diag != nullptr) {
                        diag->emit(
                            DiagnosticSeverity::Error,
                            DiagnosticCategory::Bridge,
                            diag_code::kBridgeProtocol,
                            "Out-of-bounds styleTable index " + std::to_string(idx),
                            node->summary());
                    }
                }
                node->resolvedStyleStatements = std::move(resolved);
                node->invalidateStyleCache();
            }
            break;
        }
    }

    m_lastAppliedSequence = commit.sequence;
    return true;
}

void FyreNodeStore::clear(bridge::GeometrySnapshot* geometry) {
    m_nodes.clear();
    m_rootId.reset();
    m_focusedNodeId.reset();
    ++m_documentGeneration;
    if (geometry != nullptr) {
        geometry->reset();
    }
}

void FyreNodeStore::shrinkIfNeeded() {
    if (m_nodes.size() * 4 < m_peakNodeCount || m_nodes.empty()) {
        std::unordered_map<bridge::NodeId, FyreNode> compact;
        compact.reserve(m_nodes.size());
        for (auto& [k, v] : m_nodes) {
            compact.emplace(k, std::move(v));
        }
        m_nodes.swap(compact);
        m_peakNodeCount = m_nodes.size();
    }
}

const FyreNode* FyreNodeStore::findNode(bridge::NodeId id) const noexcept {
    const auto it = m_nodes.find(id);
    return it != m_nodes.end() ? &it->second : nullptr;
}

FyreNode* FyreNodeStore::findNodeMutable(bridge::NodeId id) noexcept {
    const auto it = m_nodes.find(id);
    return it != m_nodes.end() ? &it->second : nullptr;
}

const FyreNode* FyreNodeStore::findByAttrId(std::string_view idAttr) const noexcept {
    for (const auto& [_, node] : m_nodes) {
        if (const auto a = node.attribute("id"); a.has_value() && *a == idAttr) {
            return &node;
        }
    }
    return nullptr;
}

void FyreNodeStore::setLocalAttribute(bridge::NodeId id, std::string name, std::string value) {
    if (auto* node = findNodeMutable(id)) {
        node->attributes.insert_or_assign(std::move(name), std::move(value));
        node->invalidateStyleCache();
    }
}

std::string FyreNodeStore::collectText(bridge::NodeId nodeId) const {
    const auto* start = findNode(nodeId);
    if (start == nullptr) {
        return {};
    }
    if (start->kind == bridge::NodeKind::Text) {
        return start->textValue;
    }

    std::string out;
    std::vector<bridge::NodeId> stack;
    for (size_t i = start->childIds.size(); i > 0; --i) {
        stack.push_back(start->childIds[i - 1]);
    }
    while (!stack.empty()) {
        const bridge::NodeId cid = stack.back();
        stack.pop_back();
        const auto* child = findNode(cid);
        if (child == nullptr) {
            continue;
        }
        if (child->kind == bridge::NodeKind::Text) {
            out.append(child->textValue);
        } else {
            for (size_t i = child->childIds.size(); i > 0; --i) {
                stack.push_back(child->childIds[i - 1]);
            }
        }
    }
    return out;
}

FyreNodeSnapshot FyreNodeStore::captureSnapshot(
    std::string entryKey,
    std::string url,
    std::string title) const {
    FyreNodeSnapshot snap;
    snap.rootId = m_rootId;
    snap.entryKey = std::move(entryKey);
    snap.url = std::move(url);
    snap.title = std::move(title);
    if (!m_rootId.has_value()) {
        return snap;
    }

    // Iterative copy of all reachable nodes from rootId (safe at 2,000+ depth!)
    std::vector<bridge::NodeId> stack;
    stack.push_back(*m_rootId);
    while (!stack.empty()) {
        const bridge::NodeId cid = stack.back();
        stack.pop_back();
        if (snap.nodes.contains(cid)) {
            continue;
        }
        const auto* node = findNode(cid);
        if (node == nullptr) {
            continue;
        }
        snap.nodes.emplace(cid, *node);
        for (size_t i = node->childIds.size(); i > 0; --i) {
            stack.push_back(node->childIds[i - 1]);
        }
    }
    return snap;
}

} // namespace fyre::imgui
