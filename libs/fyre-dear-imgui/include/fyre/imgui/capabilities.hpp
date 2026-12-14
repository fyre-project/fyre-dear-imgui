#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fyre::imgui {

// All 7 canonical capability IDs (SPEC.md §8.2 & fyre-tck/fixtures/capabilities/schemas.json)
namespace capability_id {
inline constexpr std::string_view kClipboard = "fyre.clipboard";
inline constexpr std::string_view kFilePicker = "fyre.filePicker";
inline constexpr std::string_view kShare = "fyre.share";
inline constexpr std::string_view kHaptics = "fyre.haptics";
// Opt-in Layer-3 IDs (NEVER registered by Layer 2):
inline constexpr std::string_view kGeolocation = "fyre.geolocation";
inline constexpr std::string_view kMotion = "fyre.motion";
inline constexpr std::string_view kNotifications = "fyre.notifications";
} // namespace capability_id

class FyreCapabilityProvider {
public:
    virtual ~FyreCapabilityProvider() = default;
    [[nodiscard]] virtual std::string id() const = 0;
    [[nodiscard]] virtual std::string invoke(std::string_view method, std::string_view payloadJson) = 0;
};

// Built-in Layer-2 privacy-safe clipboard capability (`fyre.clipboard`)
class ImGuiClipboardCapability final : public FyreCapabilityProvider {
public:
    using ReadBackendFn = std::function<std::optional<std::string>()>;
    using WriteBackendFn = std::function<bool(std::string_view)>;

    ImGuiClipboardCapability() = default;
    ImGuiClipboardCapability(ReadBackendFn reader, WriteBackendFn writer);

    [[nodiscard]] std::string id() const override { return std::string(capability_id::kClipboard); }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    [[nodiscard]] std::string readString() const;
    void writeString(std::string_view text);

private:
    mutable std::mutex m_mutex;
    mutable std::string m_fallbackText;
    ReadBackendFn m_reader;
    WriteBackendFn m_writer;
};

struct FilePickerRequest {
    std::vector<std::string> accept;
    bool multiple = false;
    std::string initialDirectory;
};

struct PickedFileEntry {
    std::string name;
    std::string uri;
    std::optional<std::string> mimeType;
    std::optional<uint64_t> size;
};

// Built-in Layer-2 user-initiated file picker capability (`fyre.filePicker`).
// Strictly user-initiated "pick" ONLY — arbitrary directory listing ("list") is forbidden.
class ImGuiFilePickerCapability final : public FyreCapabilityProvider {
public:
    using PickHandlerFn = std::function<std::vector<std::string>(const FilePickerRequest&)>;

    ImGuiFilePickerCapability() = default;
    explicit ImGuiFilePickerCapability(PickHandlerFn handler);

    [[nodiscard]] std::string id() const override { return std::string(capability_id::kFilePicker); }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setPickHandler(PickHandlerFn handler);
    [[nodiscard]] std::vector<std::string> pickFiles(const FilePickerRequest& req);

    // State for optional in-ImGui file browser modal
    [[nodiscard]] bool isModalOpen() const;
    void openModal(const FilePickerRequest& req);
    void completeModalSelection(std::vector<std::string> selectedPaths);
    void cancelModal();
    [[nodiscard]] std::vector<std::string> lastSelectedPaths() const;

private:
    mutable std::mutex m_mutex;
    PickHandlerFn m_handler;
    bool m_modalOpen = false;
    FilePickerRequest m_activeRequest;
    std::vector<std::string> m_lastSelection;
};

struct SharePayload {
    std::string title;
    std::string text;
    std::string url;
};

// Built-in Layer-2 share capability (`fyre.share`).
// Enforces strict http/https allowlist via UrlContext::Share (rejects file://, javascript:, intent://, etc.).
class ImGuiShareCapability final : public FyreCapabilityProvider {
public:
    using ShareAdapterFn = std::function<bool(const SharePayload&)>;

    ImGuiShareCapability() = default;
    explicit ImGuiShareCapability(ShareAdapterFn adapter);

    [[nodiscard]] std::string id() const override { return std::string(capability_id::kShare); }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setAdapter(ShareAdapterFn adapter);
    [[nodiscard]] bool share(const SharePayload& payload);
    [[nodiscard]] std::optional<SharePayload> lastSharedPayload() const;

private:
    mutable std::mutex m_mutex;
    ShareAdapterFn m_adapter;
    std::optional<SharePayload> m_lastShared;
};

// Optional Tier-A haptics capability (`fyre.haptics`)
class ImGuiHapticsCapability final : public FyreCapabilityProvider {
public:
    using TriggerAdapterFn = std::function<bool(std::string_view style)>;

    ImGuiHapticsCapability() = default;
    explicit ImGuiHapticsCapability(TriggerAdapterFn adapter);

    [[nodiscard]] std::string id() const override { return std::string(capability_id::kHaptics); }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setAdapter(TriggerAdapterFn adapter);

private:
    mutable std::mutex m_mutex;
    TriggerAdapterFn m_adapter;
};

// Pluggable Authenticated Resource Fetchers (SPEC.md §8.2)
struct FetchedResource {
    std::vector<uint8_t> data;
    std::optional<std::string> mimeType;
    std::optional<int> statusCode;
    std::optional<std::string> eTag;
};

class FyreImageResourceFetcher {
public:
    virtual ~FyreImageResourceFetcher() = default;
    [[nodiscard]] virtual std::optional<FetchedResource> fetchImageData(
        std::string_view url,
        size_t maxBytes) = 0;
};

class FyreFontResourceFetcher {
public:
    virtual ~FyreFontResourceFetcher() = default;
    [[nodiscard]] virtual std::optional<FetchedResource> fetchFontData(
        std::string_view url,
        size_t maxBytes) = 0;
};

} // namespace fyre::imgui
