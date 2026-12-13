#include "fyre/bridge/engine_host.hpp"

#include "crane_mock.h"
#include "fyre/bridge/wire_codec.hpp"

#include <cstring>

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

std::string_view fromCraneBytes(crane_bytes_t b) noexcept {
    if (b.ptr == nullptr || b.len == 0) {
        return {};
    }
    return {reinterpret_cast<const char*>(b.ptr), b.len};
}

crane_owned_bytes_t allocOwnedString(const std::string& s) {
    if (s.empty()) {
        return {nullptr, 0};
    }
    crane_owned_bytes_t out = crane_alloc_bytes(s.size());
    if (out.ptr != nullptr) {
        std::memcpy(out.ptr, s.data(), s.size());
    }
    return out;
}

struct DynamicRouteCtx {
    DynamicRouteFn fn;
};

struct SupportsProbeCtx {
    SupportsProbeFn fn;
};

void destroyDynamicRouteCtx(void* ctx) {
    delete static_cast<DynamicRouteCtx*>(ctx);
}

void destroySupportsProbeCtx(void* ctx) {
    delete static_cast<SupportsProbeCtx*>(ctx);
}

crane_owned_bytes_t dynamicRouteTrampoline(
    void* ctx,
    crane_bytes_t url,
    crane_bytes_t acceptHeader,
    crane_bytes_t parsedProfileWire) {
    if (ctx == nullptr) {
        return {nullptr, 0};
    }
    const auto* holder = static_cast<const DynamicRouteCtx*>(ctx);
    if (!holder->fn) {
        return {nullptr, 0};
    }
    ClientProfile profile;
    if (parsedProfileWire.ptr != nullptr && parsedProfileWire.len > 0) {
        WireDecoder dec(parsedProfileWire.ptr, parsedProfileWire.len);
        (void)dec.readClientProfile(profile);
    }
    const std::string vml = holder->fn(fromCraneBytes(url), fromCraneBytes(acceptHeader), profile);
    return allocOwnedString(vml);
}

bool supportsProbeTrampoline(void* ctx, crane_bytes_t stmt) {
    if (ctx == nullptr) {
        return false;
    }
    const auto* holder = static_cast<const SupportsProbeCtx*>(ctx);
    return holder->fn ? holder->fn(fromCraneBytes(stmt)) : false;
}

} // namespace

struct CraneMockHostBase::Trampoline {
    static void onEvent(void* ctx, uint32_t kind, crane_tab_id tabId, crane_bytes_t payload) {
        if (ctx != nullptr) {
            static_cast<CraneMockHostBase*>(ctx)->handleEvent(kind, tabId, payload.ptr, payload.len);
        }
    }

    static crane_owned_bytes_t onCapability(
        void* ctx,
        crane_bytes_t capId,
        crane_bytes_t method,
        crane_bytes_t payloadJson) {
        if (ctx == nullptr) {
            return {nullptr, 0};
        }
        const std::string res = static_cast<CraneMockHostBase*>(ctx)->handleCapabilityInvoke(
            fromCraneBytes(capId),
            fromCraneBytes(method),
            fromCraneBytes(payloadJson));
        return allocOwnedString(res);
    }

    static crane_owned_bytes_t onNativeFunction(
        void* ctx,
        crane_tab_id tabId,
        crane_node_id nodeId,
        crane_bytes_t fnName,
        crane_bytes_t argJson) {
        if (ctx == nullptr) {
            return {nullptr, 0};
        }
        const std::string res = static_cast<CraneMockHostBase*>(ctx)->handleNativeFunctionInvoke(
            tabId,
            nodeId,
            fromCraneBytes(fnName),
            fromCraneBytes(argJson));
        return allocOwnedString(res);
    }

    static void onInputHook(void* ctx, crane_tab_id tabId, crane_bytes_t inputWire) {
        if (ctx != nullptr) {
            static_cast<CraneMockHostBase*>(ctx)->handleInputHook(tabId, inputWire.ptr, inputWire.len);
        }
    }

    static void onDialogHook(void* ctx, uint64_t requestId, crane_bytes_t respWire) {
        if (ctx != nullptr) {
            static_cast<CraneMockHostBase*>(ctx)->handleDialogHook(requestId, respWire.ptr, respWire.len);
        }
    }

    static void onProfileHook(void* ctx, crane_bytes_t profileWire) {
        if (ctx != nullptr) {
            static_cast<CraneMockHostBase*>(ctx)->handleProfileHook(profileWire.ptr, profileWire.len);
        }
    }
};

CraneMockHostBase::CraneMockHostBase(uint32_t mode, std::string_view dialect) {
    crane_mock_host_options_t opts{};
    opts.struct_size = sizeof(crane_mock_host_options_t);
    opts.mode = mode;
    opts.dialect = toCraneBytes(dialect);
    opts.on_event = &Trampoline::onEvent;
    opts.event_ctx = this;

    m_host = crane_mock_host_create(&opts);
    if (m_host != nullptr) {
        crane_mock_host_set_capability_hook(m_host, &Trampoline::onCapability, this, nullptr);
        crane_mock_host_set_native_function_hook(m_host, &Trampoline::onNativeFunction, this, nullptr);
    }
}

CraneMockHostBase::~CraneMockHostBase() {
    if (m_host != nullptr) {
        crane_mock_host_set_delegate(m_host, nullptr, nullptr);
        crane_mock_host_set_capability_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_set_native_function_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_set_input_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_set_dialog_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_set_profile_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_stop_devtools(m_host);
        crane_mock_host_shutdown(m_host);
        crane_mock_host_destroy(m_host);
        m_host = nullptr;
    }
}

void CraneMockHostBase::handleEvent(uint32_t kind, TabId tabId, const uint8_t* ptr, size_t len) {
    FyreEngineHostDelegate* delegate = nullptr;
    {
        std::lock_guard lock(m_callbackMutex);
        delegate = m_delegate;
    }
    if (delegate == nullptr) {
        return;
    }

    WireDecoder dec(ptr, len);
    switch (kind) {
    case CRANE_EVENT_RENDER_COMMIT: {
        RenderCommit commit;
        if (dec.readRenderCommit(commit)) {
            delegate->onRenderCommit(commit);
        }
        break;
    }
    case CRANE_EVENT_NAVIGATION: {
        NavigationEvent ev;
        if (dec.readNavigationEvent(ev)) {
            delegate->onNavigationEvent(ev);
        }
        break;
    }
    case CRANE_EVENT_DIALOG_REQUEST: {
        DialogRequest req;
        if (dec.readDialogRequest(req)) {
            delegate->onDialogRequest(req);
        }
        break;
    }
    case CRANE_EVENT_CONSOLE: {
        ConsoleMessage msg;
        if (dec.readConsoleMessage(msg)) {
            delegate->onConsoleMessage(msg);
        }
        break;
    }
    case CRANE_EVENT_NAVIGATION_FAILURE: {
        NavigationFailure fail;
        if (dec.readNavigationFailure(fail)) {
            delegate->onNavigationFailure(fail);
        }
        break;
    }
    case CRANE_EVENT_CONNECTION_STATE: {
        ConnectionState st;
        if (dec.readConnectionState(st)) {
            delegate->onConnectionStateChanged(tabId, st);
        }
        break;
    }
    case CRANE_EVENT_FONT_FACE: {
        FontFacePayload ff;
        if (dec.readFontFacePayload(ff)) {
            delegate->onFontFace(tabId, ff);
        }
        break;
    }
    default:
        break;
    }
}

std::string CraneMockHostBase::handleCapabilityInvoke(
    std::string_view capId,
    std::string_view method,
    std::string_view payload) {
    CapabilityInvokeFn hook;
    {
        std::lock_guard lock(m_callbackMutex);
        hook = m_capabilityHook;
    }
    return hook ? hook(capId, method, payload) : std::string{};
}

std::string CraneMockHostBase::handleNativeFunctionInvoke(
    TabId tabId,
    NodeId nodeId,
    std::string_view fnName,
    std::string_view argJson) {
    NativeFunctionInvokeFn hook;
    {
        std::lock_guard lock(m_callbackMutex);
        hook = m_nativeFunctionHook;
    }
    return hook ? hook(tabId, nodeId, fnName, argJson) : std::string{};
}

void CraneMockHostBase::handleInputHook(TabId tabId, const uint8_t* ptr, size_t len) {
    InputHookFn hook;
    {
        std::lock_guard lock(m_callbackMutex);
        hook = m_inputHook;
    }
    if (!hook) {
        return;
    }
    WireDecoder dec(ptr, len);
    InputEvent ev;
    if (dec.readInputEvent(ev)) {
        hook(tabId, ev);
    }
}

void CraneMockHostBase::handleDialogHook(uint64_t requestId, const uint8_t* ptr, size_t len) {
    DialogHookFn hook;
    {
        std::lock_guard lock(m_callbackMutex);
        hook = m_dialogHook;
    }
    if (!hook) {
        return;
    }
    WireDecoder dec(ptr, len);
    DialogResponse resp;
    if (dec.readDialogResponse(resp)) {
        hook(requestId, resp);
    }
}

void CraneMockHostBase::handleProfileHook(const uint8_t* ptr, size_t len) {
    ProfileHookFn hook;
    {
        std::lock_guard lock(m_callbackMutex);
        hook = m_profileHook;
    }
    if (!hook) {
        return;
    }
    WireDecoder dec(ptr, len);
    ClientProfile prof;
    if (dec.readClientProfile(prof)) {
        hook(prof);
    }
}

Status CraneMockHostBase::start() {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_start(m_host));
}

void CraneMockHostBase::shutdown() {
    if (m_host != nullptr) {
        crane_mock_host_stop_devtools(m_host);
        crane_mock_host_shutdown(m_host);
    }
    std::lock_guard lock(m_geometryMutex);
    m_geometries.clear();
}

void CraneMockHostBase::setDelegate(FyreEngineHostDelegate* delegate) {
    std::lock_guard lock(m_callbackMutex);
    m_delegate = delegate;
}

Status CraneMockHostBase::createTab(std::string_view initialUrl, TabId& outTabId) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    crane_tab_id tid = 0;
    const Status st = static_cast<Status>(crane_mock_host_create_tab(m_host, toCraneBytes(initialUrl), &tid));
    if (st == Status::Ok) {
        outTabId = tid;
        std::lock_guard lock(m_geometryMutex);
        if (m_geometries.find(tid) == m_geometries.end()) {
            m_geometries.emplace(tid, std::make_shared<GeometrySnapshot>());
        }
    }
    return st;
}

void CraneMockHostBase::closeTab(TabId tabId) {
    if (m_host != nullptr) {
        crane_mock_host_close_tab(m_host, tabId);
    }
    std::lock_guard lock(m_geometryMutex);
    m_geometries.erase(tabId);
}

void CraneMockHostBase::navigate(TabId tabId, std::string_view url) {
    if (m_host != nullptr) {
        crane_mock_host_navigate(m_host, tabId, toCraneBytes(url));
    }
}

void CraneMockHostBase::reload(TabId tabId) {
    if (m_host != nullptr) {
        crane_mock_host_reload(m_host, tabId);
    }
}

void CraneMockHostBase::goHistory(TabId tabId, int64_t delta) {
    if (m_host != nullptr) {
        crane_mock_host_go_history(m_host, tabId, delta);
    }
}

void CraneMockHostBase::requestResync(TabId tabId) {
    if (m_host != nullptr) {
        crane_mock_host_request_resync(m_host, tabId);
    }
}

void CraneMockHostBase::dispatchInput(TabId tabId, const InputEvent& event) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeInputEvent(event);
    crane_mock_host_dispatch_input(m_host, tabId, toCraneBytes(enc.span()));
}

void CraneMockHostBase::respondDialog(uint64_t requestId, const DialogResponse& response) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeDialogResponse(response);
    crane_mock_host_respond_dialog(m_host, requestId, toCraneBytes(enc.span()));
}

void CraneMockHostBase::setClientProfile(const ClientProfile& profile) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeClientProfile(profile);
    crane_mock_host_set_client_profile(m_host, toCraneBytes(enc.span()));
}

void CraneMockHostBase::setDialectCapabilities(const DialectCapabilities& caps, SupportsProbeFn probe) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeDialectCapabilities(caps);
    if (probe) {
        auto* ctx = new SupportsProbeCtx{std::move(probe)};
        crane_mock_host_set_dialect_capabilities(
            m_host,
            toCraneBytes(enc.span()),
            &supportsProbeTrampoline,
            ctx,
            &destroySupportsProbeCtx);
    } else {
        crane_mock_host_set_dialect_capabilities(m_host, toCraneBytes(enc.span()), nullptr, nullptr, nullptr);
    }
}

Status CraneMockHostBase::registerDialectManifest(const DialectManifest& manifest) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    WireEncoder enc;
    enc.writeDialectManifest(manifest);
    return registerDialectManifestRaw(enc.span());
}

Status CraneMockHostBase::registerDialectManifestRaw(std::span<const uint8_t> wireBytes) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(
        crane_mock_host_register_dialect_manifest(m_host, toCraneBytes(wireBytes)));
}

void CraneMockHostBase::setNetworkReachability(const ReachabilityState& state) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeReachabilityState(state);
    crane_mock_host_set_network_reachability(m_host, toCraneBytes(enc.span()));
}

void CraneMockHostBase::setVisibility(TabId tabId, bool visible) {
    if (m_host != nullptr) {
        crane_mock_host_set_visibility(m_host, tabId, visible);
    }
}

void CraneMockHostBase::setViewport(TabId tabId, const ViewportMetrics& metrics) {
    if (m_host == nullptr) {
        return;
    }
    const crane_viewport_metrics_t raw{
        metrics.width,
        metrics.height,
        metrics.scaleFactor,
        metrics.refreshRateHz,
    };
    crane_mock_host_set_viewport(m_host, tabId, raw);
    if (auto geom = geometrySnapshot(tabId)) {
        geom->updateViewport(metrics);
    }
}

void CraneMockHostBase::setCssEnv(TabId tabId, const CssEnv& env) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeCssEnv(env);
    crane_mock_host_set_css_env(m_host, tabId, toCraneBytes(enc.span()));
}

void CraneMockHostBase::setPreferences(const UserPreferences& prefs) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeUserPreferences(prefs);
    crane_mock_host_set_preferences(m_host, toCraneBytes(enc.span()));
}

void CraneMockHostBase::notifyLayoutUpdated(TabId tabId) {
    if (m_host != nullptr) {
        crane_mock_host_notify_layout_updated(m_host, tabId);
    }
}

void CraneMockHostBase::notifyMemoryPressure(uint8_t level) {
    if (m_host != nullptr) {
        crane_mock_host_notify_memory_pressure(m_host, level);
    }
}

void CraneMockHostBase::flushStorage() {
    if (m_host != nullptr) {
        crane_mock_host_flush_storage(m_host);
    }
}

void CraneMockHostBase::registerCapabilityId(std::string_view capabilityId) {
    if (m_host != nullptr) {
        crane_mock_host_register_capability_id(m_host, toCraneBytes(capabilityId));
    }
}

void CraneMockHostBase::unregisterCapabilityId(std::string_view capabilityId) {
    if (m_host != nullptr) {
        crane_mock_host_unregister_capability_id(m_host, toCraneBytes(capabilityId));
    }
}

void CraneMockHostBase::setCapabilityHook(CapabilityInvokeFn hook) {
    std::lock_guard lock(m_callbackMutex);
    m_capabilityHook = std::move(hook);
}

Status CraneMockHostBase::invokeCapability(
    std::string_view capabilityId,
    std::string_view method,
    std::string_view payloadJson,
    std::string& outResultJson) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    OwnedBytes out;
    const Status st = static_cast<Status>(crane_mock_host_invoke_capability(
        m_host,
        toCraneBytes(capabilityId),
        toCraneBytes(method),
        toCraneBytes(payloadJson),
        out.out()));
    if (st == Status::Ok) {
        outResultJson = out.toString();
    }
    return st;
}

void CraneMockHostBase::setNativeFunctionHook(NativeFunctionInvokeFn hook) {
    std::lock_guard lock(m_callbackMutex);
    m_nativeFunctionHook = std::move(hook);
}

Status CraneMockHostBase::invokeNativeFunction(
    TabId tabId,
    NodeId nodeId,
    std::string_view functionName,
    std::string_view argumentJson,
    std::string& outResultJson) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    OwnedBytes out;
    const Status st = static_cast<Status>(crane_mock_host_invoke_native_function(
        m_host,
        tabId,
        nodeId,
        toCraneBytes(functionName),
        toCraneBytes(argumentJson),
        out.out()));
    if (st == Status::Ok) {
        outResultJson = out.toString();
    }
    return st;
}

Status CraneMockHostBase::startDevTools(const DevToolsOptions& options, DevToolsInfo& outInfo) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    WireEncoder enc;
    enc.writeDevToolsOptions(options);
    OwnedBytes infoWire;
    const Status st = static_cast<Status>(
        crane_mock_host_start_devtools(m_host, toCraneBytes(enc.span()), infoWire.out()));
    if (st != Status::Ok) {
        return st;
    }
    WireDecoder dec(infoWire.span());
    if (!dec.readDevToolsInfo(outInfo)) {
        return Status::ParseFailed;
    }
    return Status::Ok;
}

void CraneMockHostBase::stopDevTools() {
    if (m_host != nullptr) {
        crane_mock_host_stop_devtools(m_host);
    }
}

std::shared_ptr<GeometrySnapshot> CraneMockHostBase::geometrySnapshot(TabId tabId) {
    std::lock_guard lock(m_geometryMutex);
    auto it = m_geometries.find(tabId);
    if (it != m_geometries.end()) {
        return it->second;
    }
    auto geom = std::make_shared<GeometrySnapshot>();
    m_geometries.emplace(tabId, geom);
    return geom;
}

Status CraneMockHostBase::registerRoute(std::string_view pathOrUrl, std::string_view vml, bool offlineCached) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_register_route(
        m_host,
        toCraneBytes(pathOrUrl),
        toCraneBytes(vml),
        offlineCached));
}

Status CraneMockHostBase::registerDynamicRoute(
    std::string_view pathOrUrl,
    DynamicRouteFn handler,
    bool offlineCached) {
    if (m_host == nullptr || !handler) {
        return Status::InvalidArgument;
    }
    auto* ctx = new DynamicRouteCtx{std::move(handler)};
    return static_cast<Status>(crane_mock_host_register_dynamic_route(
        m_host,
        toCraneBytes(pathOrUrl),
        &dynamicRouteTrampoline,
        ctx,
        &destroyDynamicRouteCtx,
        offlineCached));
}

Status CraneMockHostBase::registerFailingRoute(
    std::string_view pathOrUrl,
    std::optional<int32_t> statusCode,
    std::string_view message,
    bool isOffline) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_register_failing_route(
        m_host,
        toCraneBytes(pathOrUrl),
        statusCode.has_value(),
        statusCode.value_or(0),
        toCraneBytes(message),
        isOffline));
}

Status CraneMockHostBase::registerStylesheet(
    std::string_view pathOrUrl,
    std::string_view contentType,
    std::string_view body,
    bool offlineCached) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_register_stylesheet(
        m_host,
        toCraneBytes(pathOrUrl),
        toCraneBytes(contentType),
        toCraneBytes(body),
        offlineCached));
}

Status CraneMockHostBase::registerFailingStylesheet(
    std::string_view pathOrUrl,
    int32_t statusCode,
    std::string_view message) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_register_failing_stylesheet(
        m_host,
        toCraneBytes(pathOrUrl),
        statusCode,
        toCraneBytes(message)));
}

void CraneMockHostBase::unregisterStylesheet(std::string_view pathOrUrl) {
    if (m_host != nullptr) {
        crane_mock_host_unregister_stylesheet(m_host, toCraneBytes(pathOrUrl));
    }
}

void CraneMockHostBase::setInputHook(InputHookFn hook) {
    const bool hasHook = static_cast<bool>(hook);
    {
        std::lock_guard lock(m_callbackMutex);
        m_inputHook = std::move(hook);
    }
    if (m_host != nullptr) {
        crane_mock_host_set_input_hook(
            m_host,
            hasHook ? &Trampoline::onInputHook : nullptr,
            hasHook ? this : nullptr,
            nullptr);
    }
}

void CraneMockHostBase::setDialogHook(DialogHookFn hook) {
    const bool hasHook = static_cast<bool>(hook);
    {
        std::lock_guard lock(m_callbackMutex);
        m_dialogHook = std::move(hook);
    }
    if (m_host != nullptr) {
        crane_mock_host_set_dialog_hook(
            m_host,
            hasHook ? &Trampoline::onDialogHook : nullptr,
            hasHook ? this : nullptr,
            nullptr);
    }
}

void CraneMockHostBase::setProfileHook(ProfileHookFn hook) {
    const bool hasHook = static_cast<bool>(hook);
    {
        std::lock_guard lock(m_callbackMutex);
        m_profileHook = std::move(hook);
    }
    if (m_host != nullptr) {
        crane_mock_host_set_profile_hook(
            m_host,
            hasHook ? &Trampoline::onProfileHook : nullptr,
            hasHook ? this : nullptr,
            nullptr);
    }
}

void CraneMockHostBase::setSimulatedOffline(bool offline) {
    if (m_host != nullptr) {
        crane_mock_host_set_simulated_offline(m_host, offline);
    }
}

bool CraneMockHostBase::isSimulatedOffline() const {
    return m_host != nullptr && crane_mock_host_is_simulated_offline(m_host);
}

Status CraneMockHostBase::loadVml(
    TabId tabId,
    std::string_view url,
    std::string_view vml,
    std::optional<RenderCommit>* outCommit) {
    return loadVmlEx(tabId, url, vml, PresentationHint::None, outCommit);
}

Status CraneMockHostBase::loadVmlEx(
    TabId tabId,
    std::string_view url,
    std::string_view vml,
    PresentationHint hint,
    std::optional<RenderCommit>* outCommit) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    OwnedBytes commitWire;
    const Status st = static_cast<Status>(crane_mock_host_load_vml_ex(
        m_host,
        tabId,
        toCraneBytes(url),
        toCraneBytes(vml),
        static_cast<uint8_t>(hint),
        outCommit != nullptr ? commitWire.out() : nullptr));
    if (st == Status::Ok && outCommit != nullptr && !commitWire.span().empty()) {
        WireDecoder dec(commitWire.span());
        RenderCommit parsed;
        if (dec.readRenderCommit(parsed)) {
            *outCommit = std::move(parsed);
        }
    }
    return st;
}

Status CraneMockHostBase::allocateNodeIds(TabId tabId, uint64_t count, NodeId& outBaseId) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    crane_node_id base = 0;
    const Status st = static_cast<Status>(crane_mock_host_allocate_node_ids(m_host, tabId, count, &base));
    if (st == Status::Ok) {
        outBaseId = base;
    }
    return st;
}

Status CraneMockHostBase::emitOps(
    TabId tabId,
    const std::vector<RenderOp>& ops,
    std::optional<uint64_t> explicitSequence,
    std::optional<RenderCommit>* outCommit) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    WireEncoder enc;
    if (!enc.writeRenderOpList(ops)) {
        return Status::InvalidArgument;
    }
    OwnedBytes commitWire;
    const Status st = static_cast<Status>(crane_mock_host_emit_ops(
        m_host,
        tabId,
        toCraneBytes(enc.span()),
        explicitSequence.has_value(),
        explicitSequence.value_or(0),
        outCommit != nullptr ? commitWire.out() : nullptr));
    if (st == Status::Ok && outCommit != nullptr && !commitWire.span().empty()) {
        WireDecoder dec(commitWire.span());
        RenderCommit parsed;
        if (dec.readRenderCommit(parsed)) {
            *outCommit = std::move(parsed);
        }
    }
    return st;
}

void CraneMockHostBase::emitCommit(const RenderCommit& commit) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    if (enc.writeRenderCommit(commit)) {
        crane_mock_host_emit_commit(m_host, toCraneBytes(enc.span()));
    }
}

void CraneMockHostBase::emitNavigation(const NavigationEvent& event) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeNavigationEvent(event);
    crane_mock_host_emit_navigation(m_host, toCraneBytes(enc.span()));
}

void CraneMockHostBase::emitNavigationFailure(TabId tabId, const NavigationFailure& failure) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeNavigationFailure(failure);
    crane_mock_host_emit_navigation_failure(m_host, tabId, toCraneBytes(enc.span()));
}

void CraneMockHostBase::emitDialog(const DialogRequest& request) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeDialogRequest(request);
    crane_mock_host_emit_dialog(m_host, toCraneBytes(enc.span()));
}

void CraneMockHostBase::emitConsole(ConsoleLevel level, std::string_view message) {
    if (m_host != nullptr) {
        crane_mock_host_emit_console(m_host, static_cast<uint8_t>(level), toCraneBytes(message));
    }
}

void CraneMockHostBase::emitFontFace(const FontFacePayload& fontFace) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeFontFacePayload(fontFace);
    crane_mock_host_emit_font_face(m_host, toCraneBytes(enc.span()));
}

void CraneMockHostBase::simulateConnectionState(TabId tabId, const ConnectionState& state) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeConnectionState(state);
    crane_mock_host_simulate_connection_state(m_host, tabId, toCraneBytes(enc.span()));
}

// ============================================================================
// State Introspection Queries (All 15 CRANE_QUERY_*)
// ============================================================================

std::optional<HostQuerySummary> CraneMockHostBase::querySummary() const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_SUMMARY, 0, wire.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    WireDecoder dec(wire.span());
    HostQuerySummary out;
    return dec.readHostQuerySummary(out) ? std::optional<HostQuerySummary>(out) : std::nullopt;
}

std::vector<TabId> CraneMockHostBase::queryOpenTabs() const {
    std::vector<TabId> tabs;
    if (m_host == nullptr) {
        return tabs;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_OPEN_TABS, 0, wire.out()) != CRANE_MOCK_OK) {
        return tabs;
    }
    WireDecoder dec(wire.span());
    uint32_t count = 0;
    if (!dec.readU32(count) || count > kMaxWireListItems) {
        return tabs;
    }
    tabs.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t tid = 0;
        if (!dec.readU64(tid)) {
            break;
        }
        tabs.push_back(tid);
    }
    return tabs;
}

std::optional<SubtreeNode> CraneMockHostBase::queryTabTree(TabId tabId) const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_TAB_TREE, tabId, wire.out()) != CRANE_MOCK_OK
        || wire.span().empty()) {
        return std::nullopt;
    }
    WireDecoder dec(wire.span());
    SubtreeNode root;
    return dec.readSubtreeNode(root) ? std::optional<SubtreeNode>(std::move(root)) : std::nullopt;
}

std::optional<TabHistory> CraneMockHostBase::queryTabHistory(TabId tabId) const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_TAB_HISTORY, tabId, wire.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    WireDecoder dec(wire.span());
    TabHistory hist;
    return dec.readTabHistory(hist) ? std::optional<TabHistory>(std::move(hist)) : std::nullopt;
}

std::string CraneMockHostBase::queryLastAcceptHeader(TabId tabId) const {
    if (m_host == nullptr) {
        return {};
    }
    OwnedBytes raw;
    if (crane_mock_host_query(m_host, CRANE_QUERY_LAST_ACCEPT_HEADER, tabId, raw.out()) != CRANE_MOCK_OK) {
        return {};
    }
    return raw.toString();
}

std::vector<RecordedInput> CraneMockHostBase::queryRecordedInputs() const {
    std::vector<RecordedInput> out;
    if (m_host == nullptr) {
        return out;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_RECORDED_INPUTS, 0, wire.out()) != CRANE_MOCK_OK) {
        return out;
    }
    WireDecoder dec(wire.span());
    uint32_t count = 0;
    if (!dec.readU32(count) || count > kMaxWireListItems) {
        return out;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        RecordedInput item;
        if (!dec.readU64(item.tabId) || !dec.readInputEvent(item.event)) {
            break;
        }
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<RecordedNavigation> CraneMockHostBase::queryRecordedNavs() const {
    std::vector<RecordedNavigation> out;
    if (m_host == nullptr) {
        return out;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_RECORDED_NAVS, 0, wire.out()) != CRANE_MOCK_OK) {
        return out;
    }
    WireDecoder dec(wire.span());
    uint32_t count = 0;
    if (!dec.readU32(count) || count > kMaxWireListItems) {
        return out;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        RecordedNavigation item;
        uint8_t tag = 0;
        if (!dec.readU64(item.tabId) || !dec.readU8(tag) || tag > 2u) {
            break;
        }
        item.kind = static_cast<RecordedNavActionKind>(tag);
        if (item.kind == RecordedNavActionKind::Navigate && !dec.readStr(item.url)) {
            break;
        }
        if (item.kind == RecordedNavActionKind::GoHistory && !dec.readI64(item.historyDelta)) {
            break;
        }
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<RecordedDialog> CraneMockHostBase::queryRecordedDialogs() const {
    std::vector<RecordedDialog> out;
    if (m_host == nullptr) {
        return out;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_RECORDED_DIALOGS, 0, wire.out()) != CRANE_MOCK_OK) {
        return out;
    }
    WireDecoder dec(wire.span());
    uint32_t count = 0;
    if (!dec.readU32(count) || count > kMaxWireListItems) {
        return out;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        RecordedDialog item;
        if (!dec.readU64(item.requestId) || !dec.readDialogResponse(item.response)) {
            break;
        }
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<ClientProfile> CraneMockHostBase::queryRecordedProfiles() const {
    std::vector<ClientProfile> out;
    if (m_host == nullptr) {
        return out;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_RECORDED_PROFILES, 0, wire.out()) != CRANE_MOCK_OK) {
        return out;
    }
    WireDecoder dec(wire.span());
    uint32_t count = 0;
    if (!dec.readU32(count) || count > kMaxWireListItems) {
        return out;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        ClientProfile p;
        if (!dec.readClientProfile(p)) {
            break;
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<ReachabilityState> CraneMockHostBase::queryRecordedReachability() const {
    std::vector<ReachabilityState> out;
    if (m_host == nullptr) {
        return out;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_RECORDED_REACHABILITY, 0, wire.out()) != CRANE_MOCK_OK) {
        return out;
    }
    WireDecoder dec(wire.span());
    uint32_t count = 0;
    if (!dec.readU32(count) || count > kMaxWireListItems) {
        return out;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        ReachabilityState r;
        if (!dec.readReachabilityState(r)) {
            break;
        }
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<UserPreferences> CraneMockHostBase::queryRecordedPreferences() const {
    std::vector<UserPreferences> out;
    if (m_host == nullptr) {
        return out;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_RECORDED_PREFS, 0, wire.out()) != CRANE_MOCK_OK) {
        return out;
    }
    WireDecoder dec(wire.span());
    uint32_t count = 0;
    if (!dec.readU32(count) || count > kMaxWireListItems) {
        return out;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        UserPreferences p;
        if (!dec.readUserPreferences(p)) {
            break;
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<uint8_t> CraneMockHostBase::queryRecordedMemoryPressure() const {
    std::vector<uint8_t> out;
    if (m_host == nullptr) {
        return out;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_RECORDED_MEMORY, 0, wire.out()) != CRANE_MOCK_OK) {
        return out;
    }
    WireDecoder dec(wire.span());
    uint32_t count = 0;
    if (!dec.readU32(count) || count > kMaxWireListItems) {
        return out;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t lvl = 0;
        if (!dec.readU8(lvl)) {
            break;
        }
        out.push_back(lvl);
    }
    return out;
}

std::vector<std::string> CraneMockHostBase::queryCapabilityIds() const {
    std::vector<std::string> out;
    if (m_host == nullptr) {
        return out;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_CAPABILITY_IDS, 0, wire.out()) != CRANE_MOCK_OK) {
        return out;
    }
    WireDecoder dec(wire.span());
    (void)dec.readStrList(out);
    return out;
}

std::optional<DialectManifest> CraneMockHostBase::queryDialectManifest() const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_DIALECT_MANIFEST, 0, wire.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    WireDecoder dec(wire.span());
    DialectManifest manifest;
    return dec.readDialectManifest(manifest) ? std::optional<DialectManifest>(std::move(manifest)) : std::nullopt;
}

std::optional<DevToolsInfo> CraneMockHostBase::queryDevToolsInfo() const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    OwnedBytes wire;
    if (crane_mock_host_query(m_host, CRANE_QUERY_DEVTOOLS_INFO, 0, wire.out()) != CRANE_MOCK_OK) {
        return std::nullopt;
    }
    WireDecoder dec(wire.span());
    DevToolsInfo info;
    return dec.readDevToolsInfo(info) ? std::optional<DevToolsInfo>(std::move(info)) : std::nullopt;
}

LocalVmlMockHost::LocalVmlMockHost(std::string_view dialect)
    : CraneMockHostBase(CRANE_HOST_MODE_LOCAL_VML, dialect) {}

ProgrammaticMockHost::ProgrammaticMockHost(std::string_view dialect)
    : CraneMockHostBase(CRANE_HOST_MODE_PROGRAMMATIC, dialect) {}

} // namespace fyre::bridge
