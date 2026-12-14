#include "fyre/bridge/bridge.hpp"
#include "fyre/imgui/fyre_dear_imgui.hpp"
#include "fyre/location/location_capability.hpp"
#include "fyre/motion/motion_capability.hpp"
#include "fyre/notifications/notifications_capability.hpp"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

using namespace fyre;
using namespace fyre::bridge;
using namespace fyre::imgui;
using namespace fyre::location;
using namespace fyre::motion;
using namespace fyre::notifications;

namespace {

int g_failures = 0;
int g_checks = 0;

#define TCK_CHECK(cond)                                                                            \
    do {                                                                                           \
        ++g_checks;                                                                                \
        if (!(cond)) {                                                                             \
            std::cerr << "TCK FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";       \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

GeoPosition makeGeoPos(double lat, double lon, double acc, double ts) {
    GeoPosition p;
    p.latitude = lat;
    p.longitude = lon;
    p.accuracy = acc;
    p.timestamp = ts;
    return p;
}

std::string strField(const JsonValue& obj, std::string_view key, std::string_view fallback = {}) {
    if (const auto* f = obj.field(key); f != nullptr) {
        if (const auto* s = f->asString(); s != nullptr) {
            return *s;
        }
    }
    return std::string(fallback);
}

std::filesystem::path resolveTckFixturesDir() {
    if (const char* envDir = std::getenv("FYRE_TCK_DIR"); envDir != nullptr && *envDir != '\0') {
        const std::filesystem::path p(envDir);
        if (std::filesystem::is_directory(p / "fixtures")) {
            return p / "fixtures";
        }
        if (std::filesystem::is_directory(p / "wire")) {
            return p;
        }
    }
#ifdef FYRE_TCK_DEFAULT_DIR
    {
        const std::filesystem::path p(FYRE_TCK_DEFAULT_DIR);
        if (std::filesystem::is_directory(p / "fixtures")) {
            return p / "fixtures";
        }
    }
#endif
    return std::filesystem::current_path().parent_path() / "fyre-tck" / "fixtures";
}

std::optional<std::vector<uint8_t>> readBinaryFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        return std::nullopt;
    }
    const std::streamsize sz = ifs.tellg();
    if (sz < 0) {
        return std::nullopt;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (sz > 0 && !ifs.read(reinterpret_cast<char*>(buf.data()), sz)) {
        return std::nullopt;
    }
    return buf;
}

std::optional<std::string> readTextFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return std::nullopt;
    }
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

std::vector<uint8_t> hexToBytes(std::string_view hex) {
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    std::vector<uint8_t> out;
    out.reserve(hex.size() / 2u);
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = nib(hex[i]);
        const int lo = nib(hex[i + 1]);
        if (hi < 0 || lo < 0) return {};
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return out;
}

uint64_t parseU64Field(const JsonValue& obj, std::string_view key, std::string_view strKey = {}) {
    if (!strKey.empty()) {
        if (const auto* s = obj.field(strKey); s && s->asString() != nullptr) {
            try {
                return std::stoull(*s->asString());
            } catch (...) {
            }
        }
    }
    if (const auto* v = obj.field(key); v && v->asNumber().has_value()) {
        return static_cast<uint64_t>(*v->asNumber());
    }
    return 0;
}

SubtreeNode parseSubtreeFromJson(const JsonValue& j) {
    SubtreeNode n;
    n.id = parseU64Field(j, "id");
    if (const auto* k = j.field("kind"); k && k->asNumber().has_value()) {
        n.kind = static_cast<NodeKind>(static_cast<uint8_t>(*k->asNumber()));
    }
    n.tagName = strField(j, "tag_name");
    n.textValue = strField(j, "text_value");
    if (const auto* attrs = j.field("attributes"); attrs && attrs->asArray() != nullptr) {
        for (const auto& kv : *attrs->asArray()) {
            if (!kv.isObject()) continue;
            const auto* kk = kv.field("key");
            const auto* vv = kv.field("value");
            if (kk && vv && kk->asString() != nullptr && vv->asString() != nullptr) {
                n.attributes.push_back(KeyValue{*kk->asString(), *vv->asString()});
            }
        }
    }
    if (const auto* ch = j.field("children"); ch && ch->asArray() != nullptr) {
        for (const auto& c : *ch->asArray()) {
            n.children.push_back(parseSubtreeFromJson(c));
        }
    }
    return n;
}

ControlState parseControlStateFromJson(const JsonValue& j) {
    const std::string kind = strField(j, "kind");
    if (kind == "text") {
        const std::string val = strField(j, "value");
        std::optional<int32_t> sStart;
        std::optional<int32_t> sEnd;
        if (const auto* f = j.field("selection_start"); f && f->asNumber().has_value()) {
            sStart = static_cast<int32_t>(*f->asNumber());
        }
        if (const auto* f = j.field("selection_end"); f && f->asNumber().has_value()) {
            sEnd = static_cast<int32_t>(*f->asNumber());
        }
        return ControlState::text(val, sStart, sEnd);
    }
    if (kind == "checked") {
        return ControlState::checked(j.field("value") && j.field("value")->asBool().value_or(false));
    }
    return ControlState::none();
}

RenderCommit parseCommitFromJson(const JsonValue& j, TabId tabId = 1) {
    RenderCommit c;
    c.tabId = tabId;
    c.sequence = parseU64Field(j, "sequence", "sequence_str");
    if (const auto* ops = j.field("ops"); ops && ops->asArray() != nullptr) {
        for (const auto& oj : *ops->asArray()) {
            const std::string opName = strField(oj, "op");
            if (opName == "reset_document" && oj.field("root")) {
                c.ops.push_back(RenderOp::resetDocument(parseSubtreeFromJson(*oj.field("root"))));
            } else if (opName == "insert_subtree" && oj.field("node")) {
                std::optional<NodeId> prevSib;
                if (const auto* p = oj.field("previous_sibling_id"); p && p->asNumber().has_value()) {
                    prevSib = static_cast<NodeId>(*p->asNumber());
                }
                c.ops.push_back(RenderOp::insertSubtree(
                    parseU64Field(oj, "parent_id"),
                    prevSib,
                    parseSubtreeFromJson(*oj.field("node"))));
            } else if (opName == "remove_node") {
                c.ops.push_back(RenderOp::removeNode(parseU64Field(oj, "node_id")));
            } else if (opName == "set_attribute") {
                c.ops.push_back(RenderOp::setAttribute(
                    parseU64Field(oj, "node_id"),
                    strField(oj, "name"),
                    strField(oj, "value")));
            } else if (opName == "set_control_state" && oj.field("state")) {
                c.ops.push_back(RenderOp::setControlState(
                    parseU64Field(oj, "node_id"),
                    parseControlStateFromJson(*oj.field("state")),
                    parseU64Field(oj, "acknowledged_edit_revision")));
            }
        }
    }
    return c;
}

UrlContext parseUrlContextName(std::string_view name) {
    if (name == "navigation") return UrlContext::Navigation;
    if (name == "link") return UrlContext::Link;
    if (name == "share") return UrlContext::Share;
    if (name == "image") return UrlContext::Image;
    if (name == "font") return UrlContext::Font;
    return UrlContext::DeepLink;
}

void runWireFixtureSuite(const std::filesystem::path& fixturesDir) {
    const auto wireDir = fixturesDir / "wire";
    const auto manifestTxt = readTextFile(wireDir / "manifest.json");
    TCK_CHECK(manifestTxt.has_value());
    if (!manifestTxt) return;
    const auto manifest = parseJson(*manifestTxt);
    TCK_CHECK(manifest.has_value() && manifest->isObject());
    if (!manifest) return;

    const auto* validArr = manifest->field("valid") ? manifest->field("valid")->asArray() : nullptr;
    TCK_CHECK(validArr != nullptr && validArr->size() == 7);
    if (validArr) {
        for (const auto& entry : *validArr) {
            const std::string name = strField(entry, "name");
            const std::string binName = strField(entry, "bin");
            const std::string jsonName = strField(entry, "json");
            const std::string kind = strField(entry, "record_kind");
            const std::string expectedSha = strField(entry, "sha256");

            const auto raw = readBinaryFile(wireDir / binName);
            TCK_CHECK(raw.has_value());
            if (!raw) continue;
            const std::string actualSha = bridge::sha256Hex(std::string_view(
                reinterpret_cast<const char*>(raw->data()),
                raw->size()));
            TCK_CHECK(actualSha == expectedSha);

            const auto expTxt = readTextFile(wireDir / jsonName);
            TCK_CHECK(expTxt.has_value());
            const auto expected = expTxt ? parseJson(*expTxt) : std::nullopt;
            TCK_CHECK(expected.has_value());
            if (!expected) continue;

            if (kind == "RenderCommit") {
                const auto res = decodeRenderCommit(*raw);
                TCK_CHECK(res.ok());
                if (!res.ok()) continue;
                const auto& c = *res.value;
                if (name == "render_commit_u64_max") {
                    TCK_CHECK(c.tabId == std::numeric_limits<uint64_t>::max());
                    TCK_CHECK(c.sequence == std::numeric_limits<uint64_t>::max());
                    TCK_CHECK(c.ops.size() == 2);
                    TCK_CHECK(c.ops[0].subtree.id == std::numeric_limits<uint64_t>::max());
                    TCK_CHECK(c.ops[1].acknowledgedEditRevision == std::numeric_limits<uint64_t>::max());
                } else if (name == "deep_tree_2000") {
                    TCK_CHECK(c.ops.size() == 1 && c.ops[0].tag == RenderOpTag::ResetDocument);
                    const SubtreeNode* cur = &c.ops[0].subtree;
                    size_t depth = 0;
                    while (!cur->children.empty()) {
                        cur = &cur->children[0];
                        ++depth;
                    }
                    TCK_CHECK(depth == 2000);
                    TCK_CHECK(cur->id == 2001);
                    TCK_CHECK(cur->textValue == "deep-leaf-2000");
                } else {
                    TCK_CHECK(c.tabId == parseU64Field(*expected, "tab_id"));
                    TCK_CHECK(c.sequence == parseU64Field(*expected, "sequence"));
                    const auto* stArr = expected->field("style_table")->asArray();
                    const auto* opsArr = expected->field("ops")->asArray();
                    TCK_CHECK(stArr && c.styleTable.size() == stArr->size());
                    TCK_CHECK(opsArr && c.ops.size() == opsArr->size());
                }
            } else if (kind == "InputEventBundle") {
                const auto res = decodeInputEventBundle(*raw);
                TCK_CHECK(res.ok());
                if (!res.ok()) continue;
                TCK_CHECK(res.value->size() == static_cast<size_t>(*expected->field("count")->asNumber()));
                const auto* evArr = expected->field("events")->asArray();
                TCK_CHECK(evArr != nullptr && evArr->size() == res.value->size());
                for (size_t i = 0; evArr && i < res.value->size(); ++i) {
                    const uint8_t expTag = static_cast<uint8_t>(*(*evArr)[i].field("tag")->asNumber());
                    TCK_CHECK(static_cast<uint8_t>((*res.value)[i].tag) == expTag);
                }
            } else if (kind == "FontFacePayload") {
                const auto res = decodeFontFacePayload(*raw);
                TCK_CHECK(res.ok());
                if (!res.ok()) continue;
                TCK_CHECK(res.value->nodeId == parseU64Field(*expected, "node_id"));
                TCK_CHECK(res.value->family == strField(*expected, "family"));
                TCK_CHECK(res.value->weight == static_cast<uint16_t>(*expected->field("weight")->asNumber()));
                TCK_CHECK(res.value->fontBytes.has_value());
                TCK_CHECK(*res.value->fontBytes == hexToBytes(strField(*expected, "font_bytes_hex")));
            } else if (kind == "CSSEnv") {
                const auto res = decodeCssEnv(*raw);
                TCK_CHECK(res.ok());
                if (!res.ok()) continue;
                TCK_CHECK(res.value->safeAreaTop == *expected->field("safe_area_top")->asNumber());
                TCK_CHECK(res.value->safeAreaRight == *expected->field("safe_area_right")->asNumber());
                TCK_CHECK(res.value->safeAreaBottom == *expected->field("safe_area_bottom")->asNumber());
                TCK_CHECK(res.value->safeAreaLeft == *expected->field("safe_area_left")->asNumber());
                TCK_CHECK(res.value->keyboardHeight == *expected->field("keyboard_height")->asNumber());
            } else if (kind == "DialectManifest") {
                const auto res = decodeDialectManifest(*raw);
                TCK_CHECK(res.ok());
                if (!res.ok()) continue;
                TCK_CHECK(res.value->dialect == strField(*expected, "dialect"));
                const auto* elArr = expected->field("elements")->asArray();
                TCK_CHECK(elArr && res.value->elements.size() == elArr->size());
            } else {
                TCK_CHECK(false);
            }
        }
    }

    const auto* invalidArr = manifest->field("invalid") ? manifest->field("invalid")->asArray() : nullptr;
    TCK_CHECK(invalidArr != nullptr && invalidArr->size() == 8);
    if (invalidArr) {
        for (const auto& entry : *invalidArr) {
            const std::string binName = strField(entry, "bin");
            const std::string kind = strField(entry, "record_kind");
            std::unordered_set<std::string> allowedErrs;
            if (const auto* errArr = entry.field("expected_errors")->asArray()) {
                for (const auto& e : *errArr) {
                    if (e.asString()) allowedErrs.insert(*e.asString());
                }
            }
            const auto raw = readBinaryFile(wireDir / binName);
            TCK_CHECK(raw.has_value());
            if (!raw) continue;

            if (kind == "RenderCommit") {
                const auto res = decodeRenderCommit(*raw);
                TCK_CHECK(!res.ok());
                TCK_CHECK(allowedErrs.contains(std::string(wireErrorName(res.error))));
            } else if (kind == "InputEvent") {
                const auto res = decodeInputEvent(*raw);
                TCK_CHECK(!res.ok());
                TCK_CHECK(allowedErrs.contains(std::string(wireErrorName(res.error))));
            } else {
                TCK_CHECK(false);
            }
        }
    }
}

void runStoreAtomicitySuite(const std::filesystem::path& fixturesDir) {
    const auto txt = readTextFile(fixturesDir / "store" / "sequence_and_atomicity.json");
    TCK_CHECK(txt.has_value());
    if (!txt) return;
    const auto doc = parseJson(*txt);
    const auto* casesArr = (doc && doc->field("cases")) ? doc->field("cases")->asArray() : nullptr;
    TCK_CHECK(casesArr != nullptr);
    if (!casesArr) return;

    FyreDiagnostics diag;
    diag.setMirrorToStderr(false);
    diag.setMinimumSeverity(DiagnosticSeverity::Warning);

    for (const auto& c : *casesArr) {
        const std::string id = strField(c, "id");
        if (id == "seq_zero_rejected") {
            imgui::FyreNodeStore store;
            const auto& commits = *c.field("commits")->asArray();
            const auto res = store.applyCommitEx(parseCommitFromJson(commits[0]), &diag);
            TCK_CHECK(!res.applied && res.needsResync);
            TCK_CHECK(res.diagnosticCode == "FYRE-BRIDGE-001");
            TCK_CHECK(store.lastAppliedSequence() == 0);
            TCK_CHECK(store.nodeCount() == 0);
        } else if (id == "seq_duplicate_ignored") {
            imgui::FyreNodeStore store;
            const auto& commits = *c.field("commits")->asArray();
            const auto r1 = store.applyCommitEx(parseCommitFromJson(commits[0]), &diag);
            const auto r2 = store.applyCommitEx(parseCommitFromJson(commits[1]), &diag);
            TCK_CHECK(r1.applied);
            TCK_CHECK(r2.ignoredDuplicate && !r2.needsResync);
            TCK_CHECK(store.lastAppliedSequence() == 1);
            TCK_CHECK(store.findNode(1) && store.findNode(1)->attribute("title") == std::optional<std::string_view>("first"));
        } else if (id == "seq_gap_rejected_no_mutation") {
            imgui::FyreNodeStore store;
            const auto& commits = *c.field("commits")->asArray();
            const auto r1 = store.applyCommitEx(parseCommitFromJson(commits[0]), &diag);
            const auto r2 = store.applyCommitEx(parseCommitFromJson(commits[1]), &diag);
            TCK_CHECK(r1.applied);
            TCK_CHECK(!r2.applied && r2.needsResync && r2.diagnosticCode == "FYRE-BRIDGE-001");
            TCK_CHECK(store.lastAppliedSequence() == 1);
            TCK_CHECK(store.findNode(1) && store.findNode(1)->attribute("state") == std::optional<std::string_view>("clean"));
        } else if (id == "seq_u64_max_wraps_to_1") {
            imgui::FyreNodeStore store;
            RenderCommit init;
            init.tabId = 1;
            init.sequence = std::numeric_limits<uint64_t>::max();
            init.ops.push_back(RenderOp::resetDocument(parseSubtreeFromJson(*c.field("initial_tree"))));
            TCK_CHECK(store.applyCommitEx(init, &diag).applied);
            TCK_CHECK(store.lastAppliedSequence() == std::numeric_limits<uint64_t>::max());

            const auto& steps = *c.field("steps")->asArray();
            const auto rZero = store.applyCommitEx(parseCommitFromJson(*steps[0].field("commit")), &diag);
            TCK_CHECK(!rZero.applied && rZero.diagnosticCode == "FYRE-BRIDGE-001");
            TCK_CHECK(store.lastAppliedSequence() == std::numeric_limits<uint64_t>::max());
            TCK_CHECK(store.findNode(1)->attribute("step") == std::optional<std::string_view>("max"));

            const auto rOne = store.applyCommitEx(parseCommitFromJson(*steps[1].field("commit")), &diag);
            TCK_CHECK(rOne.applied && !rOne.ignoredDuplicate);
            TCK_CHECK(store.lastAppliedSequence() == 1);
            TCK_CHECK(store.findNode(1)->attribute("step") == std::optional<std::string_view>("wrapped-1"));
        } else if (id == "atomic_batch_rollback_duplicate_id") {
            imgui::FyreNodeStore store;
            TCK_CHECK(store.applyCommitEx(parseCommitFromJson(*c.field("setup_commit")), &diag).applied);
            const auto rFail = store.applyCommitEx(parseCommitFromJson(*c.field("failing_commit")), &diag);
            TCK_CHECK(!rFail.applied && rFail.needsResync && rFail.diagnosticCode == "FYRE-BRIDGE-001");
            TCK_CHECK(store.lastAppliedSequence() == 1);
            TCK_CHECK(store.findNode(1) && !store.findNode(1)->hasAttribute("k"));
            TCK_CHECK(store.findNode(1)->childIds.empty());
        } else if (id == "atomic_batch_rollback_cycle") {
            for (const auto& sub : *c.field("subcases")->asArray()) {
                imgui::FyreNodeStore store;
                TCK_CHECK(store.applyCommitEx(parseCommitFromJson(*c.field("setup_commit")), &diag).applied);
                const auto rFail = store.applyCommitEx(parseCommitFromJson(*sub.field("failing_commit")), &diag);
                TCK_CHECK(!rFail.applied && rFail.diagnosticCode == "FYRE-BRIDGE-001");
                TCK_CHECK(store.lastAppliedSequence() == 1);
                TCK_CHECK(store.findNode(2) && !store.findNode(2)->hasAttribute("mutated"));
                TCK_CHECK(store.findNode(3) == nullptr && store.findNode(10) == nullptr);
            }
        } else if (id == "unidirectional_no_local_attr_mutation") {
            imgui::FyreNodeStore store;
            SubtreeNode root;
            root.id = 4;
            root.kind = NodeKind::Element;
            root.tagName = "InputText";
            root.setAttribute("value", "initial");
            root.setAttribute("data-open", "false");
            root.controlState = ControlState::text("initial", 7, 7);
            RenderCommit init;
            init.tabId = 1;
            init.sequence = 1;
            init.ops.push_back(RenderOp::resetDocument(root));
            TCK_CHECK(store.applyCommitEx(init, &diag).applied);

            for (const auto& le : *c.field("local_edits")->asArray()) {
                const uint64_t expectedRev = parseU64Field(le, "edit_revision");
                const std::string text = strField(le, "text");
                const auto& sel = *le.field("selection_utf16")->asArray();
                const int32_t s0 = static_cast<int32_t>(*sel[0].asNumber());
                const int32_t s1 = static_cast<int32_t>(*sel[1].asNumber());
                const uint64_t rev = store.recordLocalControlEdit(4, ControlState::text(text, s0, s1));
                TCK_CHECK(rev == expectedRev);
            }

            TCK_CHECK(store.findNode(4)->attribute("value") == std::optional<std::string_view>("initial"));
            TCK_CHECK(store.findNode(4)->attribute("data-open") == std::optional<std::string_view>("false"));

            uint64_t seq = 2;
            for (const auto& step : *c.field("reconciliation_steps")->asArray()) {
                const auto& inc = *step.field("incoming_op");
                RenderCommit cm;
                cm.tabId = 1;
                cm.sequence = seq++;
                cm.ops.push_back(RenderOp::setControlState(
                    parseU64Field(inc, "node_id"),
                    parseControlStateFromJson(*inc.field("state")),
                    parseU64Field(inc, "acknowledged_edit_revision")));
                TCK_CHECK(store.applyCommitEx(cm, &diag).applied);
                const auto& disp = store.findNode(4)->displayedControlState();
                TCK_CHECK(disp.textValue == strField(step, "expected_displayed_text"));
                const auto& expSel = *step.field("expected_selection_utf16")->asArray();
                const int32_t es0 = static_cast<int32_t>(*expSel[0].asNumber());
                const int32_t es1 = static_cast<int32_t>(*expSel[1].asNumber());
                TCK_CHECK(disp.selectionStart == std::optional<int32_t>(es0));
                TCK_CHECK(disp.selectionEnd == std::optional<int32_t>(es1));
            }
        }
    }
}

void runSecurityUrlSuite(const std::filesystem::path& fixturesDir) {
    const auto txt = readTextFile(fixturesDir / "security" / "url_and_injection.json");
    TCK_CHECK(txt.has_value());
    if (!txt) return;
    const auto doc = parseJson(*txt);
    TCK_CHECK(doc.has_value());
    if (!doc) return;

    for (const auto& vec : *doc->field("url_vectors")->asArray()) {
        const std::string url = strField(vec, "url");
        for (const auto& ctxVal : *vec.field("allowed_contexts")->asArray()) {
            const auto ctx = parseUrlContextName(*ctxVal.asString());
            const auto sanitized = SafeAttributes::sanitizeUrl(url, ctx);
            TCK_CHECK(sanitized.has_value());
        }
        for (const auto& ctxVal : *vec.field("denied_contexts")->asArray()) {
            const auto ctx = parseUrlContextName(*ctxVal.asString());
            const auto sanitized = SafeAttributes::sanitizeUrl(url, ctx);
            TCK_CHECK(!sanitized.has_value());
        }
    }

    const auto* fontExt = doc->field("font_extension_allowlist");
    TCK_CHECK(fontExt != nullptr);
    if (fontExt) {
        for (const auto& okExt : *fontExt->field("allowed")->asArray()) {
            TCK_CHECK(bridge::isSafeFontExtension(*okExt.asString()));
        }
        for (const auto& badExt : *fontExt->field("denied")->asArray()) {
            TCK_CHECK(!bridge::isSafeFontExtension(*badExt.asString()));
        }
    }
}

void runCapabilitiesSchemaSuite(const std::filesystem::path& fixturesDir) {
    const auto txt = readTextFile(fixturesDir / "capabilities" / "schemas.json");
    TCK_CHECK(txt.has_value());
    if (!txt) return;
    const auto doc = parseJson(*txt);
    TCK_CHECK(doc.has_value());
    if (!doc) return;

    auto host = std::make_shared<LocalVmlMockHost>(imgui::kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);

    auto haptics = std::make_shared<ImGuiHapticsCapability>();
    auto geo = std::make_shared<FyreLocationCapability>();
    auto motion = std::make_shared<FyreMotionCapability>();
    auto notifs = std::make_shared<FyreNotificationsCapability>();

    TCK_CHECK(engine.registerCapability(haptics));
    TCK_CHECK(engine.registerCapability(geo));
    TCK_CHECK(engine.registerCapability(motion));
    TCK_CHECK(engine.registerCapability(notifs));

    TCK_CHECK(engine.start() == Status::Ok);
    const auto manifest = host->queryDialectManifest();
    TCK_CHECK(manifest.has_value());
    std::unordered_set<std::string> manifestCaps(manifest->capabilityIds.begin(), manifest->capabilityIds.end());
    for (const auto& cid : *doc->field("canonical_ids")->asArray()) {
        TCK_CHECK(manifestCaps.contains(*cid.asString()));
    }
    for (const auto& badId : *doc->field("forbidden_alias_ids")->asArray()) {
        TCK_CHECK(!manifestCaps.contains(*badId.asString()));
        std::string out;
        TCK_CHECK(host->invokeCapability(*badId.asString(), "read", "{}", out) == Status::InvalidArgument);
    }

    // 1. fyre.clipboard
    std::string out;
    TCK_CHECK(host->invokeCapability("fyre.clipboard", "write", "{\"text\":\"tck-clip\"}", out) == Status::Ok);
    auto j = parseJson(out);
    TCK_CHECK(j && j->field("ok") && j->field("ok")->asBool() == std::optional<bool>(true));
    TCK_CHECK(host->invokeCapability("fyre.clipboard", "read", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && strField(*j, "text") == "tck-clip");

    // 2. fyre.filePicker
    engine.filePickerCapability()->setPickHandler([](const FilePickerRequest&) {
        return std::vector<std::string>{"/sandbox/report.vml"};
    });
    TCK_CHECK(host->invokeCapability("fyre.filePicker", "pick", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && j->field("files") && j->field("files")->asArray() && j->field("files")->asArray()->size() == 1);
    TCK_CHECK(j->field("cancelled") && j->field("cancelled")->asBool() == std::optional<bool>(false));
    const auto* fpForbidden = doc->field("capabilities")->field("fyre.filePicker")->field("forbidden_methods")->asArray();
    for (const auto& fm : *fpForbidden) {
        TCK_CHECK(host->invokeCapability("fyre.filePicker", *fm.asString(), "{\"path\":\"/\"}", out) == Status::Ok);
        auto errJ = parseJson(out);
        TCK_CHECK(errJ && errJ->field("error") != nullptr);
    }

    // 3. fyre.share
    TCK_CHECK(host->invokeCapability("fyre.share", "share", "{\"title\":\"Fyre\",\"url\":\"https://fyre.dev\"}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && j->field("shared") && j->field("shared")->asBool() == std::optional<bool>(true));
    for (const char* badUrl : {
             "file:///etc/passwd",
             "javascript:alert(1)",
             "vbscript:msgbox(1)",
             "intent://scan/#Intent;end",
             "content://settings/secure",
             "data:text/html,<script>1</script>"}) {
        TCK_CHECK(host->invokeCapability("fyre.share", "share", std::string("{\"url\":\"") + badUrl + "\"}", out) == Status::Ok);
        auto errJ = parseJson(out);
        TCK_CHECK(errJ && errJ->field("error") != nullptr);
    }

    // 4. fyre.haptics: without adapter returns {ok:false}; with adapter returns {ok:true} for all 7 allowed_styles
    TCK_CHECK(host->invokeCapability("fyre.haptics", "trigger", "{\"style\":\"light\"}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && j->field("ok") && j->field("ok")->asBool() == std::optional<bool>(false));
    haptics->setAdapter([](std::string_view) { return true; });
    const auto* allowedStyles = doc->field("capabilities")->field("fyre.haptics")->field("methods")->field("trigger")->field("allowed_styles")->asArray();
    for (const auto& st : *allowedStyles) {
        TCK_CHECK(host->invokeCapability("fyre.haptics", "trigger", "{\"style\":\"" + *st.asString() + "\"}", out) == Status::Ok);
        j = parseJson(out);
        TCK_CHECK(j && j->field("ok") && j->field("ok")->asBool() == std::optional<bool>(true));
    }
    TCK_CHECK(host->invokeCapability("fyre.haptics", "trigger", "{\"style\":\"invalid_boom\"}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && j->field("error") != nullptr);

    // 5. fyre.geolocation
    TCK_CHECK(host->invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && strField(*j, "error") == "unavailable");
    geo->setProvider([]() { return makeGeoPos(std::numeric_limits<double>::quiet_NaN(), 0.0, 5.0, 1700000000.0); });
    TCK_CHECK(host->invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && strField(*j, "error") == "unavailable");
    geo->setProvider([]() { return makeGeoPos(42.3601, -71.0589, 8.5, 1734190000.0); });
    TCK_CHECK(host->invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && j->field("latitude") && j->field("longitude") && j->field("accuracy") && j->field("timestamp"));

    // 6. fyre.motion
    TCK_CHECK(host->invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && strField(*j, "error") == "unavailable");
    motion->setProvider([]() {
        return MotionSample{std::numeric_limits<double>::infinity(), 0, -9.8, 0, 0, 0, 0, 0, 0, 100.0};
    });
    TCK_CHECK(host->invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && strField(*j, "error") == "unavailable");
    motion->setProvider([]() {
        return MotionSample{0.1, 0.2, -9.8, 0.01, 0.02, 0.03, 0.0, 0.0, 0.0, 1734190000.0};
    });
    TCK_CHECK(host->invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && j->field("acceleration") && j->field("acceleration")->field("x")
              && j->field("acceleration")->field("y") && j->field("acceleration")->field("z"));
    TCK_CHECK(j && j->field("rotationRate") && j->field("rotationRate")->field("alpha")
              && j->field("rotationRate")->field("beta") && j->field("rotationRate")->field("gamma"));
    TCK_CHECK(j && j->field("timestamp"));

    // 7. fyre.notifications
    TCK_CHECK(host->invokeCapability("fyre.notifications", "post", "{\"title\":\"Hi\"}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && j->field("delivered") && j->field("delivered")->asBool() == std::optional<bool>(false));
    TCK_CHECK(j && strField(*j, "error") == "permission_denied");
    notifs->setPermissionHandler([]() { return PermissionStatus::Granted; });
    TCK_CHECK(host->invokeCapability("fyre.notifications", "requestPermission", "{}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && strField(*j, "status") == "granted");
    TCK_CHECK(host->invokeCapability("fyre.notifications", "post", "{\"title\":\"Ready\",\"body\":\"OK\"}", out) == Status::Ok);
    j = parseJson(out);
    TCK_CHECK(j && j->field("delivered") && j->field("delivered")->asBool() == std::optional<bool>(true));

    engine.shutdown();
}

void runVssConformanceSuite(const std::filesystem::path& fixturesDir) {
    const auto txt = readTextFile(fixturesDir / "vss" / "vss_conformance.json");
    TCK_CHECK(txt.has_value());
    if (!txt) return;
    const auto doc = parseJson(*txt);
    const auto* casesArr = (doc && doc->field("cases")) ? doc->field("cases")->asArray() : nullptr;
    TCK_CHECK(casesArr != nullptr);
    if (!casesArr) return;

    auto resolveCase = [](std::string_view vml,
                          std::string_view vss,
                          const DialectCapabilities& caps,
                          const SupportsProbeFn& probe = {}) {
        NodeId nextId = 1;
        auto env = bridge::parseVmlEnvelope(vml, nextId);
        TCK_CHECK(env.has_value());
        VssResolveRequest req;
        if (env) req.root = env->root;
        req.stylesheets.push_back(VssStylesheetSource{"/styles/app.vss", "text/vss", std::string(vss)});
        req.capabilities = caps;
        auto res = bridge::resolveVss(req, probe);
        TCK_CHECK(res.has_value());
        return std::pair<std::optional<VmlEnvelopeResult>, std::optional<VssResolveResult>>{std::move(env), std::move(res)};
    };

    auto stylesForAttrId = [](const SubtreeNode& root, const VssResolveResult& res, std::string_view attrId) {
        std::vector<const SubtreeNode*> stack{&root};
        NodeId foundId = 0;
        while (!stack.empty()) {
            const SubtreeNode* cur = stack.back();
            stack.pop_back();
            if (cur->attribute("id") == std::optional<std::string_view>(attrId)) {
                foundId = cur->id;
                break;
            }
            for (const auto& ch : cur->children) stack.push_back(&ch);
        }
        std::vector<std::string> out;
        if (foundId == 0) return out;
        for (const auto& [nid, idxs] : res.nodeStyleIndices) {
            if (nid == foundId) {
                for (uint32_t idx : idxs) {
                    if (idx < res.styleTable.size()) out.push_back(res.styleTable[idx]);
                }
            }
        }
        return out;
    };

    for (const auto& c : *casesArr) {
        const std::string id = strField(c, "id");
        if (id == "pascal_case_link_and_title_styled") {
            DialectCapabilities caps;
            caps.dialect = "swiftui";
            caps.supportedElements = {"VStack", "Title", "Link"};
            caps.supportedModifiers = {"font", "foregroundStyle"};
            auto [env, res] = resolveCase(strField(c, "vml"), strField(c, "vss"), caps);
            if (env && res) {
                TCK_CHECK(env->title == std::optional<std::string>("Envelope Title"));
                TCK_CHECK(stylesForAttrId(env->root, *res, "card-title") == std::vector<std::string>{"font(.headline)"});
                TCK_CHECK(stylesForAttrId(env->root, *res, "docs-link") == std::vector<std::string>{"foregroundStyle(#007AFF)"});
            }
        } else if (id == "boolean_attr_false_and_zero") {
            DialectCapabilities caps;
            caps.dialect = "dear-imgui";
            caps.supportedElements = {"VStack", "Button"};
            caps.supportedModifiers = {"opacity"};
            auto [env, res] = resolveCase(strField(c, "vml"), strField(c, "vss"), caps);
            if (env && res) {
                for (const auto& [bid, expVal] : *c.field("expected")->field("resolved_styles_by_id")->asObject()) {
                    std::vector<std::string> expVec;
                    for (const auto& s : *expVal.asArray()) expVec.push_back(*s.asString());
                    TCK_CHECK(stylesForAttrId(env->root, *res, bid) == expVec);
                }
            }
        } else if (id == "attr_one_way_read_and_fallback") {
            DialectCapabilities caps;
            caps.dialect = "dear-imgui";
            caps.supportedElements = {"VStack", "Text"};
            caps.supportedModifiers = {"foregroundStyle"};
            auto [env, res] = resolveCase(strField(c, "vml"), strField(c, "vss"), caps);
            if (env && res) {
                TCK_CHECK(stylesForAttrId(env->root, *res, "custom") == std::vector<std::string>{"foregroundStyle(#FF3B30)"});
                TCK_CHECK(stylesForAttrId(env->root, *res, "fallback") == std::vector<std::string>{"foregroundStyle(#007AFF)"});
            }
            ImGuiModifierParser parser;
            FyreDiagnostics diag;
            diag.setMirrorToStderr(false);
            diag.setMinimumSeverity(DiagnosticSeverity::Warning);
            const auto sCustom = parser.resolveStatements("Text", {"textColor(attr(accent type(<color>), #007AFF))"}, {{"accent", "#FF3B30"}}, 1, nullptr, &diag);
            const auto sFallback = parser.resolveStatements("Text", {"textColor(attr(accent type(<color>), #007AFF))"}, {}, 1, nullptr, &diag);
            TCK_CHECK(sCustom.textColor.has_value() && sCustom.textColor->r > 0.9f && sCustom.textColor->b < 0.25f);
            TCK_CHECK(sFallback.textColor.has_value() && sFallback.textColor->b > 0.9f && sFallback.textColor->r < 0.1f);
            const auto badDollar = parser.parseChain(".sheet(isPresented: $modalOpen)", 1, &diag);
            TCK_CHECK(badDollar.hadBudgetOrSyntaxError);
        } else if (id == "var_cycle_and_bomb_cap") {
            DialectCapabilities caps;
            caps.dialect = "dear-imgui";
            caps.supportedElements = {"VStack", "Text"};
            caps.supportedModifiers = {"padding", "cornerRadius", "accessibilityLabel"};
            for (const auto& sub : *c.field("subcases")->asArray()) {
                auto [env, res] = resolveCase(strField(sub, "vml"), strField(sub, "vss"), caps);
                if (env && res) {
                    TCK_CHECK(!res->diagnostics.empty());
                    for (const auto& [nid, expVal] : *sub.field("expected")->field("resolved_styles_by_id")->asObject()) {
                        std::vector<std::string> expVec;
                        for (const auto& s : *expVal.asArray()) expVec.push_back(*s.asString());
                        TCK_CHECK(stylesForAttrId(env->root, *res, nid) == expVec);
                    }
                }
            }
        } else if (id == "supports_modifier_probe") {
            FyreElementRegistry reg;
            reg.freeze();
            DialectCapabilities caps = reg.buildDialectCapabilities();
            auto [env, res] = resolveCase(strField(c, "vml"), strField(c, "vss"), caps, reg.makeSupportsProbe());
            if (env && res) {
                TCK_CHECK(stylesForAttrId(env->root, *res, "box") == (std::vector<std::string>{"padding(12)", "cornerRadius(8)"}));
            }
        }
    }
}

} // namespace

int main() {
    const auto fixturesDir = resolveTckFixturesDir();
    if (!std::filesystem::is_directory(fixturesDir)) {
        std::cerr << "TCK ERROR: fixtures directory not found at " << fixturesDir << "\n";
        return 1;
    }

    runWireFixtureSuite(fixturesDir);
    runStoreAtomicitySuite(fixturesDir);
    runSecurityUrlSuite(fixturesDir);
    runCapabilitiesSchemaSuite(fixturesDir);
    runVssConformanceSuite(fixturesDir);

    if (g_failures > 0) {
        std::cerr << "fyre_dear_imgui_tck_test FAILED (" << g_failures << " failure(s) out of " << g_checks << " checks).\n";
        return 1;
    }
    std::cout << "fyre_dear_imgui_tck_test PASSED (" << g_checks << " conformance checks across wire, store, security, capabilities, and VSS).\n";
    return 0;
}
