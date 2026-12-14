#pragma once

#include "fyre/imgui/diagnostics.hpp"
#include "fyre/imgui/safe_attributes.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fyre::imgui {

struct RgbaColor {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;

    bool operator==(const RgbaColor&) const = default;
};

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    bool operator==(const Vec2&) const = default;
};

enum class ModifierContextKind : uint8_t {
    Generic = 0, // Valid on any view/element
    Text = 1,    // VSS §11 text-specific modifiers
    Image = 2,   // VSS §11 image-specific modifiers
    Shape = 3,   // VSS §11 shape/canvas-specific modifiers
};

struct ModifierArg {
    std::string label; // Optional named label (e.g. "isPresented" in sheet(isPresented: attr(showSheet, false), content: :slot))
    std::string raw;   // Trimmed raw value expression (quotes stripped if string literal)
    bool isString = false;
    bool isSlot = false; // Starts with ':'
};

struct ModifierCall {
    std::string name;
    std::vector<ModifierArg> args;
};

struct ResolvedImGuiStyle {
    // Layout & sizing
    std::optional<float> paddingTop;
    std::optional<float> paddingRight;
    std::optional<float> paddingBottom;
    std::optional<float> paddingLeft;
    std::optional<Vec2> framePadding;
    std::optional<Vec2> windowPadding;
    std::optional<Vec2> itemSpacing;
    std::optional<Vec2> itemInnerSpacing;
    std::optional<float> indentSpacing;
    std::optional<float> width;
    std::optional<float> height;
    std::optional<float> minWidth;
    std::optional<float> minHeight;
    std::optional<float> maxWidth;
    std::optional<float> maxHeight;
    bool fillWidth = false;
    bool fillHeight = false;
    std::string alignment;

    // ImGui colors
    std::optional<RgbaColor> textColor;
    std::optional<RgbaColor> bgColor;
    std::optional<RgbaColor> childBg;
    std::optional<RgbaColor> windowBg;
    std::optional<RgbaColor> popupBg;
    std::optional<RgbaColor> buttonColor;
    std::optional<RgbaColor> buttonHoveredColor;
    std::optional<RgbaColor> buttonActiveColor;
    std::optional<RgbaColor> frameBg;
    std::optional<RgbaColor> frameBgHovered;
    std::optional<RgbaColor> frameBgActive;
    std::optional<RgbaColor> headerColor;
    std::optional<RgbaColor> headerHoveredColor;
    std::optional<RgbaColor> headerActiveColor;
    std::optional<RgbaColor> accentColor;
    std::optional<RgbaColor> borderColor;

    // ImGui rounding & borders
    std::optional<float> borderSize;
    std::optional<float> frameBorderSize;
    std::optional<float> windowBorderSize;
    std::optional<float> childBorderSize;
    std::optional<float> cornerRadius;
    std::optional<float> frameRounding;
    std::optional<float> windowRounding;
    std::optional<float> childRounding;
    std::optional<float> popupRounding;
    std::optional<float> grabRounding;
    std::optional<float> tabRounding;
    std::optional<float> alpha;

    // Behavior & interaction modifiers (strictly unidirectional — zero two-way bindings!)
    bool disabled = false;
    bool hidden = false;
    std::optional<std::string> tooltip;
    std::optional<std::string> tapEventName;
    std::optional<std::string> hoverEventName;
    std::optional<bool> sheetPresented;
    std::optional<std::string> sheetSlotName;
    std::optional<bool> coverPresented;
    std::optional<std::string> coverSlotName;
    std::optional<std::string> searchText;
    std::optional<std::string> explicitId;

    // Text-specific (VSS §11)
    std::optional<float> fontSize;
    std::optional<std::string> fontFamily;
    std::optional<int> fontWeight;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strikethrough = false;
    bool monospace = false;
    bool wrapText = false;
    std::optional<int> lineLimit;
    std::string textAlign;

    // Image-specific (VSS §11)
    std::optional<RgbaColor> imageTint;
    std::optional<RgbaColor> imageBorder;
    std::optional<float> imageScale;
    bool resizable = false;
    std::optional<float> aspectRatio;

    // Shape-specific (VSS §11)
    std::optional<RgbaColor> shapeFill;
    std::optional<RgbaColor> shapeStroke;
    std::optional<float> shapeStrokeWidth;

    // Extensible custom key-value data populated by custom modifiers
    std::unordered_map<std::string, std::string> customProperties;
};

using CustomModifierHandler = std::function<bool(
    const ModifierCall& call,
    const AttributeMap& nodeAttrs,
    ResolvedImGuiStyle& inOutStyle)>;

struct CustomModifierEntry {
    ModifierContextKind contextKind = ModifierContextKind::Generic;
    CustomModifierHandler handler;
};

struct ParseChainResult {
    std::vector<ModifierCall> calls;
    bool hadBudgetOrSyntaxError = false;
    bool containsDynamicAttr = false;
};

// Native Dear ImGui ModifierParser (SPEC.md §6)
// Zero external dependencies, 512-entry generation-invalidated LRU cache,
// hard DoS budgets (32 KiB / 128 mods / 64 depth / 1,024 AST / 32 issues),
// strict rejection of legacy '$' two-way binding syntax, full CSS Values 5 one-way attr(),
// VSS §11 context partitioning, and lock-free @supports probe.
class ImGuiModifierParser {
public:
    static constexpr size_t kMaxStyleBytes = 32'768;
    static constexpr size_t kMaxModifiers = 128;
    static constexpr size_t kMaxNestingDepth = 64;
    static constexpr size_t kMaxAstNodes = 1'024;
    static constexpr size_t kMaxIssues = 32;
    static constexpr size_t kLruCapacity = 512;

    ImGuiModifierParser();

    // Parse a single raw modifier statement / chain with LRU caching (bypassed for >32KiB or attr()).
    [[nodiscard]] ParseChainResult parseChain(
        std::string_view input,
        uint64_t modifierGeneration,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {}) const;

    // Resolve and apply a sequence of VSS statements (with VSS §11 partitioning + LIFO custom modifiers).
    [[nodiscard]] ResolvedImGuiStyle resolveStatements(
        std::string_view elementTag,
        const std::vector<std::string>& statements,
        const AttributeMap& nodeAttributes,
        uint64_t modifierGeneration,
        const std::unordered_map<std::string, std::vector<CustomModifierEntry>>* customModifiers = nullptr,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {}) const;

    // Lock-free pure signature-level @supports(...) probe (SPEC.md §6.4).
    // NEVER mutates caches, NEVER acquires UI locks, NEVER emits user diagnostics.
    [[nodiscard]] static bool probeSupports(
        std::string_view statement,
        const std::unordered_set<std::string>* customModifierNames = nullptr);

    // Evaluates one-way CSS Values 5 attr(name [type(<type>)][, fallback]) against node attributes.
    [[nodiscard]] static std::string expandDynamicAttr(
        std::string_view rawExpr,
        const AttributeMap& nodeAttributes);

    // Color & value parsers exposed for reuse in renderer & tests.
    [[nodiscard]] static std::optional<RgbaColor> parseColor(std::string_view raw);
    [[nodiscard]] static std::optional<float> parseLength(std::string_view raw);
    [[nodiscard]] static ModifierContextKind builtInContextKind(std::string_view modName) noexcept;
    [[nodiscard]] static bool isBuiltInModifier(std::string_view modName) noexcept;
    [[nodiscard]] static std::vector<std::string> allBuiltInModifierNames();

    [[nodiscard]] static ModifierContextKind elementContextKind(std::string_view tagName) noexcept;

    void clearCache();
    [[nodiscard]] size_t cacheSize() const;
    [[nodiscard]] uint64_t cacheHits() const noexcept { return m_cacheHits.load(std::memory_order_relaxed); }
    [[nodiscard]] uint64_t cacheMisses() const noexcept { return m_cacheMisses.load(std::memory_order_relaxed); }

private:
    struct CacheKey {
        std::string text;
        uint64_t generation = 0;

        bool operator==(const CacheKey&) const = default;
    };

    struct CacheKeyHash {
        size_t operator()(const CacheKey& k) const noexcept {
            const size_t h1 = std::hash<std::string>{}(k.text);
            const size_t h2 = std::hash<uint64_t>{}(k.generation);
            return h1 ^ (h2 + 0x9e3779b97f4a7c15ull + (h1 << 6u) + (h1 >> 2u));
        }
    };

    using LruList = std::list<std::pair<CacheKey, ParseChainResult>>;

    static ParseChainResult parseUncached(
        std::string_view input,
        FyreDiagnostics* diag,
        std::string_view nodeSummary);

    static bool applyBuiltInModifier(
        const ModifierCall& call,
        ResolvedImGuiStyle& style,
        bool validateOnly);

    mutable std::mutex m_cacheMutex;
    mutable LruList m_lruList;
    mutable std::unordered_map<CacheKey, LruList::iterator, CacheKeyHash> m_lruMap;
    mutable std::atomic<uint64_t> m_cacheHits{0};
    mutable std::atomic<uint64_t> m_cacheMisses{0};
};

} // namespace fyre::imgui
