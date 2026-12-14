#include "fyre/showcase/showcase_routes.hpp"

#include "fyre/bridge/bridge.hpp"

#include <sstream>

namespace fyre::showcase {

namespace {

std::string xmlEscape(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        switch (c) {
        case '&': out.append("&amp;"); break;
        case '<': out.append("&lt;"); break;
        case '>': out.append("&gt;"); break;
        case '"': out.append("&quot;"); break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

std::string wrapDoc(std::string_view title, std::string_view body, std::string_view extraHead = {}) {
    std::string out;
    out.reserve(body.size() + 384);
    out += "<!doctype dear-imgui+vml>\n<vml>\n  <head>\n    <title>";
    out += xmlEscape(title);
    out += "</title>\n"
           "    <link rel=\"stylesheet\" type=\"text/dear-imgui+vss\" href=\"/styles/dear-imgui.vss\"/>\n";
    if (!extraHead.empty()) {
        out += extraHead;
        out += "\n";
    }
    out += "  </head>\n  <body>\n";
    out += body;
    out += "\n  </body>\n</vml>\n";
    return out;
}

} // namespace

std::string sharedTokensVss() {
    return
        "/* Shared Dialect-Agnostic Design Tokens (text/vss) */\n"
        ":root {\n"
        "  --fyre-accent: #f97316;\n"
        "  --fyre-accent-hover: #fb923c;\n"
        "  --fyre-info: #38bdf8;\n"
        "  --fyre-success: #22c55e;\n"
        "  --fyre-warning: #eab308;\n"
        "  --fyre-danger: #ef4444;\n"
        "  --surface-card: #1a2130;\n"
        "  --surface-elevated: #222b3e;\n"
        "  --border-subtle: #334155;\n"
        "  --text-primary: #f1f5f9;\n"
        "  --text-muted: #94a3b8;\n"
        "  --radius-md: 10;\n"
        "  --radius-sm: 6;\n"
        "  --pad-card: 14;\n"
        "}\n"
        "\n"
        "@media (prefers-color-scheme: light) {\n"
        "  :root {\n"
        "    --fyre-accent: #ea580c;\n"
        "    --fyre-info: #0284c7;\n"
        "    --surface-card: #f8fafc;\n"
        "    --surface-elevated: #ffffff;\n"
        "    --border-subtle: #cbd5e1;\n"
        "    --text-primary: #0f172a;\n"
        "    --text-muted: #475569;\n"
        "  }\n"
        "}\n";
}

std::string dearImGuiDialectVss() {
    return
        "/* Fyre Dear ImGui Dialect Stylesheet (text/dear-imgui+vss) */\n"
        "@layer tokens, base, components, overrides;\n"
        "@import url(\"/styles/tokens.vss\") layer(tokens);\n"
        "\n"
        "@layer base {\n"
        "  Heading {\n"
        "    textColor(var(--text-primary));\n"
        "  }\n"
        "  Text.muted {\n"
        "    textColor(var(--text-muted));\n"
        "  }\n"
        "  Text.accent {\n"
        "    textColor(var(--fyre-accent));\n"
        "  }\n"
        "  Card {\n"
        "    bgColor(var(--surface-card));\n"
        "    borderColor(var(--border-subtle));\n"
        "    cornerRadius(var(--radius-md));\n"
        "    padding(var(--pad-card));\n"
        "  }\n"
        "}\n"
        "\n"
        "@layer components {\n"
        "  Card.vss-hero {\n"
        "    bgColor(var(--surface-elevated));\n"
        "    borderColor(var(--fyre-accent));\n"
        "    borderSize(1.5);\n"
        "    cornerRadius(12);\n"
        "    padding(16);\n"
        "\n"
        "    & > Heading.vss-title {\n"
        "      fontSize(24);\n"
        "      textColor(var(--fyre-accent));\n"
        "    }\n"
        "    & > Text.vss-lead {\n"
        "      textColor(var(--text-primary));\n"
        "    }\n"
        "  }\n"
        "\n"
        "  Card.vss-pill-card {\n"
        "    bgColor(var(--surface-card));\n"
        "    borderColor(var(--fyre-info));\n"
        "    cornerRadius(10);\n"
        "    padding(12);\n"
        "  }\n"
        "\n"
        "  @supports (frameRounding(8)) {\n"
        "    Button.styled-btn {\n"
        "      frameRounding(8);\n"
        "      buttonColor(var(--fyre-accent));\n"
        "      buttonHoveredColor(var(--fyre-accent-hover));\n"
        "    }\n"
        "  }\n"
        "\n"
        "  @supports (nonExistentFutureModifier(999)) {\n"
        "    Card.vss-hero {\n"
        "      bgColor(#ff00ff);\n"
        "    }\n"
        "  }\n"
        "\n"
        "  Text.reset-target {\n"
        "    textColor(#ef4444);\n"
        "    padding(20);\n"
        "  }\n"
        "}\n";
}

std::string bundledLifecycleVml() {
    return
        "<!doctype dear-imgui+vml>\n"
        "<vml>\n"
        "  <head>\n"
        "    <VStack template=\"launch\" presentation=\"overlay\" spacing=\"6\">\n"
        "      <Heading level=\"3\">Booting Fyre Dear ImGui</Heading>\n"
        "      <Spinner label=\"Initializing Crane dialect manifest...\"/>\n"
        "    </VStack>\n"
        "    <VStack template=\"connecting\" presentation=\"overlay\" spacing=\"6\">\n"
        "      <Heading level=\"3\">Connecting to Origin</Heading>\n"
        "      <Spinner label=\"Negotiating text/dear-imgui+vml...\"/>\n"
        "    </VStack>\n"
        "    <VStack template=\"disconnected\" presentation=\"overlay\" spacing=\"8\">\n"
        "      <Heading level=\"3\">Offline — Connection Interrupted</Heading>\n"
        "      <Text context=\"errorMessage\">Network link is currently unavailable.</Text>\n"
        "      <HStack spacing=\"8\">\n"
        "        <Button variant=\"primary\" action=\"retry\">Retry Connection</Button>\n"
        "        <Button action=\"reload\">Reload</Button>\n"
        "        <Button action=\"back\">Dismiss</Button>\n"
        "      </HStack>\n"
        "    </VStack>\n"
        "    <VStack template=\"error\" presentation=\"replace\" spacing=\"8\">\n"
        "      <Heading level=\"3\">Route Load Failed</Heading>\n"
        "      <HStack spacing=\"8\">\n"
        "        <Badge variant=\"danger\" text=\"HTTP\"/>\n"
        "        <Text context=\"statusCode\">503</Text>\n"
        "        <Text context=\"failedURL\">/offline-uncached</Text>\n"
        "      </HStack>\n"
        "      <Text context=\"errorMessage\">Upstream server returned an error.</Text>\n"
        "      <HStack spacing=\"8\">\n"
        "        <Button variant=\"primary\" action=\"retry\">Retry</Button>\n"
        "        <Button action=\"back\">Back to Intact Body</Button>\n"
        "      </HStack>\n"
        "    </VStack>\n"
        "  </head>\n"
        "  <body><VStack/></body>\n"
        "</vml>\n";
}

std::string vmlForCounterRoute(int count) {
    const std::string ver = bridge::craneMockVersion();
    std::ostringstream oss;
    oss << "    <VStack spacing=\"12\">\n"
        << "      <Card class=\"vss-hero\" title=\"Fyre Native Client for Dear ImGui\" subtitle=\"Immediate-mode C++20 runtime backed by VML 2.1, VSS 1.1 &amp; crane-mock v0.3.0\">\n"
        << "        <Flow spacing=\"8\">\n"
        << "          <Badge variant=\"accent\" text=\"dialect: dear-imgui\"/>\n"
        << "          <Badge variant=\"info\" text=\"crane-mock v" << xmlEscape(ver) << "\"/>\n"
        << "          <Badge variant=\"success\" text=\"Dear ImGui v1.93.1\"/>\n"
        << "          <Badge variant=\"neutral\" text=\"FYRE_WIRE_V1\"/>\n"
        << "        </Flow>\n"
        << "      </Card>\n"
        << "      <Card title=\"Live Incremental RenderCommit Counter\" subtitle=\"Each button click emits InputEvent.Activate and mutates text via atomic SetText RenderOp\">\n"
        << "        <HStack spacing=\"12\">\n"
        << "          <Heading id=\"counter-value\" level=\"1\">Count: " << count << "</Heading>\n"
        << "        </HStack>\n"
        << "        <Flow spacing=\"8\">\n"
        << "          <Button id=\"counter-dec\" variant=\"secondary\">- 1</Button>\n"
        << "          <Button id=\"counter-inc\" variant=\"primary\">+ 1</Button>\n"
        << "          <Button id=\"counter-plus10\">+ 10</Button>\n"
        << "          <Button id=\"counter-reset\" variant=\"destructive\">Reset</Button>\n"
        << "        </Flow>\n"
        << "      </Card>\n"
        << "      <Grid columns=\"3\">\n"
        << "        <Card title=\"Layer 1: fyre-bridge-cpp\">\n"
        << "          <Text class=\"muted\">Zero hand-written VML/VSS parsers. Iterative 2,000-depth FYRE_WIRE_V1 codec over libcrane_mock.a.</Text>\n"
        << "        </Card>\n"
        << "        <Card title=\"Layer 2: fyre-dear-imgui\">\n"
        << "          <Text class=\"muted\">70+ PascalCase tags, immutable boot DialectManifest, LRU ModifierParser &amp; live GeometrySnapshot.</Text>\n"
        << "        </Card>\n"
        << "        <Card title=\"Layer 3: Privacy Isolation\">\n"
        << "          <Text class=\"muted\">fyre-location, fyre-motion &amp; fyre-notifications are strictly opt-in targets never linked here.</Text>\n"
        << "        </Card>\n"
        << "      </Grid>\n"
        << "    </VStack>";
    return wrapDoc("Counter & Overview", oss.str());
}

std::string vmlForDeviceNativeRoute(std::string_view acceptHeader, const bridge::ClientProfile& profile) {
    const std::string target(profile.param("target").value_or("desktop"));
    const std::string scheme(profile.param("color-scheme").value_or("dark"));
    const std::string scale(profile.param("scale").value_or("1"));
    const std::string width(profile.param("width").value_or("1280"));
    const std::string height(profile.param("height").value_or("800"));
    const std::string docking(profile.param("docking").value_or("true"));

    std::string modeDesc = "Standard desktop workstation workspace with docking panels and pointer input.";
    std::string modePanels;
    if (target == "editor") {
        modeDesc = "Creative-tool / game-engine editor layout with scene hierarchy, inspector & profiler plots.";
        modePanels =
            "      <Grid columns=\"2\">\n"
            "        <Card title=\"Scene Hierarchy (Editor Mode)\">\n"
            "          <TreeNode label=\"MainCamera\" defaultOpen=\"true\"><Text class=\"muted\">FOV: 60 deg | MSAA 4x</Text></TreeNode>\n"
            "          <TreeNode label=\"DirectionalLight\"><Text class=\"muted\">Intensity: 2.4 | Soft Shadows</Text></TreeNode>\n"
            "        </Card>\n"
            "        <Card title=\"Frame Budget (Editor Mode)\">\n"
            "          <PlotLines label=\"ms\" values=\"4.2,4.5,4.1,5.0,4.3,4.0,3.9,4.2\" height=\"64\"/>\n"
            "        </Card>\n"
            "      </Grid>\n";
    } else if (target == "hud") {
        modeDesc = "Low-footprint translucent in-game HUD telemetry strip optimized for real-time overlays.";
        modePanels =
            "      <Card title=\"Real-Time Telemetry HUD\">\n"
            "        <HStack spacing=\"16\">\n"
            "          <Gauge label=\"GPU\" value=\"74\" min=\"0\" max=\"100\"/>\n"
            "          <Gauge label=\"CPU\" value=\"42\" min=\"0\" max=\"100\"/>\n"
            "          <Sparkline values=\"60,60,59,60,60,61,60,60\" height=\"56\"/>\n"
            "        </HStack>\n"
            "      </Card>\n";
    } else if (target == "overlay") {
        modeDesc = "Compact floating tool overlay for streaming tools, debug consoles, and quick actions.";
        modePanels =
            "      <Card title=\"Compact Overlay Controls\">\n"
            "        <HStack spacing=\"8\">\n"
            "          <Badge variant=\"success\" text=\"60 FPS\"/>\n"
            "          <Badge variant=\"info\" text=\"Overlay Active\"/>\n"
            "          <Button id=\"preset-desktop\" variant=\"primary\">Expand to Desktop</Button>\n"
            "        </HStack>\n"
            "      </Card>\n";
    } else {
        modePanels =
            "      <Grid columns=\"2\">\n"
            "        <Card title=\"Desktop Capabilities\">\n"
            "          <Text>Docking enabled: " + xmlEscape(docking) + " | Input: pointer | Scale: " + xmlEscape(scale) + "x</Text>\n"
            "          <Text class=\"muted\">Viewport: " + xmlEscape(width) + " x " + xmlEscape(height) + " logical px</Text>\n"
            "        </Card>\n"
            "        <Card title=\"Negotiated Palette\">\n"
            "          <Badge variant=\"accent\" text=\"color-scheme=" + xmlEscape(scheme) + "\"/>\n"
            "          <Text class=\"muted\">Switch target or color-scheme below to re-negotiate live via RFC 9110 Accept.</Text>\n"
            "        </Card>\n"
            "      </Grid>\n";
    }

    std::ostringstream oss;
    oss << "    <VStack spacing=\"12\">\n"
        << "      <Card class=\"vss-hero\" title=\"Device-Native Content Negotiation\" subtitle=\"Served dynamically by crane-mock from live RFC 9110 Accept header\">\n"
        << "        <HStack spacing=\"8\">\n"
        << "          <Badge variant=\"accent\" text=\"target=" << xmlEscape(target) << "\"/>\n"
        << "          <Badge variant=\"info\" text=\"color-scheme=" << xmlEscape(scheme) << "\"/>\n"
        << "          <Badge variant=\"success\" text=\"scale=" << xmlEscape(scale) << "\"/>\n"
        << "        </HStack>\n"
        << "        <Text>" << xmlEscape(modeDesc) << "</Text>\n"
        << "      </Card>\n"
        << "      <Card title=\"Switch Live ClientProfile Preset\">\n"
        << "        <Flow spacing=\"8\">\n"
        << "          <Button id=\"preset-desktop\" variant=\"" << (target == "desktop" ? "primary" : "secondary") << "\">Desktop</Button>\n"
        << "          <Button id=\"preset-editor\" variant=\"" << (target == "editor" ? "primary" : "secondary") << "\">Game Editor</Button>\n"
        << "          <Button id=\"preset-overlay\" variant=\"" << (target == "overlay" ? "primary" : "secondary") << "\">Overlay</Button>\n"
        << "          <Button id=\"preset-hud\" variant=\"" << (target == "hud" ? "primary" : "secondary") << "\">HUD</Button>\n"
        << "          <Button id=\"preset-dark\">Dark</Button>\n"
        << "          <Button id=\"preset-light\">Light</Button>\n"
        << "          <Button id=\"preset-scale1\">1x</Button>\n"
        << "          <Button id=\"preset-scale2\">2x</Button>\n"
        << "        </Flow>\n"
        << "      </Card>\n"
        << modePanels
        << "      <Card title=\"Live RFC 9110 Accept Header\">\n"
        << "        <Text class=\"muted\">" << xmlEscape(acceptHeader) << "</Text>\n"
        << "      </Card>\n"
        << "    </VStack>";
    return wrapDoc("Device-Native (Accept)", oss.str());
}

std::string vmlForNavigationSubRoute(std::string_view path) {
    if (path == "/navigation/detail-1") {
        return wrapDoc(
            "Navigation Detail #1",
            "    <VStack spacing=\"12\">\n"
            "      <Card class=\"vss-hero\" title=\"Navigation Stack — Detail #1\" subtitle=\"Pushed onto NavigationCoordinator history stack\">\n"
            "        <HStack spacing=\"8\">\n"
            "          <Button id=\"nav-push-2\" variant=\"primary\">Push Detail #2</Button>\n"
            "          <Button id=\"nav-back\">Go Back</Button>\n"
            "          <Button id=\"nav-pop-root\" variant=\"destructive\">Pop to Root</Button>\n"
            "        </HStack>\n"
            "      </Card>\n"
            "    </VStack>");
    }
    return wrapDoc(
        "Navigation Detail #2",
        "    <VStack spacing=\"12\">\n"
        "      <Card class=\"vss-hero\" title=\"Navigation Stack — Detail #2\" subtitle=\"Depth 2 on history stack; outgoing frozen snapshots cached in 16-entry LRU\">\n"
        "        <HStack spacing=\"8\">\n"
        "          <Button id=\"nav-back\" variant=\"primary\">Go Back to Detail #1</Button>\n"
        "          <Button id=\"nav-pop-root\" variant=\"destructive\">Pop to Root</Button>\n"
        "        </HStack>\n"
        "      </Card>\n"
        "    </VStack>");
}

std::string vmlForStaticRoute(std::string_view path) {
    if (path == "/vss") {
        const std::string inlineStyle =
            "    <style type=\"text/dear-imgui+vss\">\n"
            "      Text.reset-target { reset; textColor(#22c55e); fontSize(16); }\n"
            "      Card.attr-demo { borderColor(attr(data-accent)); borderSize(2); cornerRadius(12); }\n"
            "    </style>";
        return wrapDoc(
            "View Style Sheets (VSS 1.1)",
            "    <VStack spacing=\"12\">\n"
            "      <Card id=\"vss-hero-card\" class=\"vss-hero\">\n"
            "        <Heading class=\"vss-title\" level=\"1\">VSS 1.1 Cascade on Dear ImGui</Heading>\n"
            "        <Text class=\"vss-lead\">Resolved by crane-mock from external text/dear-imgui+vss + @import /styles/tokens.vss (text/vss) + inline &lt;style&gt;.</Text>\n"
            "        <Flow spacing=\"6\">\n"
            "          <Badge variant=\"accent\" text=\"@layer cascade\"/>\n"
            "          <Badge variant=\"info\" text=\"@supports probe\"/>\n"
            "          <Badge variant=\"success\" text=\"&amp; nesting + var()\"/>\n"
            "        </Flow>\n"
            "      </Card>\n"
            "      <Grid columns=\"2\">\n"
            "        <Card id=\"vss-attr-card\" class=\"attr-demo\" data-accent=\"#38bdf8\" title=\"Dynamic attr(data-accent)\">\n"
            "          <Text class=\"muted\">Border color resolves directly from data-accent via incremental SetAttribute diff.</Text>\n"
            "          <VStack spacing=\"6\">\n"
            "            <Button id=\"vss-toggle-accent\" class=\"styled-btn\" variant=\"primary\">Toggle Accent Diff</Button>\n"
            "            <Button id=\"vss-toggle-scheme\">Toggle Light/Dark @media</Button>\n"
            "          </VStack>\n"
            "        </Card>\n"
            "        <Card class=\"vss-pill-card\" title=\"Cascade reset; &amp; @supports Probe\">\n"
            "          <Text class=\"reset-target\">This text used reset; in inline &lt;style&gt; to clear red/padding and turn emerald green.</Text>\n"
            "          <Text class=\"muted\">Unsupported @supports (nonExistentFutureModifier(999)) was pruned lock-free by crane_supports_probe_fn.</Text>\n"
            "        </Card>\n"
            "      </Grid>\n"
            "      <Card title=\"Active Stylesheet Sources\">\n"
            "        <Text class=\"muted\">Open the 3-tab Source Inspector (VML | dear-imgui.vss | tokens.vss) to inspect &amp; copy live stylesheets.</Text>\n"
            "      </Card>\n"
            "    </VStack>",
            inlineStyle);
    }

    if (path == "/typography") {
        return wrapDoc(
            "Typography & Fonts",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"Crisp TTF Heading &amp; Style Hierarchy\">\n"
            "        <Heading level=\"1\">Heading Level 1 — Display Title</Heading>\n"
            "        <Title level=\"2\">PascalCase &lt;Title&gt; Level 2 (Valid Dialect Element)</Title>\n"
            "        <Heading level=\"3\">Heading Level 3 — Section Subheading</Heading>\n"
            "        <Text>Body text rendered with crisp Retina TrueType (Roboto-Medium) glyphs.</Text>\n"
            "        <Flow spacing=\"12\">\n"
            "          <Text style=\".bold()\">Bold TTF Variant</Text>\n"
            "          <Text style=\".italic()\">Italic TTF Variant</Text>\n"
            "          <Text style=\".monospace()\">Monospace Code (Cousine)</Text>\n"
            "          <Text style=\".underline()\">Underlined</Text>\n"
            "          <Text style=\".strikethrough()\">Strikethrough</Text>\n"
            "        </Flow>\n"
            "        <Text class=\"muted\">Secondary muted caption text styled via VSS token var(--text-muted).</Text>\n"
            "      </Card>\n"
            "      <Card title=\"Labels, Badges &amp; Native Markdown\">\n"
            "        <Flow spacing=\"8\">\n"
            "          <Label icon=\"font\" title=\"FyreFontRegistry: SFNT TTF/OTF (16 MiB cap)\"/>\n"
            "          <Badge variant=\"info\" text=\"CSS Fonts Level 4\"/>\n"
            "          <Badge variant=\"warning\" text=\"WOFF/WOFF2 -> FYRE-FONT-002\"/>\n"
            "        </Flow>\n"
            "        <Markdown>## Markdown Renderer\n"
            "- Renders **bold**, *italic*, and `inline code` cleanly inside Cards.\n"
            "- Supports `#` headings, `-` bullet lists, and `---` dividers.</Markdown>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/buttons") {
        return wrapDoc(
            "Buttons, Menus & Actions",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"Button Variants &amp; Roles\">\n"
            "        <Flow spacing=\"8\">\n"
            "          <Button id=\"btn-primary\" variant=\"primary\">Primary Action</Button>\n"
            "          <Button id=\"btn-default\">Default Button</Button>\n"
            "          <Button id=\"btn-destructive\" variant=\"destructive\">Destructive</Button>\n"
            "          <Button id=\"btn-plain\" variant=\"plain\">Plain</Button>\n"
            "          <SmallButton id=\"btn-small\">Small</SmallButton>\n"
            "          <Button id=\"btn-disabled\" disabled=\"true\">Disabled</Button>\n"
            "        </Flow>\n"
            "        <Text id=\"btn-status\" class=\"muted\">Click any button or menu item to dispatch InputEvent.Activate.</Text>\n"
            "      </Card>\n"
            "      <Card title=\"Menus, PascalCase &lt;Link&gt; &amp; ShareLink\">\n"
            "        <Flow spacing=\"12\">\n"
            "          <Menu label=\"Open Action Menu\">\n"
            "            <MenuItem id=\"menu-new\" label=\"New Workspace\" shortcut=\"Cmd+N\"/>\n"
            "            <MenuItem id=\"menu-save\" label=\"Save Snapshot\" shortcut=\"Cmd+S\"/>\n"
            "            <MenuItem id=\"menu-export\" label=\"Export PNG\" shortcut=\"Cmd+E\"/>\n"
            "          </Menu>\n"
            "          <Link id=\"btn-link-vss\" href=\"/vss\" title=\"PascalCase &lt;Link&gt; -> /vss\">Navigate to /vss</Link>\n"
            "          <ShareLink id=\"btn-share\" title=\"Fyre Dear ImGui\" item=\"https://fyre.dev\">Share via fyre.share</ShareLink>\n"
            "        </Flow>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/forms") {
        return wrapDoc(
            "Forms & Controls",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"Live EditControl Telemetry\">\n"
            "        <Text id=\"forms-live-summary\" class=\"muted\">Edit any input, toggle, slider, color, or calendar below to observe live EditControl sync.</Text>\n"
            "      </Card>\n"
            "      <Form>\n"
            "        <Grid columns=\"2\">\n"
            "          <Card title=\"Text &amp; Secret Inputs\">\n"
            "            <InputText id=\"form-name\" label=\"Project Name\" value=\"fyre-dear-imgui\" placeholder=\"Enter name...\"/>\n"
            "            <TextField id=\"form-host\" label=\"Origin URL\" value=\"https://demo.fyre.dev\"/>\n"
            "            <SecureField id=\"form-secret\" label=\"API Token\" value=\"secret-token\"/>\n"
            "            <TextEditor id=\"form-notes\" label=\"Notes\" value=\"Unidirectional EditControl sync active.\" height=\"72\"/>\n"
            "            <DatePicker id=\"form-date\" label=\"Release\" value=\"2026-12-13\"/>\n"
            "            <MultiDatePicker id=\"form-multidate\" label=\"Milestones\" values=\"2026-12-13,2026-12-20\"/>\n"
            "          </Card>\n"
            "          <Card title=\"Switches, Numeric, Choice &amp; Color\">\n"
            "            <Checkbox id=\"form-chk\" label=\"Enable Docking\" checked=\"true\"/>\n"
            "            <Toggle id=\"form-tog\" label=\"VSync Locked\" isOn=\"true\"/>\n"
            "            <Switch id=\"form-sw\" label=\"HiDPI Retina Atlas\" isOn=\"true\"/>\n"
            "            <HStack spacing=\"12\">\n"
            "              <RadioButton id=\"form-r1\" label=\"OpenGL 3\" group=\"backend\" value=\"gl3\" checked=\"true\"/>\n"
            "              <RadioButton id=\"form-r2\" label=\"Software\" group=\"backend\" value=\"sw\"/>\n"
            "            </HStack>\n"
            "            <Slider id=\"form-slider\" label=\"Scale\" value=\"65\" min=\"0\" max=\"100\"/>\n"
            "            <SliderInt id=\"form-slider-int\" label=\"MSAA\" value=\"4\" min=\"1\" max=\"8\"/>\n"
            "            <DragFloat id=\"form-drag\" label=\"Exposure\" value=\"1.25\" min=\"0\" max=\"5\" speed=\"0.05\"/>\n"
            "            <Stepper id=\"form-step\" label=\"Threads\" value=\"8\" min=\"1\" max=\"32\" step=\"1\"/>\n"
            "            <Combo id=\"form-combo\" label=\"Profile\" value=\"Desktop\" options=\"Desktop,Editor,Overlay,HUD\"/>\n"
            "            <ColorPicker id=\"form-color\" label=\"Accent\" value=\"#f97316\"/>\n"
            "          </Card>\n"
            "        </Grid>\n"
            "      </Form>\n"
            "    </VStack>");
    }

    if (path == "/indicators") {
        return wrapDoc(
            "Indicators & Feedback",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"Progress Bars &amp; Spinners\">\n"
            "        <ProgressBar value=\"72\" total=\"100\" overlay=\"72% Built\"/>\n"
            "        <ProgressView value=\"38\" total=\"100\" label=\"38% Synced\"/>\n"
            "        <ProgressBar indeterminate=\"true\" overlay=\"Indeterminate Pulse\"/>\n"
            "        <Spinner label=\"Streaming live render commits...\"/>\n"
            "      </Card>\n"
            "      <Card title=\"Vector Gauges &amp; Semantic Badges\">\n"
            "        <HStack spacing=\"18\">\n"
            "          <Gauge label=\"Frame\" value=\"92\" min=\"0\" max=\"100\"/>\n"
            "          <Gauge label=\"Cache\" value=\"84\" min=\"0\" max=\"100\"/>\n"
            "          <Gauge label=\"Memory\" value=\"31\" min=\"0\" max=\"100\"/>\n"
            "        </HStack>\n"
            "        <HStack spacing=\"8\">\n"
            "          <Badge variant=\"success\" text=\"Connected\" role=\"status\" aria-live=\"polite\"/>\n"
            "          <Badge variant=\"info\" text=\"0 Warnings\" role=\"status\"/>\n"
            "          <Badge variant=\"warning\" text=\"High Load\" role=\"alert\"/>\n"
            "          <Badge variant=\"danger\" text=\"Offline\" role=\"alert\" aria-live=\"assertive\"/>\n"
            "        </HStack>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/layout") {
        return wrapDoc(
            "Layout & Grids",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"Responsive 3-Column Grid\">\n"
            "        <Grid columns=\"3\">\n"
            "          <GroupBox label=\"Alpha\"><Text>HStack &amp; VStack</Text></GroupBox>\n"
            "          <GroupBox label=\"Beta\"><Text>ZStack Overlay</Text></GroupBox>\n"
            "          <GroupBox label=\"Gamma\"><Text>Nested Cards</Text></GroupBox>\n"
            "        </Grid>\n"
            "      </Card>\n"
            "      <Grid columns=\"2\">\n"
            "        <Card title=\"HStack Horizontal Composition\">\n"
            "          <HStack spacing=\"10\">\n"
            "            <Badge variant=\"accent\" text=\"Leading\"/>\n"
            "            <Badge variant=\"info\" text=\"Center\"/>\n"
            "            <Badge variant=\"success\" text=\"Trailing\"/>\n"
            "          </HStack>\n"
            "          <Text class=\"muted\">Items arranged side-by-side via HStack spacing=\"10\".</Text>\n"
            "        </Card>\n"
            "        <Card title=\"ZStack Layered Overlay\">\n"
            "          <ZStack>\n"
            "            <RoundedRectangle width=\"240\" height=\"56\" cornerRadius=\"10\" fill=\"#1e293b\" stroke=\"#38bdf8\"/>\n"
            "            <VStack style=\".padding(10, 14)\">\n"
            "              <Badge variant=\"accent\" text=\"ZStack Foreground Layer\"/>\n"
            "            </VStack>\n"
            "          </ZStack>\n"
            "        </Card>\n"
            "      </Grid>\n"
            "      <Separator label=\"Collapsible Panels &amp; Tree Hierarchy\"/>\n"
            "      <CollapsingHeader title=\"CollapsingHeader (Default Open)\" defaultOpen=\"true\">\n"
            "        <TreeNode label=\"Workspace Root\" defaultOpen=\"true\">\n"
            "          <TreeNode label=\"fyre-bridge-cpp\"><Text class=\"muted\">crane-mock v0.3.0 wire bridge</Text></TreeNode>\n"
            "          <TreeNode label=\"libs/fyre-dear-imgui\"><Text class=\"muted\">Immediate-mode ImGui runtime</Text></TreeNode>\n"
            "        </TreeNode>\n"
            "      </CollapsingHeader>\n"
            "      <Spacer height=\"6\"/>\n"
            "      <Divider/>\n"
            "      <ContentUnavailableView title=\"Empty Filter Preview\" description=\"ContentUnavailableView renders clean structured empty states.\"/>\n"
            "    </VStack>");
    }

    if (path == "/collections") {
        std::ostringstream scrollItems;
        for (int i = 1; i <= 20; ++i) {
            scrollItems << "              <Text>Scrollable item #" << i
                        << " — live GeometrySnapshot ScrollMetrics &amp; programmatic ScrollTo/ScrollIntoView</Text>\n";
        }
        return wrapDoc(
            "Lists, Tables & Collections",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"TabBar + Multi-Column ImGui Table\">\n"
            "        <TabBar id=\"coll-tabs\">\n"
            "          <TabItem id=\"coll-tab-comp\" title=\"Components\" value=\"components\">\n"
            "            <Flow spacing=\"8\">\n"
            "              <Button id=\"coll-add-row\" variant=\"primary\">Insert Row via InsertSubtree</Button>\n"
            "              <Button id=\"coll-remove-row\" variant=\"destructive\">Remove Last Row</Button>\n"
            "              <Text class=\"muted\">Dynamic rows mutate the live FyreNodeStore table.</Text>\n"
            "            </Flow>\n"
            "            <Table id=\"coll-table\">\n"
            "              <TableColumn title=\"Element\"/>\n"
            "              <TableColumn title=\"Schema\"/>\n"
            "              <TableColumn title=\"ARIA Role\"/>\n"
            "              <TableRow><Text>InputText</Text><Text>Text</Text><Badge variant=\"info\" text=\"textbox\"/></TableRow>\n"
            "              <TableRow><Text>Slider</Text><Text>Numeric</Text><Badge variant=\"accent\" text=\"slider\"/></TableRow>\n"
            "              <TableRow><Text>Checkbox</Text><Text>Checked</Text><Badge variant=\"success\" text=\"checkbox\"/></TableRow>\n"
            "              <TableRow><Text>ColorPicker</Text><Text>Color</Text><Badge variant=\"neutral\" text=\"button\"/></TableRow>\n"
            "            </Table>\n"
            "          </TabItem>\n"
            "          <TabItem id=\"coll-tab-scroll\" title=\"ScrollView\" value=\"scroll\">\n"
            "            <ScrollView id=\"coll-scroll\" height=\"160\">\n"
            + scrollItems.str() +
            "            </ScrollView>\n"
            "          </TabItem>\n"
            "        </TabBar>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/graphics") {
        return wrapDoc(
            "Graphics, Shapes & Charts",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"ImDrawList Vector Primitives &amp; Canvas Commands\">\n"
            "        <Flow spacing=\"14\">\n"
            "          <Rectangle width=\"96\" height=\"54\" fill=\"#3b82f6\" stroke=\"#93c5fd\"/>\n"
            "          <RoundedRectangle width=\"110\" height=\"54\" cornerRadius=\"12\" fill=\"#f97316\" stroke=\"#fed7aa\"/>\n"
            "          <Circle width=\"54\" height=\"54\" fill=\"#22c55e\" stroke=\"#bbf7d0\"/>\n"
            "          <Capsule width=\"116\" height=\"42\" fill=\"#8b5cf6\" stroke=\"#ddd6fe\"/>\n"
            "        </Flow>\n"
            "        <Canvas width=\"520\" height=\"160\" commands=\""
            "line(16,134,504,134,#334155,1.5);"
            "line(16,94,504,94,#1e293b,1);"
            "line(16,54,504,54,#1e293b,1);"
            "bar(28,88,36,46,#f97316,4);"
            "bar(82,66,36,68,#fb923c,4);"
            "bar(136,76,36,58,#f97316,4);"
            "bar(190,48,36,86,#22c55e,4);"
            "bar(244,58,36,76,#38bdf8,4);"
            "bar(298,40,36,94,#8b5cf6,4);"
            "path(46,88,100,66,154,76,208,48,262,58,316,40,386,62,464,38,#38bdf8,2.5);"
            "circle(46,88,4,#fed7aa);"
            "circle(208,48,5,#bbf7d0);"
            "circle(316,40,5,#ddd6fe);"
            "circle(464,38,5,#38bdf8);"
            "strokeCircle(430,98,24,#f97316,2.5);"
            "circle(430,98,10,#22c55e);"
            "text(18,10,'Canvas Draw Command Stream (bars + polyline + circles)',#cbd5e1)"
            "\"/>\n"
            "      </Card>\n"
            "      <Grid columns=\"3\">\n"
            "        <Card title=\"PlotLines\">\n"
            "          <PlotLines label=\"FPS\" values=\"58,60,60,59,60,61,60,60,59,60\" height=\"70\"/>\n"
            "        </Card>\n"
            "        <Card title=\"PlotHistogram\">\n"
            "          <PlotHistogram label=\"Latency\" values=\"12,25,18,40,32,22,15,28\" height=\"70\"/>\n"
            "        </Card>\n"
            "        <Card title=\"Sparkline\">\n"
            "          <Sparkline values=\"14,22,19,35,31,48,44,62,58,74\" height=\"70\"/>\n"
            "        </Card>\n"
            "      </Grid>\n"
            "    </VStack>");
    }

    if (path == "/animations") {
        return wrapDoc(
            "Motion & Animations",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"Declarative Motion &amp; Reduced-Motion Sync\">\n"
            "        <Text class=\"muted\">Toggle Reduced Motion to jump animations immediately to their settled state and sync ClientProfile.</Text>\n"
            "        <Flow spacing=\"8\">\n"
            "          <Button id=\"anim-toggle-rm\" variant=\"primary\">Toggle Reduced Motion</Button>\n"
            "          <Badge id=\"anim-rm-badge\" variant=\"info\" text=\"Reduced Motion: OFF\"/>\n"
            "        </Flow>\n"
            "      </Card>\n"
            "      <Card title=\"AnimatedBox, PhaseAnimator &amp; KeyframeAnimator\">\n"
            "        <AnimatedBox duration=\"0.9\" offsetX=\"48\" scale=\"1.10\">\n"
            "          <Badge variant=\"accent\" text=\"Smooth AnimatedBox (duration=0.9s, offsetX=48, scale=1.10)\"/>\n"
            "        </AnimatedBox>\n"
            "        <PhaseAnimator phases=\"Idle,Pulse,Peak\" duration=\"1.2\" offsetX=\"24\">\n"
            "          <RoundedRectangle width=\"180\" height=\"32\" cornerRadius=\"8\" fill=\"#38bdf8\"/>\n"
            "        </PhaseAnimator>\n"
            "        <KeyframeAnimator duration=\"1.5\" offsetX=\"52\" scale=\"1.08\">\n"
            "          <Badge variant=\"success\" text=\"KeyframeAnimator (1.5s ease-in-out)\"/>\n"
            "        </KeyframeAnimator>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/media") {
        return wrapDoc(
            "Images & Symbols",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"AsyncImage Procedural Media &amp; VSS §11 Image Modifiers\">\n"
            "        <Grid columns=\"3\">\n"
            "          <VStack spacing=\"4\">\n"
            "            <AsyncImage src=\"fyre://aurora\" alt=\"Aurora\" width=\"180\" height=\"104\" style=\".imageBorder(#38bdf8).cornerRadius(6)\"/>\n"
            "            <Text class=\"muted\">fyre://aurora (imageBorder)</Text>\n"
            "          </VStack>\n"
            "          <VStack spacing=\"4\">\n"
            "            <AsyncImage src=\"fyre://sunset\" alt=\"Sunset\" width=\"180\" height=\"104\" style=\".imageTint(#ffe4c4).imageBorder(#f97316)\"/>\n"
            "            <Text class=\"muted\">fyre://sunset (imageTint)</Text>\n"
            "          </VStack>\n"
            "          <VStack spacing=\"4\">\n"
            "            <AsyncImage src=\"fyre://emerald\" alt=\"Emerald\" width=\"180\" height=\"104\" style=\".resizable().aspectRatio(1.73).imageBorder(#22c55e)\"/>\n"
            "            <Text class=\"muted\">fyre://emerald (aspectRatio)</Text>\n"
            "          </VStack>\n"
            "        </Grid>\n"
            "      </Card>\n"
            "      <Card title=\"Failure Fallback Slot (phase.failure)\">\n"
            "        <AsyncImage src=\"fyre://broken\" alt=\"Broken Asset\" width=\"180\" height=\"80\">\n"
            "          <VStack template=\"phase.failure\" spacing=\"4\">\n"
            "            <Badge variant=\"danger\" text=\"phase.failure slot active\"/>\n"
            "            <Text class=\"muted\">Graceful fallback rendered for fyre://broken with zero crash.</Text>\n"
            "          </VStack>\n"
            "        </AsyncImage>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/navigation") {
        return wrapDoc(
            "Navigation, Sheets & Dialogs",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"Session History Stack\">\n"
            "        <Text class=\"muted\">Push routes onto NavigationCoordinator and capture frozen back-stack snapshots in a 16-entry LRU.</Text>\n"
            "        <Flow spacing=\"8\">\n"
            "          <Button id=\"nav-push-1\" variant=\"primary\">Push Detail #1</Button>\n"
            "          <Button id=\"nav-back\">Go Back</Button>\n"
            "          <Button id=\"nav-forward\">Go Forward</Button>\n"
            "          <Button id=\"nav-pop-root\">Pop to Root</Button>\n"
            "        </Flow>\n"
            "      </Card>\n"
            "      <Card title=\"Distinct Modal Presentations\">\n"
            "        <Flow spacing=\"8\">\n"
            "          <Button id=\"nav-sheet\" variant=\"primary\">Present Sheet</Button>\n"
            "          <Button id=\"nav-cover\">Present Full-Screen Cover</Button>\n"
            "        </Flow>\n"
            "      </Card>\n"
            "      <Card title=\"FIFO Native Dialog Queue (BeginPopupModal)\">\n"
            "        <Flow spacing=\"8\">\n"
            "          <Button id=\"dlg-alert\">Trigger Alert</Button>\n"
            "          <Button id=\"dlg-confirm\">Trigger Confirm</Button>\n"
            "          <Button id=\"dlg-prompt\">Trigger Prompt</Button>\n"
            "        </Flow>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/lifecycle") {
        return wrapDoc(
            "Lifecycle Templates & Offline",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"4-Tier &lt;head&gt; Lifecycle Cascade\">\n"
            "        <Text class=\"muted\">Trigger connection states across overlay vs replace presentations while keeping FyreNodeStore intact underneath.</Text>\n"
            "        <Flow spacing=\"8\">\n"
            "          <Button id=\"lc-launch\">Launch</Button>\n"
            "          <Button id=\"lc-connecting\">Connecting</Button>\n"
            "          <Button id=\"lc-disconnected\" variant=\"destructive\">Disconnected (Overlay)</Button>\n"
            "          <Button id=\"lc-error\" variant=\"destructive\">HTTP 503 (Replace)</Button>\n"
            "          <Button id=\"lc-connected\" variant=\"primary\">Restore Connected</Button>\n"
            "        </Flow>\n"
            "      </Card>\n"
            "      <Card title=\"PWA Offline Simulation\">\n"
            "        <Flow spacing=\"8\">\n"
            "          <Badge id=\"lc-net-badge\" variant=\"success\" text=\"Network: Online\"/>\n"
            "          <Button id=\"lc-toggle-offline\">Toggle Simulated Offline</Button>\n"
            "          <Button id=\"lc-failing-route\">Navigate to Uncached 503 Route</Button>\n"
            "        </Flow>\n"
            "        <Text id=\"lc-status\" class=\"muted\">Tier 1 Live Head -&gt; Tier 2 SHA-256 Disk Cache (&lt;=128KiB, 32 LRU) -&gt; Tier 3 Bundled -&gt; Tier 4 Built-In.</Text>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/resiliency") {
        return wrapDoc(
            "Resiliency & Diagnostics Lab",
            "    <VStack spacing=\"12\">\n"
            "      <Card title=\"Fault Isolation &amp; Graceful Degradation Lab\">\n"
            "        <Text class=\"muted\">This route intentionally exercises unknown tags, casing typos, bad modifiers, NaN attributes, and a throwing custom view — with zero crashes.</Text>\n"
            "        <UnknownFutureWidget><Text>Child of unknown tag rendered transparently (FYRE-TAG-001)</Text></UnknownFutureWidget>\n"
            "        <vstack><Text>Case-typo &lt;vstack&gt; triggers FYRE-TAG-002 hint: Did you mean &lt;VStack&gt;?</Text></vstack>\n"
            "        <Text style=\".unknownMod(12).padding(badVal).padding(8).bold()\">Malformed &amp; out-of-context modifiers skipped cleanly (FYRE-MOD-001/002/003)</Text>\n"
            "        <Slider label=\"NaN Guard\" value=\"NaN\" min=\"50\" max=\"10\"/>\n"
            "        <Link href=\"javascript:alert(1)\">Blocked javascript: Link (FYRE-ATTR-001)</Link>\n"
            "        <ShowcaseThrowingView/>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    if (path == "/benchmark") {
        return wrapDoc(
            "Benchmark & Diff Stress",
            "    <VStack spacing=\"12\">\n"
            "      <Card class=\"vss-hero\" title=\"200-Op Incremental RenderCommit Stress Benchmark\">\n"
            "        <Text class=\"muted\">Fires 200 sequential incremental RenderCommit mutations across live nodes and measures commit-to-store latency.</Text>\n"
            "        <HStack spacing=\"8\">\n"
            "          <Button id=\"bench-run\" variant=\"primary\">Run 200-Op Burst Now</Button>\n"
            "          <Text id=\"bench-result\">Ready — click Run 200-Op Burst Now or run ./scripts/benchmark.sh</Text>\n"
            "        </HStack>\n"
            "      </Card>\n"
            "      <Card title=\"Live Stress Target Nodes\">\n"
            "        <VStack id=\"bench-rows\" spacing=\"4\">\n"
            "          <Text id=\"bench-row-0\">Row 0: idle</Text>\n"
            "          <Text id=\"bench-row-1\">Row 1: idle</Text>\n"
            "          <Text id=\"bench-row-2\">Row 2: idle</Text>\n"
            "          <Text id=\"bench-row-3\">Row 3: idle</Text>\n"
            "          <Text id=\"bench-row-4\">Row 4: idle</Text>\n"
            "        </VStack>\n"
            "      </Card>\n"
            "    </VStack>");
    }

    return vmlForCounterRoute(0);
}

} // namespace fyre::showcase
