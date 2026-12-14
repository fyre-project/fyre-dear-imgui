#include "fyre/imgui/element_registry.hpp"

#include "fyre/imgui/dialect.hpp"
#include "fyre/imgui/json_utils.hpp"
#include "fyre/imgui/safe_attributes.hpp"

#include <algorithm>

namespace fyre::imgui {

namespace {

bridge::ElementDefinitionSpec makeSpec(
    std::string tag,
    std::vector<std::string> observed,
    bool formAssoc,
    bridge::ControlStateSchema schema,
    std::string ariaRole,
    std::vector<std::string> slots = {},
    bool contextMods = false,
    std::vector<std::string> jsProps = {},
    std::vector<std::string> jsMethods = {},
    std::vector<std::string> events = {}) {
    bridge::ElementDefinitionSpec s;
    s.tagName = std::move(tag);
    s.observedAttributes = std::move(observed);
    s.formAssociated = formAssoc;
    s.controlStateSchema = schema;
    s.defaultAriaRole = std::move(ariaRole);
    s.templateSlots = std::move(slots);
    s.contextSpecificModifiers = contextMods;
    s.jsProperties = std::move(jsProps);
    s.jsMethods = std::move(jsMethods);
    s.dispatchedEvents = std::move(events);
    return s;
}

} // namespace

FyreElementRegistry::FyreElementRegistry(FyreDiagnostics* diagnostics)
    : m_diag(diagnostics)
    , m_customModifierNames(std::make_shared<std::unordered_set<std::string>>()) {
    registerBuiltInElements();
}

bool FyreElementRegistry::isReservedEnvelopeTag(std::string_view tagName) noexcept {
    // Exact 9 lowercase VML 2.1 Core envelope tags ONLY (PascalCase <Link>, <Title> MUST be accepted!)
    return bridge::isReservedEnvelopeTag(tagName);
}

bool FyreElementRegistry::isValidDialectTagName(std::string_view tagName) noexcept {
    if (tagName.empty() || isReservedEnvelopeTag(tagName)) {
        return false;
    }
    const unsigned char first = static_cast<unsigned char>(tagName.front());
    if (first >= '0' && first <= '9') {
        return false;
    }
    for (unsigned char c : tagName) {
        if (c <= 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    return true;
}

void FyreElementRegistry::registerBuiltInElements() {
    using CS = bridge::ControlStateSchema;
    // 1:1 Manifest Truth Table: EVERY advertised element, attribute, template slot, control state,
    // and event below is genuinely implemented in ImGuiRenderer (zero ghost entries!).
    const std::vector<bridge::ElementDefinitionSpec> builtIns = {
        // Windows, Panels & Containers
        makeSpec("Window", {"title", "open", "flags", "border", "width", "height", "id", "class", "style"}, false, CS::None, "region"),
        makeSpec("Child", {"border", "width", "height", "id", "class", "style"}, false, CS::None, "region"),
        makeSpec("VStack", {"spacing", "alignment", "id", "class", "style"}, false, CS::None, "group"),
        makeSpec("HStack", {"spacing", "alignment", "wrap", "id", "class", "style"}, false, CS::None, "group"),
        makeSpec("ZStack", {"alignment", "id", "class", "style"}, false, CS::None, "group"),
        makeSpec("Group", {"id", "class", "style"}, false, CS::None, "group"),
        makeSpec("ScrollView", {"axes", "showsIndicators", "border", "width", "height", "id", "class", "style"}, false, CS::None, "region"),
        makeSpec("Section", {"header", "footer", "title", "id", "class", "style"}, false, CS::None, "region", {"header", "footer"}),
        makeSpec("Card", {"title", "subtitle", "header", "footer", "id", "class", "style"}, false, CS::None, "region", {"header", "footer"}),
        makeSpec("Grid", {"columns", "spacing", "id", "class", "style"}, false, CS::None, "grid"),
        makeSpec("HGrid", {"rows", "spacing", "id", "class", "style"}, false, CS::None, "grid"),
        makeSpec("VGrid", {"columns", "spacing", "id", "class", "style"}, false, CS::None, "grid"),
        makeSpec("Flow", {"spacing", "id", "class", "style"}, false, CS::None, "group"),
        makeSpec("DockSpace", {"id", "class", "style"}, false, CS::None, "region"),
        makeSpec("CollapsingHeader", {"title", "isExpanded", "defaultOpen", "id", "class", "style"}, false, CS::Checked, "button", {}, false, {"isExpanded"}, {}, {"change"}),
        makeSpec("TreeNode", {"label", "title", "isExpanded", "defaultOpen", "id", "class", "style"}, false, CS::Checked, "treeitem", {}, false, {"isExpanded"}, {}, {"change"}),
        makeSpec("DisclosureGroup", {"label", "title", "isExpanded", "id", "class", "style"}, false, CS::Checked, "button", {"label"}, false, {"isExpanded"}, {}, {"change"}),
        makeSpec("GroupBox", {"label", "title", "id", "class", "style"}, false, CS::None, "group", {"label"}),

        // Tabs, Tables & Virtualized Lists
        makeSpec("TabBar", {"selected", "selection", "id", "class", "style"}, false, CS::Selection, "tablist", {}, false, {"selected"}, {}, {"change"}),
        makeSpec("TabItem", {"title", "label", "value", "id", "class", "style"}, false, CS::None, "tab"),
        makeSpec("TabView", {"selection", "selected", "id", "class", "style"}, false, CS::Selection, "tablist", {}, false, {"selection"}, {}, {"change"}),
        makeSpec("Tab", {"title", "label", "value", "id", "class", "style"}, false, CS::None, "tab"),
        makeSpec("Table", {"columns", "borders", "rowBg", "resizable", "sortable", "height", "id", "class", "style"}, false, CS::Selection, "table", {}, false, {"selection"}, {}, {"select"}),
        makeSpec("TableColumn", {"title", "width", "id", "class", "style"}, false, CS::None, "columnheader"),
        makeSpec("TableRow", {"selected", "value", "id", "class", "style"}, false, CS::None, "row", {}, false, {}, {}, {"activate"}),
        makeSpec("List", {"selection", "height", "border", "id", "class", "style"}, false, CS::Selection, "list", {}, false, {"selection"}, {}, {"select"}),
        makeSpec("LazyVStack", {"spacing", "height", "id", "class", "style"}, false, CS::None, "list"),
        makeSpec("Form", {"id", "class", "style"}, false, CS::None, "form", {}, false, {}, {"submit", "reset"}, {"submit"}),

        // Navigation, Menus & Modals
        makeSpec("NavigationStack", {"title", "id", "class", "style"}, false, CS::None, "navigation"),
        makeSpec("NavigationSplitView", {"sidebarWidth", "id", "class", "style"}, false, CS::None, "navigation", {"sidebar", "detail"}),
        makeSpec("NavigationLink", {"destination", "href", "title", "label", "presentation", "id", "class", "style"}, false, CS::None, "link", {}, false, {}, {}, {"activate"}),
        makeSpec("MenuBar", {"id", "class", "style"}, false, CS::None, "menubar"),
        makeSpec("Menu", {"label", "title", "id", "class", "style"}, false, CS::None, "menu"),
        makeSpec("MenuItem", {"label", "title", "shortcut", "disabled", "id", "class", "style"}, false, CS::None, "menuitem", {}, false, {}, {}, {"activate"}),
        makeSpec("Popup", {"open", "isPresented", "title", "message", "id", "class", "style"}, false, CS::Checked, "dialog", {}, false, {}, {}, {"dismiss"}),
        makeSpec("Modal", {"open", "isPresented", "title", "message", "id", "class", "style"}, false, CS::Checked, "dialog", {}, false, {}, {}, {"dismiss"}),
        makeSpec("Dialog", {"open", "isPresented", "title", "message", "id", "class", "style"}, false, CS::Checked, "dialog", {}, false, {}, {}, {"dismiss"}),
        makeSpec("Tooltip", {"text", "id", "class", "style"}, false, CS::None, "tooltip"),

        // Dividers & Spacers
        makeSpec("Spacer", {"size", "width", "height", "id", "class", "style"}, false, CS::None, "presentation"),
        makeSpec("Divider", {"id", "class", "style"}, false, CS::None, "separator"),
        makeSpec("Separator", {"label", "text", "id", "class", "style"}, false, CS::None, "separator"),

        // Typography & Display (Notice PascalCase <Title> and <Link>!)
        makeSpec("Text", {"context", "content", "id", "class", "style"}, false, CS::None, "text", {}, true),
        makeSpec("Heading", {"level", "id", "class", "style"}, false, CS::None, "heading", {}, true),
        makeSpec("Title", {"level", "id", "class", "style"}, false, CS::None, "heading", {}, true),
        makeSpec("Label", {"title", "icon", "systemName", "id", "class", "style"}, false, CS::None, "text", {}, true),
        makeSpec("Badge", {"text", "variant", "id", "class", "style"}, false, CS::None, "status", {}, true),
        makeSpec("Markdown", {"content", "id", "class", "style"}, false, CS::None, "article", {}, true),
        makeSpec("ContentUnavailableView", {"title", "description", "icon", "id", "class", "style"}, false, CS::None, "status", {"actions"}),

        // Buttons & Links
        makeSpec("Button", {"title", "label", "variant", "role", "action", "disabled", "id", "class", "style"}, false, CS::None, "button", {}, false, {"disabled"}, {"click"}, {"activate"}),
        makeSpec("SmallButton", {"title", "label", "action", "disabled", "id", "class", "style"}, false, CS::None, "button", {}, false, {"disabled"}, {"click"}, {"activate"}),
        makeSpec("Link", {"href", "destination", "title", "id", "class", "style"}, false, CS::None, "link", {}, false, {"href"}, {}, {"activate"}),
        makeSpec("ShareLink", {"item", "href", "title", "subject", "message", "id", "class", "style"}, false, CS::None, "button", {}, false, {}, {}, {"activate"}),

        // Form Controls (strictly unidirectional via EditControl + monotonic edit_revision)
        makeSpec("Checkbox", {"label", "checked", "isOn", "disabled", "id", "class", "style"}, true, CS::Checked, "checkbox", {}, false, {"checked"}, {}, {"change"}),
        makeSpec("Toggle", {"label", "isOn", "checked", "disabled", "id", "class", "style"}, true, CS::Checked, "switch", {}, false, {"isOn"}, {}, {"change"}),
        makeSpec("Switch", {"label", "isOn", "checked", "disabled", "id", "class", "style"}, true, CS::Checked, "switch", {}, false, {"isOn"}, {}, {"change"}),
        makeSpec("RadioButton", {"label", "checked", "value", "group", "disabled", "id", "class", "style"}, true, CS::Checked, "radio", {}, false, {"checked"}, {}, {"change"}),
        makeSpec("Slider", {"label", "value", "min", "max", "step", "in", "format", "disabled", "id", "class", "style"}, true, CS::Numeric, "slider", {}, false, {"value"}, {}, {"input", "change"}),
        makeSpec("SliderInt", {"label", "value", "min", "max", "step", "in", "disabled", "id", "class", "style"}, true, CS::Numeric, "slider", {}, false, {"value"}, {}, {"input", "change"}),
        makeSpec("DragFloat", {"label", "value", "min", "max", "speed", "format", "disabled", "id", "class", "style"}, true, CS::Numeric, "spinbutton", {}, false, {"value"}, {}, {"input", "change"}),
        makeSpec("Stepper", {"label", "value", "min", "max", "step", "in", "disabled", "id", "class", "style"}, true, CS::Numeric, "spinbutton", {}, false, {"value"}, {}, {"change"}),
        makeSpec("Combo", {"label", "value", "selected", "options", "disabled", "id", "class", "style"}, true, CS::Selection, "combobox", {}, false, {"value"}, {}, {"change"}),
        makeSpec("Picker", {"label", "selection", "value", "options", "disabled", "id", "class", "style"}, true, CS::Selection, "combobox", {}, false, {"selection"}, {}, {"change"}),
        makeSpec("ListBox", {"label", "selection", "value", "options", "height", "disabled", "id", "class", "style"}, true, CS::Selection, "listbox", {}, false, {"selection"}, {}, {"change"}),
        makeSpec("InputText", {"label", "value", "placeholder", "hint", "disabled", "id", "class", "style"}, true, CS::Text, "textbox", {}, false, {"value"}, {"focus"}, {"input", "change"}),
        makeSpec("TextField", {"label", "value", "placeholder", "prompt", "disabled", "id", "class", "style"}, true, CS::Text, "textbox", {}, false, {"value"}, {"focus"}, {"input", "change"}),
        makeSpec("SecureField", {"label", "value", "placeholder", "disabled", "id", "class", "style"}, true, CS::Text, "textbox", {}, false, {"value"}, {"focus"}, {"input", "change"}),
        makeSpec("TextEditor", {"label", "value", "rows", "height", "disabled", "id", "class", "style"}, true, CS::Text, "textbox", {}, false, {"value"}, {"focus"}, {"input", "change"}),
        makeSpec("ColorPicker", {"label", "value", "color", "disabled", "id", "class", "style"}, true, CS::Color, "button", {}, false, {"value"}, {}, {"change"}),
        makeSpec("DatePicker", {"label", "value", "min", "max", "disabled", "id", "class", "style"}, true, CS::Date, "textbox", {}, false, {"value"}, {}, {"change"}),
        makeSpec("MultiDatePicker", {"label", "values", "min", "max", "disabled", "id", "class", "style"}, true, CS::MultiDate, "listbox", {}, false, {"values"}, {}, {"change"}),

        // Indicators, Feedback & Plots
        makeSpec("ProgressBar", {"value", "total", "overlay", "indeterminate", "id", "class", "style"}, false, CS::Numeric, "progressbar"),
        makeSpec("ProgressView", {"value", "total", "label", "indeterminate", "id", "class", "style"}, false, CS::Numeric, "progressbar"),
        makeSpec("Gauge", {"value", "min", "max", "label", "id", "class", "style"}, false, CS::Numeric, "meter"),
        makeSpec("Spinner", {"label", "radius", "id", "class", "style"}, false, CS::None, "progressbar"),
        makeSpec("BusyIndicator", {"running", "label", "radius", "id", "class", "style"}, false, CS::None, "progressbar"),
        makeSpec("PlotLines", {"label", "values", "min", "max", "overlay", "height", "id", "class", "style"}, false, CS::None, "img"),
        makeSpec("PlotHistogram", {"label", "values", "min", "max", "overlay", "height", "id", "class", "style"}, false, CS::None, "img"),
        makeSpec("Sparkline", {"values", "color", "height", "id", "class", "style"}, false, CS::None, "img"),

        // Vector Graphics & Shapes (context_specific_modifiers = true)
        makeSpec("Canvas", {"width", "height", "commands", "id", "class", "style"}, false, CS::None, "img", {}, true),
        makeSpec("Rectangle", {"width", "height", "fill", "stroke", "id", "class", "style"}, false, CS::None, "img", {}, true),
        makeSpec("RoundedRectangle", {"width", "height", "cornerRadius", "fill", "stroke", "id", "class", "style"}, false, CS::None, "img", {}, true),
        makeSpec("Circle", {"radius", "diameter", "width", "height", "fill", "stroke", "id", "class", "style"}, false, CS::None, "img", {}, true),
        makeSpec("Capsule", {"width", "height", "fill", "stroke", "id", "class", "style"}, false, CS::None, "img", {}, true),

        // Media, Fonts & Declarative Animations
        makeSpec("Image", {"src", "alt", "width", "height", "id", "class", "style"}, false, CS::None, "img", {}, true),
        makeSpec("AsyncImage", {"src", "url", "alt", "width", "height", "id", "class", "style"}, false, CS::None, "img", {"phase.empty", "phase.success", "phase.failure"}, true),
        makeSpec("FontFace", {"family", "src", "weight", "fontStyle", "display", "id"}, false, CS::None, "none", {}, false, {}, {}, {"load", "error"}),
        makeSpec("AnimatedBox", {"duration", "easing", "scale", "offsetX", "offsetY", "repeating", "id", "class", "style"}, false, CS::None, "group"),
        makeSpec("PhaseAnimator", {"phases", "duration", "easing", "offsetX", "offsetY", "scale", "repeating", "id", "class", "style"}, false, CS::None, "group"),
        makeSpec("KeyframeAnimator", {"duration", "easing", "offsetX", "offsetY", "scale", "repeating", "id", "class", "style"}, false, CS::None, "group"),
    };

    std::lock_guard lock(m_mutex);
    for (const auto& spec : builtIns) {
        if (!m_elements.contains(spec.tagName)) {
            m_elementOrder.push_back(spec.tagName);
        }
        m_elements[spec.tagName] = RegisteredViewEntry{spec, nullptr, false};
        const std::string lower = SafeAttributes::toLowerAscii(spec.tagName);
        if (!m_lowerCaseIndex.contains(lower)) {
            m_lowerCaseIndex.emplace(lower, spec.tagName);
        }
    }
}

bool FyreElementRegistry::registerView(
    std::string tagName,
    bridge::ElementDefinitionSpec descriptor,
    CustomViewBuilder builder) {
    if (m_frozen.load(std::memory_order_acquire)) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Tag,
                diag_code::kTagSlotOrReserved,
                "Cannot register view '" + tagName + "' after engine.start() froze the boot DialectManifest");
        }
        return false;
    }
    if (isReservedEnvelopeTag(tagName)) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Tag,
                diag_code::kTagReservedEnvelope,
                "Rejected reserved lowercase VML Core envelope tag '" + tagName + "'");
        }
        return false;
    }
    if (!isValidDialectTagName(tagName)) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Tag,
                diag_code::kTagSlotOrReserved,
                "Rejected invalid dialect tag name '" + tagName + "'");
        }
        return false;
    }
    descriptor.tagName = tagName;

    std::lock_guard lock(m_mutex);
    if (!m_elements.contains(tagName)) {
        m_elementOrder.push_back(tagName);
    }
    m_elements[tagName] = RegisteredViewEntry{std::move(descriptor), std::move(builder), true};
    const std::string lower = SafeAttributes::toLowerAscii(tagName);
    if (!m_lowerCaseIndex.contains(lower)) {
        m_lowerCaseIndex.emplace(lower, tagName);
    }
    return true;
}

bool FyreElementRegistry::registerView(std::string tagName, CustomViewBuilder builder) {
    bridge::ElementDefinitionSpec desc;
    desc.tagName = tagName;
    desc.defaultAriaRole = "group";
    return registerView(std::move(tagName), std::move(desc), std::move(builder));
}

bool FyreElementRegistry::registerThrowingView(
    std::string tagName,
    bridge::ElementDefinitionSpec descriptor,
    CustomViewBuilder builder) {
    return registerView(std::move(tagName), std::move(descriptor), std::move(builder));
}

bool FyreElementRegistry::registerThrowingView(std::string tagName, CustomViewBuilder builder) {
    return registerView(std::move(tagName), std::move(builder));
}

bool FyreElementRegistry::registerModifier(
    std::string name,
    CustomModifierHandler handler,
    ModifierContextKind contextKind) {
    if (m_frozen.load(std::memory_order_acquire) || name.empty() || !handler) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    m_customModifiers[name].push_back(CustomModifierEntry{contextKind, std::move(handler)});

    auto nextNames = std::make_shared<std::unordered_set<std::string>>(*m_customModifierNames);
    nextNames->insert(name);
    m_customModifierNames = std::move(nextNames);

    m_modifierGeneration.fetch_add(1, std::memory_order_release);
    return true;
}

bool FyreElementRegistry::unregisterModifier(std::string_view name) {
    if (m_frozen.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    const auto it = m_customModifiers.find(std::string(name));
    if (it == m_customModifiers.end()) {
        return false;
    }
    m_customModifiers.erase(it);

    auto nextNames = std::make_shared<std::unordered_set<std::string>>(*m_customModifierNames);
    nextNames->erase(std::string(name));
    m_customModifierNames = std::move(nextNames);

    m_modifierGeneration.fetch_add(1, std::memory_order_release);
    return true;
}

bool FyreElementRegistry::registerFunction(std::string name, NativeFunctionHandler handler) {
    if (m_frozen.load(std::memory_order_acquire) || name.empty() || !handler) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    m_nativeFunctions[std::move(name)] = std::move(handler);
    return true;
}

bool FyreElementRegistry::unregisterFunction(std::string_view name) {
    if (m_frozen.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    return m_nativeFunctions.erase(std::string(name)) > 0;
}

std::string FyreElementRegistry::invokeFunction(
    bridge::TabId tabId,
    bridge::NodeId nodeId,
    std::string_view name,
    std::string_view argumentJson) const {
    NativeFunctionHandler fn;
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_nativeFunctions.find(std::string(name));
        if (it != m_nativeFunctions.end()) {
            fn = it->second;
        }
    }
    if (!fn) {
        return std::string("{\"error\":\"Unknown native function\",\"function\":")
            + escapeJsonString(name) + "}";
    }
    try {
        return fn(tabId, nodeId, argumentJson);
    } catch (const std::exception& ex) {
        return std::string("{\"error\":") + escapeJsonString(ex.what()) + "}";
    } catch (...) {
        return "{\"error\":\"Native function threw an unknown exception\"}";
    }
}

bool FyreElementRegistry::registerCapability(std::shared_ptr<FyreCapabilityProvider> provider) {
    if (m_frozen.load(std::memory_order_acquire) || !provider || provider->id().empty()) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    m_capabilities[provider->id()] = std::move(provider);
    return true;
}

bool FyreElementRegistry::unregisterCapability(std::string_view capabilityId) {
    if (m_frozen.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    return m_capabilities.erase(std::string(capabilityId)) > 0;
}

std::shared_ptr<FyreCapabilityProvider> FyreElementRegistry::capability(std::string_view capabilityId) const {
    std::lock_guard lock(m_mutex);
    const auto it = m_capabilities.find(std::string(capabilityId));
    return it != m_capabilities.end() ? it->second : nullptr;
}

std::string FyreElementRegistry::invokeCapability(
    std::string_view capabilityId,
    std::string_view method,
    std::string_view payloadJson) const {
    auto provider = capability(capabilityId);
    if (!provider) {
        return std::string("{\"error\":\"Capability not available\",\"capabilityId\":")
            + escapeJsonString(capabilityId) + "}";
    }
    try {
        return provider->invoke(method, payloadJson);
    } catch (const std::exception& ex) {
        return std::string("{\"error\":") + escapeJsonString(ex.what()) + "}";
    } catch (...) {
        return "{\"error\":\"Capability invocation threw an unknown exception\"}";
    }
}

void FyreElementRegistry::freeze() {
    std::lock_guard lock(m_mutex);
    m_frozen.store(true, std::memory_order_release);
}

std::optional<RegisteredViewEntry> FyreElementRegistry::lookupExact(std::string_view tagName) const {
    if (m_frozen.load(std::memory_order_acquire)) {
        const auto it = m_elements.find(tagName);
        if (it == m_elements.end()) {
            return std::nullopt;
        }
        return it->second;
    }
    std::lock_guard lock(m_mutex);
    const auto it = m_elements.find(tagName);
    if (it == m_elements.end()) {
        return std::nullopt;
    }
    return it->second;
}

const RegisteredViewEntry* FyreElementRegistry::lookupExactFrozen(std::string_view tagName) const noexcept {
    if (!m_frozen.load(std::memory_order_acquire)) {
        return nullptr;
    }
    const auto it = m_elements.find(tagName);
    return (it != m_elements.end()) ? &it->second : nullptr;
}

std::optional<std::string> FyreElementRegistry::suggestTag(std::string_view tagName) const {
    const std::string lower = SafeAttributes::toLowerAscii(tagName);
    if (m_frozen.load(std::memory_order_acquire)) {
        const auto it = m_lowerCaseIndex.find(lower);
        return (it != m_lowerCaseIndex.end()) ? std::optional<std::string>(it->second) : std::nullopt;
    }
    std::lock_guard lock(m_mutex);
    const auto it = m_lowerCaseIndex.find(lower);
    if (it == m_lowerCaseIndex.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool FyreElementRegistry::hasElement(std::string_view tagName) const {
    if (m_frozen.load(std::memory_order_acquire)) {
        return m_elements.find(tagName) != m_elements.end();
    }
    std::lock_guard lock(m_mutex);
    return m_elements.find(tagName) != m_elements.end();
}

size_t FyreElementRegistry::elementCount() const {
    if (m_frozen.load(std::memory_order_acquire)) {
        return m_elements.size();
    }
    std::lock_guard lock(m_mutex);
    return m_elements.size();
}

std::unordered_map<std::string, std::vector<CustomModifierEntry>> FyreElementRegistry::customModifiersSnapshot() const {
    if (m_frozen.load(std::memory_order_acquire)) {
        return m_customModifiers;
    }
    std::lock_guard lock(m_mutex);
    return m_customModifiers;
}

const std::unordered_map<std::string, std::vector<CustomModifierEntry>>* FyreElementRegistry::customModifiersFrozen() const noexcept {
    if (!m_frozen.load(std::memory_order_acquire)) {
        return nullptr;
    }
    return &m_customModifiers;
}

std::shared_ptr<const std::unordered_set<std::string>> FyreElementRegistry::customModifierNameSet() const {
    std::lock_guard lock(m_mutex);
    return m_customModifierNames;
}

bridge::DialectManifest FyreElementRegistry::buildDialectManifest() const {
    std::lock_guard lock(m_mutex);
    bridge::DialectManifest manifest;
    manifest.dialect = std::string(kDialectName);
    manifest.contentType = std::string(kVmlMediaType);
    manifest.vssMediaType = std::string(kVssMediaType);

    manifest.elements.reserve(m_elementOrder.size());
    for (const auto& tag : m_elementOrder) {
        if (const auto it = m_elements.find(tag); it != m_elements.end()) {
            manifest.elements.push_back(it->second.spec);
        }
    }

    manifest.modifiers = ImGuiModifierParser::allBuiltInModifierNames();
    for (const auto& [name, _] : m_customModifiers) {
        if (std::find(manifest.modifiers.begin(), manifest.modifiers.end(), name) == manifest.modifiers.end()) {
            manifest.modifiers.push_back(name);
        }
    }
    std::sort(manifest.modifiers.begin(), manifest.modifiers.end());

    manifest.nativeFunctions.reserve(m_nativeFunctions.size());
    for (const auto& [name, _] : m_nativeFunctions) {
        manifest.nativeFunctions.push_back(name);
    }
    std::sort(manifest.nativeFunctions.begin(), manifest.nativeFunctions.end());

    manifest.capabilityIds.reserve(m_capabilities.size());
    for (const auto& [id, _] : m_capabilities) {
        manifest.capabilityIds.push_back(id);
    }
    std::sort(manifest.capabilityIds.begin(), manifest.capabilityIds.end());

    return manifest;
}

bridge::DialectCapabilities FyreElementRegistry::buildDialectCapabilities() const {
    const auto manifest = buildDialectManifest();
    bridge::DialectCapabilities caps;
    caps.dialect = manifest.dialect;
    caps.hasSignatureProbe = true;
    caps.supportedElements.reserve(manifest.elements.size());
    for (const auto& el : manifest.elements) {
        caps.supportedElements.push_back(el.tagName);
    }
    caps.supportedModifiers = manifest.modifiers;
    return caps;
}

bridge::SupportsProbeFn FyreElementRegistry::makeSupportsProbe() const {
    // Capture an immutable snapshot of custom modifier names so the probe is 100% lock-free!
    auto customNames = customModifierNameSet();
    return [customNames = std::move(customNames)](std::string_view stmt) -> bool {
        return ImGuiModifierParser::probeSupports(stmt, customNames.get());
    };
}

} // namespace fyre::imgui
