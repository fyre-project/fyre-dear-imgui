<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-light.svg" />
    <img alt="fyre" src="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-dark.svg" height="64" />
  </picture>
</p>

# Fyre Dear ImGui

Spec-conformant **Dear ImGui (`v1.93.1-docking`)** native immediate-mode C++20 client and 16-route interactive showcase for **Fyre** (`text/dear-imgui+vml` & `text/dear-imgui+vss`), built for desktop tools, game editors, creative studios, HUDs, and pure headless software-rasterized CI pipelines.

---

## Highlights

- **100% Normalized `dear-imgui` Dialect**: `<!doctype dear-imgui+vml>`, `text/dear-imgui+vml` (with legacy `application/dear-imgui+vml` parse alias), `text/dear-imgui+vss`, and shared `text/vss` token sheets.
- **Immediate-Mode Tree-Walk Renderer over `FyreNodeStore`**: Walks `FyreNodeStore` every `ImGui::NewFrame()` with unique `PushID(nodeId)` isolation, 70+ authentic PascalCase Dear ImGui elements (`Window`, `Child`, `VStack`, `HStack`, `ZStack`, `Card`, `Grid`, `TabBar`, `Table`, `CollapsingHeader`, `TreeNode`, `InputText`, `Slider`, `DragFloat`, `ColorPicker`, `PlotLines`, `PlotHistogram`, `Sparkline`, `Canvas`, `AsyncImage`, `FontFace`, …), and live per-frame `ImGui::GetItemRectMin/Max()` → `GeometrySnapshot` backchannel.
- **Dual Backends (SDL2 + OpenGL 3 & Headless Software Rasterizer)**: Runs interactively in a native HiDPI SDL2/OpenGL3 window with docking AND headlessly via our zero-GPU `ImDrawData` → RGBA32 → PNG software rasterizer (`--headless-frames`, `--screenshot`).
- **Immutable Boot-Time `DialectManifest` & `crane-mock` `v0.2.0`**: Delegates VML 2.0 parsing/serialization, VSS 1.0 Core cascade, RFC 9110 `Accept`, and mock host execution to `third_party/crane-mock` (`FYRE_WIRE_V1`, iterative 2,000-depth stack safety, DAG rejection).
- **Strict Privacy Isolation & Release Hardening**: Opt-in Layer-3 modules (`fyre-location`, `fyre-motion`, `fyre-notifications`) are never linked by Layer 2, Showcase, or `Example/FyreStarter`. Debug-only DevTools/MCP and inspection overlays (`FyreDiagnosticsOverlay`, `FyreNodeHighlightOverlay`) are strictly stripped under `NDEBUG`.
- **Zero Warnings**: Builds cleanly in C++20 under `-Wall -Wextra -Wpedantic` across Debug, Release, and `Example/FyreStarter`.

---

## Four-Layer Architecture

```text
fyre-dear-imgui/
├── third_party/crane-mock/       # Vendored crane-mock v0.2.0 C ABI + static libs
├── libs/
│   ├── fyre-bridge/              # Layer 1: Thin C++20 FYRE_WIRE_V1 codec & CraneMockHost wrapper
│   ├── fyre-dear-imgui/          # Layer 2: FyreEngine, Store, Registry, ModifierParser, Renderer, HeadlessRasterizer
│   ├── fyre-location/            # Layer 3 (Opt-In): fyre.geolocation (NEVER linked by Layer 2)
│   ├── fyre-motion/              # Layer 3 (Opt-In): fyre.motion (NEVER linked by Layer 2)
│   ├── fyre-notifications/       # Layer 3 (Opt-In): fyre.notifications (NEVER linked by Layer 2)
│   └── fyre-showcase-kit/        # Layer 4: 16 canonical routes, VSS stylesheets & 3-tab Source Inspector
├── app/                          # Layer 4: fyre_showcase (SDL2+OpenGL3 + headless PNG screenshot CLI)
├── Example/FyreStarter/          # Layer 4: Minimal standalone starter linking Layer 2 only
└── scripts/                      # sync-crane-mock.sh, run-showcase.sh, benchmark.sh
```

### Content Negotiation (`Accept`)

```http
Accept: text/dear-imgui+vml; target=desktop; input=pointer; scale=1; width=1280; height=800; color-scheme=dark; contrast=standard; reduced-motion=false; locale=en-US; dir=ltr; os=macos-15.0; docking=true; dpi=96
```

---

## 16-Route Canonical Showcase

| # | Route | Screen | Highlights |
| :-: | :--- | :--- | :--- |
| 01 | `/counter` | **Counter & Overview** | Incremental `SetText` diffs, dialect & `crane-mock` `v0.2.0` badges |
| 02 | `/device-native` | **Device-Native (`Accept`)** | Live RFC 9110 `Accept` negotiation across `desktop`, `editor`, `overlay`, `hud`, `dark`/`light`, `scale` |
| 03 | `/vss` | **View Style Sheets (VSS 1.0)** | External `text/dear-imgui+vss` + `@import /styles/tokens.vss` (`text/vss`) + inline `<style>`, `@layer`, `@media`, `@supports`, `&`, `var()`, `attr()`, `reset;` |
| 04 | `/typography` | **Typography & Fonts** | `<Heading>`, PascalCase `<Title>`, `<Label>`, `<Badge>`, `<Markdown>`, `FyreFontRegistry` |
| 05 | `/buttons` | **Buttons, Menus & Actions** | Button variants, `<SmallButton>`, `<Menu>`/`<MenuItem>`, PascalCase `<Link>`, `<ShareLink>` |
| 06 | `/forms` | **Forms & Controls** | Bidirectional `InputText`, `TextField`, `SecureField`, `TextEditor`, `Checkbox`, `Toggle`, `RadioButton`, `Slider`, `SliderInt`, `DragFloat`, `Stepper`, `Combo`, `ColorPicker`, `DatePicker` |
| 07 | `/indicators` | **Indicators & Feedback** | Determinate/indeterminate `ProgressBar`, vector `Gauge`, `Spinner`, ARIA live `status`/`alert` badges |
| 08 | `/layout` | **Layout & Grids** | `VStack`, `HStack`, `ZStack`, `Grid`, `Card`, `GroupBox`, `CollapsingHeader`, `TreeNode`, `ContentUnavailableView` |
| 09 | `/collections` | **Lists, Tables & Collections** | `TabBar`, multi-column `Table`, `ScrollView`, dynamic `InsertSubtree` row insertion |
| 10 | `/graphics` | **Graphics, Shapes & Charts** | `ImDrawList` vector `Canvas`, `Rectangle`, `RoundedRectangle`, `Circle`, `Capsule`, `PlotLines`, `PlotHistogram`, `Sparkline` |
| 11 | `/animations` | **Motion & Animations** | `AnimatedBox`, `PhaseAnimator`, `KeyframeAnimator` + live `reducedMotion` sync |
| 12 | `/media` | **Images & Symbols** | Bundled Fyre brand mark & `<AsyncImage>` `phase.empty`/`phase.success`/`phase.failure` slots |
| 13 | `/navigation` | **Navigation, Sheets & Dialogs** | Push/pop stack (`/navigation/detail-1`, `/detail-2`), `sheet` vs `fullScreenCover`, FIFO `Alert`/`Confirm`/`Prompt` |
| 14 | `/lifecycle` | **Lifecycle & Offline** | 4-tier `<head>` cascade, `overlay` vs `replace`, `action="retry\|reload\|back"`, `<Text context="...">` |
| 15 | `/resiliency` | **Resiliency & Diagnostics** | Intentional `FYRE-TAG-001/002`, `FYRE-MOD-001..004`, `FYRE-ATTR-001`, `FYRE-VIEW-001` fault isolation |
| 16 | `/benchmark` | **Benchmark & Diff Stress** | Live 200-op `RenderCommit` burst & microsecond telemetry |

---

## Build, Run, Screenshot & Benchmark

Requires **CMake 3.24+**, **Ninja**, a **C++20** compiler, **ZLIB**, and (for interactive desktop windows) **SDL2 + OpenGL**.

```bash
# Build all libraries, tests, and fyre_showcase
./scripts/run-showcase.sh build

# Run the full 10-category CTest conformance suite
./scripts/run-showcase.sh test

# Launch the interactive SDL2 + OpenGL3 showcase directly on /vss with Source Inspector open
./scripts/run-showcase.sh run --route /vss --inspector

# Capture a headless software-rasterized PNG screenshot (zero GPU/window required)
./scripts/run-showcase.sh screenshot --route /vss --out /tmp/fyre-dear-imgui-vss.png

# Run Release build, 0-warning check, CTest, 200-op benchmark, privacy linkage & symbol-strip audits
./scripts/benchmark.sh

# Refresh vendored crane-mock v0.2.0 binaries
./scripts/sync-crane-mock.sh
```

---

## Specifications & Companion Repositories

- **Fyre Client Specification (`SPEC.md` v1.0.0):** [fyre-project/client-spec](https://github.com/fyre-project/client-spec/blob/main/SPEC.md)
- **VML 2.0 Specification:** [fyre-project/vml-spec](https://github.com/fyre-project/vml-spec/blob/main/SPEC.md)
- **VSS 1.0 Specification:** [fyre-project/vss-spec](https://github.com/fyre-project/vss-spec/blob/main/SPEC.md)
- **Shared Zig Mock Crane Engine (`crane-mock` `v0.2.0`):** [fyre-project/crane-mock](https://github.com/fyre-project/crane-mock)
- **Crane Web Engine:** [fyre-project/crane](https://github.com/fyre-project/crane)

---

## License

Released under the [MIT License](LICENSE) — Copyright (c) 2026 Brian Cardarella.
