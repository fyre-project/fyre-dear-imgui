#pragma once

#include "fyre/bridge/engine_host.hpp"
#include "fyre/bridge/node_store.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/imgui/capabilities.hpp"
#include "fyre/imgui/diagnostics.hpp"
#include "fyre/imgui/style_parser.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fyre::imgui {

using FyreNode = bridge::FyreNode;
struct RenderContext;

using CustomViewBuilder = std::function<void(const FyreNode& node, RenderContext& ctx)>;

using NativeFunctionHandler = std::function<std::string(
    bridge::TabId tabId,
    bridge::NodeId nodeId,
    std::string_view argumentJson)>;

struct RegisteredViewEntry {
    bridge::ElementDefinitionSpec spec;
    CustomViewBuilder customBuilder; // nullptr => built-in renderer handles this tag
    bool isCustom = false;
};

// Element, Modifier, NativeFunction & Capability Registry (SPEC.md §3, §5.4, §7, §8)
class FyreElementRegistry {
public:
    explicit FyreElementRegistry(FyreDiagnostics* diagnostics = nullptr);

    // Exact 9 lowercase reserved VML Core envelope tags (SPEC.md §3.2)
    [[nodiscard]] static bool isReservedEnvelopeTag(std::string_view tagName) noexcept;
    [[nodiscard]] static bool isValidDialectTagName(std::string_view tagName) noexcept;

    // Register all 70+ built-in PascalCase Dear ImGui elements.
    void registerBuiltInElements();

    // Custom Views (SPEC.md §7.1) — MUST be registered before engine.start() (freeze()).
    bool registerView(
        std::string tagName,
        bridge::ElementDefinitionSpec descriptor,
        CustomViewBuilder builder);

    bool registerView(std::string tagName, CustomViewBuilder builder);

    // Alias emphasizing throwing builders caught at node boundary (FYRE-VIEW-001).
    bool registerThrowingView(
        std::string tagName,
        bridge::ElementDefinitionSpec descriptor,
        CustomViewBuilder builder);

    bool registerThrowingView(std::string tagName, CustomViewBuilder builder);

    // Custom Modifiers (SPEC.md §7.2) — LIFO stack + atomic modifierGeneration++ invalidation.
    bool registerModifier(
        std::string name,
        CustomModifierHandler handler,
        ModifierContextKind contextKind = ModifierContextKind::Generic);

    bool unregisterModifier(std::string_view name);

    // Native Functions (SPEC.md §7.4)
    bool registerFunction(std::string name, NativeFunctionHandler handler);
    bool unregisterFunction(std::string_view name);
    [[nodiscard]] std::string invokeFunction(
        bridge::TabId tabId,
        bridge::NodeId nodeId,
        std::string_view name,
        std::string_view argumentJson) const;

    // Capabilities (SPEC.md §8.1)
    bool registerCapability(std::shared_ptr<FyreCapabilityProvider> provider);
    bool unregisterCapability(std::string_view capabilityId);
    [[nodiscard]] std::shared_ptr<FyreCapabilityProvider> capability(std::string_view capabilityId) const;
    [[nodiscard]] std::string invokeCapability(
        std::string_view capabilityId,
        std::string_view method,
        std::string_view payloadJson) const;

    // Boot-time immutability freeze (SPEC.md §3.5)
    void freeze();
    [[nodiscard]] bool isFrozen() const noexcept { return m_frozen.load(std::memory_order_acquire); }

    // Exact byte-wise case-sensitive lookup + O(1) case-insensitive typo hint (FYRE-TAG-002).
    [[nodiscard]] std::optional<RegisteredViewEntry> lookupExact(std::string_view tagName) const;
    // Lock-free zero-copy pointer lookup valid once isFrozen() == true (immutable boot catalog).
    [[nodiscard]] const RegisteredViewEntry* lookupExactFrozen(std::string_view tagName) const noexcept;
    [[nodiscard]] std::optional<std::string> suggestTag(std::string_view tagName) const;
    [[nodiscard]] bool hasElement(std::string_view tagName) const;
    [[nodiscard]] size_t elementCount() const;

    // Modifiers & generation counter
    [[nodiscard]] uint64_t modifierGeneration() const noexcept {
        return m_modifierGeneration.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::unordered_map<std::string, std::vector<CustomModifierEntry>> customModifiersSnapshot() const;
    // Lock-free zero-copy reference valid once isFrozen() == true (immutable boot modifiers).
    [[nodiscard]] const std::unordered_map<std::string, std::vector<CustomModifierEntry>>* customModifiersFrozen() const noexcept;
    [[nodiscard]] std::shared_ptr<const std::unordered_set<std::string>> customModifierNameSet() const;

    // Build boot-time immutable DialectManifest & DialectCapabilities (SPEC.md §3.4)
    [[nodiscard]] bridge::DialectManifest buildDialectManifest() const;
    [[nodiscard]] bridge::DialectCapabilities buildDialectCapabilities() const;

    // Lock-free @supports probe snapshot compatible with crane_supports_probe_fn
    [[nodiscard]] bridge::SupportsProbeFn makeSupportsProbe() const;

private:
    FyreDiagnostics* m_diag = nullptr;
    mutable std::mutex m_mutex;
    std::atomic<bool> m_frozen{false};
    std::atomic<uint64_t> m_modifierGeneration{1};

    struct TransparentStringHash {
        using is_transparent = void;
        size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view>{}(sv); }
        size_t operator()(const std::string& s) const noexcept { return std::hash<std::string_view>{}(s); }
    };

    std::vector<std::string> m_elementOrder;
    std::unordered_map<std::string, RegisteredViewEntry, TransparentStringHash, std::equal_to<>> m_elements;
    std::unordered_map<std::string, std::string> m_lowerCaseIndex; // lowercase -> first canonical casing

    std::unordered_map<std::string, std::vector<CustomModifierEntry>> m_customModifiers;
    std::shared_ptr<const std::unordered_set<std::string>> m_customModifierNames;

    std::unordered_map<std::string, NativeFunctionHandler> m_nativeFunctions;
    std::unordered_map<std::string, std::shared_ptr<FyreCapabilityProvider>> m_capabilities;
};

} // namespace fyre::imgui
