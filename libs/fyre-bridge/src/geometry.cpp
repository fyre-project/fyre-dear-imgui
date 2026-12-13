#include "fyre/bridge/geometry.hpp"

#include "crane_mock.h"

namespace fyre::bridge {

GeometrySnapshot::GeometrySnapshot()
    : m_handle(crane_geometry_create()) {}

GeometrySnapshot::~GeometrySnapshot() {
    if (m_handle != nullptr) {
        crane_geometry_destroy(m_handle);
        m_handle = nullptr;
    }
}

GeometrySnapshot::GeometrySnapshot(GeometrySnapshot&& other) noexcept
    : m_handle(other.m_handle) {
    other.m_handle = nullptr;
}

GeometrySnapshot& GeometrySnapshot::operator=(GeometrySnapshot&& other) noexcept {
    if (this != &other) {
        if (m_handle != nullptr) {
            crane_geometry_destroy(m_handle);
        }
        m_handle = other.m_handle;
        other.m_handle = nullptr;
    }
    return *this;
}

void GeometrySnapshot::reset() {
    if (m_handle != nullptr) {
        crane_geometry_reset(m_handle);
    }
}

void GeometrySnapshot::updateNode(
    NodeId nodeId,
    const Rect& frame,
    bool isRendered,
    int64_t zOrder,
    const std::optional<ScrollMetrics>& scroll,
    const std::optional<std::string_view>& renderedText) {
    if (m_handle == nullptr) {
        return;
    }
    const crane_rect_t rawFrame{frame.x, frame.y, frame.width, frame.height};
    crane_scroll_metrics_t rawScroll{};
    if (scroll.has_value()) {
        rawScroll = {
            scroll->offsetX,
            scroll->offsetY,
            scroll->contentWidth,
            scroll->contentHeight,
            scroll->viewportWidth,
            scroll->viewportHeight,
        };
    }
    crane_bytes_t rawText{nullptr, 0};
    if (renderedText.has_value() && !renderedText->empty()) {
        rawText = {reinterpret_cast<const uint8_t*>(renderedText->data()), renderedText->size()};
    }
    crane_geometry_update_node(
        m_handle,
        nodeId,
        rawFrame,
        isRendered,
        zOrder,
        scroll.has_value(),
        rawScroll,
        renderedText.has_value(),
        rawText);
}

void GeometrySnapshot::updateScroll(NodeId nodeId, const ScrollMetrics& metrics) {
    if (m_handle == nullptr) {
        return;
    }
    const crane_scroll_metrics_t raw{
        metrics.offsetX,
        metrics.offsetY,
        metrics.contentWidth,
        metrics.contentHeight,
        metrics.viewportWidth,
        metrics.viewportHeight,
    };
    crane_geometry_update_scroll(m_handle, nodeId, raw);
}

void GeometrySnapshot::removeNode(NodeId nodeId) {
    if (m_handle != nullptr) {
        crane_geometry_remove_node(m_handle, nodeId);
    }
}

void GeometrySnapshot::updateViewport(const ViewportMetrics& viewport) {
    if (m_handle == nullptr) {
        return;
    }
    const crane_viewport_metrics_t raw{
        viewport.width,
        viewport.height,
        viewport.scaleFactor,
        viewport.refreshRateHz,
    };
    crane_geometry_update_viewport(m_handle, raw);
}

ViewportMetrics GeometrySnapshot::viewport() const {
    if (m_handle == nullptr) {
        return {};
    }
    const crane_viewport_metrics_t raw = crane_geometry_get_viewport(m_handle);
    return ViewportMetrics{raw.width, raw.height, raw.scale_factor, raw.refresh_rate_hz};
}

std::optional<NodeId> GeometrySnapshot::hitTest(double x, double y) const {
    if (m_handle == nullptr) {
        return std::nullopt;
    }
    crane_node_id hitId = 0;
    if (crane_geometry_hit_test(m_handle, x, y, &hitId)) {
        return static_cast<NodeId>(hitId);
    }
    return std::nullopt;
}

std::optional<Rect> GeometrySnapshot::layoutBox(NodeId nodeId) const {
    if (m_handle == nullptr) {
        return std::nullopt;
    }
    crane_rect_t rect{};
    if (crane_geometry_get_layout_box(m_handle, nodeId, &rect)) {
        return Rect{rect.x, rect.y, rect.width, rect.height};
    }
    return std::nullopt;
}

bool GeometrySnapshot::isRendered(NodeId nodeId) const {
    return m_handle != nullptr && crane_geometry_is_rendered(m_handle, nodeId);
}

std::optional<ScrollMetrics> GeometrySnapshot::scrollMetrics(NodeId nodeId) const {
    if (m_handle == nullptr) {
        return std::nullopt;
    }
    crane_scroll_metrics_t raw{};
    if (crane_geometry_get_scroll(m_handle, nodeId, &raw)) {
        return ScrollMetrics{
            raw.offset_x,
            raw.offset_y,
            raw.content_width,
            raw.content_height,
            raw.viewport_width,
            raw.viewport_height,
        };
    }
    return std::nullopt;
}

std::optional<std::string> GeometrySnapshot::renderedText(NodeId nodeId) const {
    if (m_handle == nullptr) {
        return std::nullopt;
    }
    crane_owned_bytes_t raw{nullptr, 0};
    if (!crane_geometry_get_rendered_text(m_handle, nodeId, &raw)) {
        return std::nullopt;
    }
    std::string out;
    if (raw.ptr != nullptr && raw.len > 0) {
        out.assign(reinterpret_cast<const char*>(raw.ptr), raw.len);
    }
    crane_bytes_free(raw);
    return out;
}

size_t GeometrySnapshot::trackedCount() const {
    return m_handle != nullptr ? crane_geometry_tracked_count(m_handle) : 0u;
}

} // namespace fyre::bridge
