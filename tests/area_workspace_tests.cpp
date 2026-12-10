// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Final Effect 3D Contributors
#include "finaleffect/app/workspace_manager.hpp"
#include "finaleffect/app/editor_controller.hpp"
#include "finaleffect/rendering/software_render_device.hpp"
#include "finaleffect/app/starter_scene.hpp"
#include "finaleffect/project/project.hpp"
#include "finaleffect/platform/paths.hpp"
#include "test_harness.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
using namespace finaleffect;
using project::AreaLayout;
using project::AreaAxis;
using project::AreaRect;
using project::WorkspacePanelId;
using project::JsonValue;
using project::JsonObject;
using project::JsonArray;

std::string snapshot(const AreaLayout& layout) {
    return project::writeJson(layout.toJson(), false).value();
}

FE_TEST(AreaWorkspace, SplitResizeCloseAndStableIds) {
    AreaLayout layout;
    FE_EXPECT_TRUE(layout.validate());
    FE_EXPECT_TRUE(!layout.close(1));
    const auto right = layout.split(1, AreaAxis::Horizontal, WorkspacePanelId::Properties);
    FE_EXPECT_TRUE(right);
    const auto retained = layout.root().children[0].id;
    FE_EXPECT_TRUE(layout.resize(1, 0.7f));
    const auto below = layout.split(right.value(), AreaAxis::Vertical, WorkspacePanelId::Timeline);
    FE_EXPECT_TRUE(below);
    FE_EXPECT_TRUE(layout.find(retained) != nullptr);
    FE_EXPECT_TRUE(layout.focus(below.value()));
    FE_EXPECT_TRUE(layout.close(below.value()));
    FE_EXPECT_TRUE(layout.find(retained) != nullptr);
    FE_EXPECT_TRUE(layout.validate());
    FE_EXPECT_TRUE(layout.close(layout.root().children[1].id));
    FE_EXPECT_EQ(layout.root().id, retained);
    FE_EXPECT_TRUE(!layout.close(retained));
    FE_EXPECT_TRUE(layout.validate());
}

FE_TEST(AreaWorkspace, TabsMoveAndMaximizeRestore) {
    AreaLayout layout;
    FE_EXPECT_TRUE(layout.addTab(1, WorkspacePanelId::Console));
    FE_EXPECT_TRUE(layout.selectTab(1, 0));
    const auto second = layout.split(1, AreaAxis::Horizontal, WorkspacePanelId::Properties).value();
    const auto first = layout.root().children[0].id;
    FE_EXPECT_TRUE(layout.moveTab(first, 1, second));
    FE_EXPECT_EQ(layout.find(first)->tabs.size(), std::size_t{1});
    FE_EXPECT_EQ(layout.find(second)->tabs.size(), std::size_t{2});
    FE_EXPECT_TRUE(layout.toggleMaximize(second));
    const AreaRect bounds{15, 25, 1366, 768};
    const auto maximized = layout.compute(bounds);
    FE_EXPECT_EQ(maximized.leaves.size(), std::size_t{1});
    FE_EXPECT_NEAR(maximized.leaves[0].rect.width, 1366.0f, 0.001f);
    FE_EXPECT_EQ(layout.hitTest(bounds, 20, 30).value(), second);
    FE_EXPECT_TRUE(layout.toggleMaximize(second));
    FE_EXPECT_EQ(layout.compute(bounds).leaves.size(), std::size_t{2});
    FE_EXPECT_TRUE(layout.moveTab(first, 0, second)); // empty source collapses
    FE_EXPECT_EQ(layout.root().id, second);
    FE_EXPECT_EQ(layout.focusedArea(), second);
    FE_EXPECT_EQ(layout.root().tabs.size(), std::size_t{3});
    FE_EXPECT_TRUE(layout.validate());
}

FE_TEST(AreaWorkspace, InvalidOperationsAreTransactional) {
    AreaLayout layout;
    const auto before = snapshot(layout);
    FE_EXPECT_TRUE(!layout.split(999, AreaAxis::Horizontal, WorkspacePanelId::Timeline));
    FE_EXPECT_TRUE(!layout.split(1, static_cast<AreaAxis>(99), WorkspacePanelId::Timeline));
    FE_EXPECT_TRUE(!layout.addTab(1, WorkspacePanelId::Viewport3D));
    FE_EXPECT_TRUE(!layout.addTab(1, static_cast<WorkspacePanelId>(255)));
    FE_EXPECT_TRUE(!layout.selectTab(1, 99));
    FE_EXPECT_TRUE(!layout.moveTab(1, 0, 1));
    FE_EXPECT_TRUE(!layout.toggleMaximize(99));
    FE_EXPECT_TRUE(!layout.focus(0));
    FE_EXPECT_EQ(snapshot(layout), before);
    FE_EXPECT_TRUE(layout.split(1, AreaAxis::Horizontal, WorkspacePanelId::Timeline));
    const auto after = snapshot(layout);
    FE_EXPECT_TRUE(!layout.resize(1, std::numeric_limits<float>::quiet_NaN()));
    FE_EXPECT_TRUE(!layout.resize(1, std::numeric_limits<float>::infinity()));
    FE_EXPECT_TRUE(!layout.resize(1, -1));
    FE_EXPECT_TRUE(!layout.resize(1, 1));
    FE_EXPECT_TRUE(!layout.focus(1)); // split nodes cannot receive editor focus
    FE_EXPECT_TRUE(!layout.close(1));
    FE_EXPECT_EQ(snapshot(layout), after);
}

FE_TEST(AreaWorkspace, ResponsiveGeometryAndHitTesting) {
    auto imported = AreaLayout::fromLegacy(project::WorkspaceState{});
    FE_EXPECT_TRUE(imported);
    const auto& layout = imported.value();
    for (const auto bounds : {AreaRect{0, 0, 1366, 768}, AreaRect{0, 0, 1920, 1080},
                             AreaRect{0, 0, 2560, 1440}, AreaRect{10, 20, 100, 40}, AreaRect{0, 0, 1, 1}}) {
        const auto geo = layout.compute(bounds);
        double covered = 0;
        for (const auto& leaf : geo.leaves) {
            FE_EXPECT_TRUE(leaf.rect.width >= 0 && leaf.rect.height >= 0);
            covered += static_cast<double>(leaf.rect.width) * leaf.rect.height;
            if (leaf.rect.width > 0 && leaf.rect.height > 0) {
                FE_EXPECT_EQ(layout.hitTest(bounds, leaf.rect.x + leaf.rect.width / 2,
                                            leaf.rect.y + leaf.rect.height / 2).value(), leaf.id);
            }
            for (const auto& other : geo.leaves) {
                if (leaf.id == other.id) continue;
                const auto overlap_w = std::min(leaf.rect.x + leaf.rect.width, other.rect.x + other.rect.width) - std::max(leaf.rect.x, other.rect.x);
                const auto overlap_h = std::min(leaf.rect.y + leaf.rect.height, other.rect.y + other.rect.height) - std::max(leaf.rect.y, other.rect.y);
                FE_EXPECT_TRUE(overlap_w < 0.01f || overlap_h < 0.01f);
            }
        }
        for (const auto& split : geo.splitters) {
            covered += static_cast<double>(split.rect.width) * split.rect.height;
            FE_EXPECT_TRUE(!layout.hitTest(bounds, split.rect.x + split.rect.width / 2,
                                           split.rect.y + split.rect.height / 2));
        }
        FE_EXPECT_NEAR(covered, static_cast<double>(bounds.width) * bounds.height, 1.0);
    }
    FE_EXPECT_TRUE(layout.compute({0, 0, -1, 100}).leaves.empty());
    FE_EXPECT_TRUE(layout.compute({0, 0, std::numeric_limits<float>::infinity(), 100}).leaves.empty());
}

FE_TEST(AreaWorkspace, LegacyMigrationAndManagerOptIn) {
    app::WorkspaceManager wm;
    FE_EXPECT_TRUE(!wm.areaLayout());
    const auto legacy_geometry = wm.computeDockLayout(1920, 1080);
    FE_EXPECT_TRUE(wm.enableAreaLayout());
    const auto geo = wm.areaLayout()->compute({0, 0, 1920, 1080});
    FE_EXPECT_EQ(geo.leaves.size(), std::size_t{4});
    const auto& tree = *wm.areaLayout();
    FE_EXPECT_EQ(tree.find(tree.hitTest({0, 0, 1920, 1080}, 50, 50).value())->tabs.front(), WorkspacePanelId::SceneOutliner);
    FE_EXPECT_EQ(tree.find(tree.hitTest({0, 0, 1920, 1080}, 1900, 50).value())->tabs.front(), WorkspacePanelId::Properties);
    FE_EXPECT_NEAR(wm.computeDockLayout(1920, 1080).center_viewport.width, legacy_geometry.center_viewport.width, 0.001f);
    const auto json = wm.serializeLayoutToJson();
    FE_EXPECT_TRUE(json);
    app::WorkspaceManager restored;
    FE_EXPECT_TRUE(restored.deserializeLayoutFromJson(json.value()));
    FE_EXPECT_EQ(snapshot(*restored.areaLayout()), snapshot(tree));
    restored.setPanelVisible(WorkspacePanelId::Timeline, true);
    FE_EXPECT_TRUE(!restored.areaLayout()); // legacy edit never leaves stale new state
    FE_EXPECT_TRUE(restored.enableAreaLayout());
    restored.applyPreset(app::WorkspacePreset::Modeling);
    FE_EXPECT_TRUE(!restored.areaLayout());
    FE_EXPECT_TRUE(restored.enableAreaLayout());
    FE_EXPECT_EQ(restored.areaLayout()->compute({0, 0, 1366, 768}).leaves.size(), std::size_t{3});
    project::WorkspaceState floating;
    floating.panels[0].dock_region = project::DockRegion::Floating;
    FE_EXPECT_TRUE(!AreaLayout::fromLegacy(floating));
}

FE_TEST(AreaWorkspace, JsonValidationAndLimits) {
    AreaLayout layout;
    auto valid = layout.toJson();
    auto reject = [&fe_ctx](const JsonValue& json) { FE_EXPECT_TRUE(!AreaLayout::fromJson(json)); };
    auto bad = valid; bad.setKey("version", 999); reject(bad);
    bad = valid; bad.setKey("focused", 100); reject(bad);
    bad = valid; bad.setKey("next_id", 1); reject(bad);
    bad = valid; bad.setKey("focused", 1.5); reject(bad);
    bad = valid; bad.setKey("maximized", 900); reject(bad);
    auto node = *valid.findKey("root");
    node.setKey("tabs", JsonArray{JsonValue{"made_up_editor"}});
    bad = valid; bad.setKey("root", node); reject(bad);
    node = *valid.findKey("root"); node.setKey("active", 5);
    bad = valid; bad.setKey("root", node); reject(bad);
    node = *valid.findKey("root"); node.setKey("children", JsonArray{});
    bad = valid; bad.setKey("root", node); reject(bad);
    FE_EXPECT_TRUE(layout.split(1, AreaAxis::Horizontal, WorkspacePanelId::Timeline));
    valid = layout.toJson();
    node = *valid.findKey("root");
    auto children = node.findKey("children")->asArray();
    children[1].setKey("id", children[0].findKey("id")->asNumber());
    node.setKey("children", children); bad = valid; bad.setKey("root", node); reject(bad);
    node = *valid.findKey("root"); node.setKey("ratio", std::numeric_limits<double>::quiet_NaN());
    bad = valid; bad.setKey("root", node); reject(bad);
    // Repeated splits are bounded by max_depth, and rejection never changes the tree.
    AreaLayout deep;
    auto id = deep.root().id;
    for (std::size_t i = 0; i < AreaLayout::max_depth; ++i) {
        const auto split = deep.split(id, AreaAxis::Vertical, WorkspacePanelId::Viewport3D);
        FE_EXPECT_TRUE(split); id = split.value();
    }
    const auto before = snapshot(deep);
    FE_EXPECT_TRUE(!deep.split(id, AreaAxis::Vertical, WorkspacePanelId::Viewport3D));
    FE_EXPECT_EQ(snapshot(deep), before);
    FE_EXPECT_TRUE(AreaLayout::fromJson(deep.toJson()));
}

FE_TEST(AreaWorkspace, NodeBudgetAndExtensionPreservation) {
    AreaLayout tree;
    std::vector<project::AreaId> leaves{tree.root().id};
    for (std::size_t level = 0; level < 7; ++level) {
        std::vector<project::AreaId> next;
        for (const auto id : leaves) {
            const auto added = tree.split(id, AreaAxis::Horizontal, WorkspacePanelId::Viewport3D);
            FE_REQUIRE_TRUE(added);
            const auto* parent = tree.find(id);
            next.push_back(parent->children[0].id);
            next.push_back(added.value());
        }
        leaves = std::move(next);
    }
    FE_EXPECT_EQ(tree.compute({0, 0, 2560, 1440}).leaves.size(), std::size_t{128});
    const auto before = snapshot(tree);
    FE_EXPECT_TRUE(!tree.split(leaves[0], AreaAxis::Vertical, WorkspacePanelId::Timeline));
    FE_EXPECT_EQ(snapshot(tree), before);
    FE_EXPECT_TRUE(AreaLayout::fromJson(tree.toJson()));
    // Decoder enforces the same budget, even when bypassing the JSON text parser.
    project::AreaId serial = 1;
    auto rawTree = [&serial](auto&& self, std::size_t depth) -> JsonValue {
        JsonValue node{JsonObject{}};
        node.setKey("id", static_cast<std::uint64_t>(serial++));
        if (depth == 0) {
            node.setKey("kind", "tabs"); node.setKey("active", 0);
            node.setKey("tabs", JsonArray{JsonValue{"viewport_3d"}});
        } else {
            node.setKey("kind", "split"); node.setKey("axis", "vertical"); node.setKey("ratio", 0.5);
            node.setKey("children", JsonArray{self(self, depth - 1), self(self, depth - 1)});
        }
        return node;
    };
    auto oversized = tree.toJson();
    oversized.setKey("root", rawTree(rawTree, 8)); // 511 distinct nodes
    oversized.setKey("next_id", static_cast<std::uint64_t>(serial));
    oversized.setKey("focused", 9); // leftmost leaf
    FE_EXPECT_TRUE(!AreaLayout::fromJson(oversized));
    auto json = AreaLayout{}.toJson();
    json.setKey("future_layout_hint", "keep me");
    auto node = *json.findKey("root");
    node.setKey("future_editor_setting", JsonValue{JsonObject{{"value", 42}}});
    json.setKey("root", node);
    const auto decoded = AreaLayout::fromJson(json);
    FE_REQUIRE_TRUE(decoded);
    const auto output = decoded.value().toJson();
    FE_EXPECT_EQ(output.findKey("future_layout_hint")->asString(), std::string("keep me"));
    FE_EXPECT_EQ(output.findKey("root")->findKey("future_editor_setting")->findKey("value")->asNumber(), 42.0);
    const auto again = AreaLayout::fromJson(output);
    FE_REQUIRE_TRUE(again);
    FE_EXPECT_EQ(snapshot(again.value()), snapshot(decoded.value()));
}

FE_TEST(AreaWorkspace, BundlePersistence) {
    project::ProjectDocument doc;
    FE_REQUIRE_TRUE(app::populateStarterScene(doc.scene));
    doc.workspace.area_layout = AreaLayout::fromLegacy(doc.workspace).value();
    platform::LocalFileSystem fs;
    const auto paths = platform::queryAppPaths("finaleffect3d_area_workspace_tests");
    FE_REQUIRE_TRUE(paths);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    } cleanup{paths.value().temp_directory / "area_bundle"};
    const auto path = cleanup.path / "scene.fe3d";
    FE_REQUIRE_TRUE(project::ProjectSerializer::saveBundleToFile(doc, path, fs));
    FE_EXPECT_TRUE(fs.exists(cleanup.path / "scene.fe3dbin"));
    const auto loaded = project::ProjectSerializer::loadFromFile(path, fs);
    FE_REQUIRE_TRUE(loaded);
    FE_REQUIRE_TRUE(loaded.value().workspace.area_layout);
    FE_EXPECT_EQ(snapshot(*loaded.value().workspace.area_layout), snapshot(*doc.workspace.area_layout));
    FE_EXPECT_EQ(loaded.value().scene.objectCount(), doc.scene.objectCount());
    FE_EXPECT_EQ(loaded.value().scene.meshCount(), doc.scene.meshCount());
}

FE_TEST(AreaWorkspace, SharedEditorBridgeRoundtrip) {
    platform::HeadlessWindow window;
    FE_REQUIRE_TRUE(window.initialize({.title = "AreaBridgeTest", .width = 160, .height = 120}));
    app::StudioSession session(window, std::make_unique<rendering::SoftwareRenderDevice>(),
                               app::StudioSessionConfig{.animate_showcase_rig = false});
    core::Engine engine(core::EngineConfig{.application_name = "AreaBridgeTest", .attach_console_log_sink = false});
    FE_REQUIRE_TRUE(engine.initialize(&session));
    struct Shutdown { core::Engine& engine; ~Shutdown() { engine.shutdown(); } } shutdown{engine};
    app::EditorController editor(session);
    FE_REQUIRE_TRUE(session.workspace().enableAreaLayout());
    auto tree = *session.workspace().areaLayout();
    FE_REQUIRE_TRUE(tree.split(tree.focusedArea(), AreaAxis::Vertical, WorkspacePanelId::Timeline));
    FE_REQUIRE_TRUE(session.workspace().setAreaLayout(tree));
    const auto json = editor.exportInlineProjectJson();
    FE_REQUIRE_TRUE(json);
    // These are the same controller methods called by the WebAssembly host.
    FE_REQUIRE_TRUE(editor.importInlineProjectJson(json.value()));
    FE_REQUIRE_TRUE(session.workspace().areaLayout());
    FE_EXPECT_EQ(snapshot(*session.workspace().areaLayout()), snapshot(tree));
    const auto exported = editor.exportInlineProjectJson();
    FE_REQUIRE_TRUE(exported);
    const auto doc = project::ProjectSerializer::deserializeFromString(exported.value());
    FE_REQUIRE_TRUE(doc);
    FE_REQUIRE_TRUE(doc.value().workspace.area_layout);
    FE_EXPECT_EQ(snapshot(*doc.value().workspace.area_layout), snapshot(tree));
}

FE_TEST(AreaWorkspace, ProjectRoundtripAndLegacyCompatibility) {
    project::ProjectDocument doc;
    FE_EXPECT_TRUE(app::populateStarterScene(doc.scene));
    doc.workspace.area_layout = AreaLayout::fromLegacy(doc.workspace).value();
    auto& layout = *doc.workspace.area_layout;
    const auto leaf = layout.focusedArea();
    FE_EXPECT_TRUE(layout.toggleMaximize(leaf));
    auto serialized = project::ProjectSerializer::serializeToString(doc);
    FE_EXPECT_TRUE(serialized);
    auto roundtrip = project::ProjectSerializer::deserializeFromString(serialized.value());
    FE_EXPECT_TRUE(roundtrip);
    FE_EXPECT_EQ(snapshot(*roundtrip.value().workspace.area_layout), snapshot(layout));
    FE_EXPECT_EQ(roundtrip.value().scene.objects().size(), doc.scene.objects().size());
    // Same JSON import/export boundary used by the Web bridge, no new scene schema.
    auto parsed = project::parseJson(serialized.value());
    FE_EXPECT_TRUE(parsed);
    doc.workspace.area_layout.reset();
    serialized = project::ProjectSerializer::serializeToString(doc);
    roundtrip = project::ProjectSerializer::deserializeFromString(serialized.value());
    FE_EXPECT_TRUE(roundtrip);
    FE_EXPECT_TRUE(!roundtrip.value().workspace.area_layout);
    FE_EXPECT_TRUE(AreaLayout::fromLegacy(roundtrip.value().workspace));
    auto old_json = project::parseJson(serialized.value()).value();
    auto version = *old_json.findKey("schema_version");
    version.setKey("minor", 2); old_json.setKey("schema_version", version);
    const auto legacy = project::ProjectSerializer::deserializeFromString(project::writeJson(old_json).value());
    FE_EXPECT_TRUE(legacy);
    FE_EXPECT_TRUE(AreaLayout::fromLegacy(legacy.value().workspace));
    // A malformed extension cannot partially overwrite a live manager.
    app::WorkspaceManager wm;
    const auto before = wm.serializeLayoutToJson(false).value();
    FE_EXPECT_TRUE(!wm.deserializeLayoutFromJson("{\"area_layout\":{\"version\":99}}"));
    FE_EXPECT_EQ(wm.serializeLayoutToJson(false).value(), before);
}
} // namespace
int main(int argc, char** argv) { return finaleffect::testing::runAllTests(argc, argv); }
