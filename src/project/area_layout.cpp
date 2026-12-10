// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Final Effect 3D Contributors
#include "finaleffect/project/area_layout.hpp"
#include "finaleffect/project/workspace_state.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace finaleffect::project {
namespace {
core::Status invalid() {
    return core::Status::fail(core::ErrorCode::ValidationError, "Invalid area layout or operation");
}
bool editorValid(WorkspacePanelId editor) {
    return static_cast<std::size_t>(editor) < kWorkspacePanelCount;
}
AreaNode* lookup(AreaNode& node, AreaId id) {
    if (node.id == id) return &node;
    for (auto& child : node.children) {
        if (auto* found = lookup(child, id)) return found;
    }
    return nullptr;
}
const AreaNode* lookup(const AreaNode& node, AreaId id) {
    if (node.id == id) return &node;
    for (const auto& child : node.children) {
        if (const auto* found = lookup(child, id)) return found;
    }
    return nullptr;
}
bool check(const AreaNode& node, std::size_t depth, std::set<AreaId>& ids) {
    if (depth > AreaLayout::max_depth || ids.size() >= AreaLayout::max_nodes ||
        node.id == 0 || !ids.insert(node.id).second) return false;
    if (node.children.empty()) {
        if (node.tabs.empty() || node.tabs.size() > kWorkspacePanelCount || node.active_tab >= node.tabs.size()) return false;
        std::set<WorkspacePanelId> editors;
        for (const auto editor : node.tabs) {
            if (!editorValid(editor) || !editors.insert(editor).second) return false;
        }
        return true;
    }
    if (node.children.size() != 2 || !node.tabs.empty() || node.active_tab != 0 ||
        (node.axis != AreaAxis::Horizontal && node.axis != AreaAxis::Vertical) ||
        !std::isfinite(node.ratio) || node.ratio < 0.05f || node.ratio > 0.95f) return false;
    return check(node.children[0], depth + 1, ids) && check(node.children[1], depth + 1, ids);
}
AreaId firstLeaf(const AreaNode& node) {
    return node.children.empty() ? node.id : firstLeaf(node.children.front());
}
bool removeLeaf(AreaNode& node, AreaId id) {
    if (node.children.empty()) return false;
    for (std::size_t i = 0; i < 2; ++i) {
        if (node.children[i].id == id && node.children[i].children.empty()) {
            AreaNode sibling = std::move(node.children[1 - i]);
            node = std::move(sibling);
            return true;
        }
    }
    return removeLeaf(node.children[0], id) || removeLeaf(node.children[1], id);
}
struct Size { float width, height; };
Size minimum(const AreaNode& node) {
    if (node.children.empty()) return {80.0f, 60.0f};
    const auto a = minimum(node.children[0]);
    const auto b = minimum(node.children[1]);
    if (node.axis == AreaAxis::Horizontal) return {a.width + b.width + 4.0f, std::max(a.height, b.height)};
    return {std::max(a.width, b.width), a.height + b.height + 4.0f};
}
void geometry(const AreaNode& node, AreaRect rect, AreaGeometry& out) {
    if (node.children.empty()) { out.leaves.push_back({node.id, rect}); return; }
    const bool horizontal = node.axis == AreaAxis::Horizontal;
    const float total = horizontal ? rect.width : rect.height;
    const float gap = std::min(4.0f, total);
    const float available = total - gap;
    const auto a = minimum(node.children[0]);
    const auto b = minimum(node.children[1]);
    const float min_a = horizontal ? a.width : a.height;
    const float min_b = horizontal ? b.width : b.height;
    const float first = available >= min_a + min_b
        ? std::clamp(available * node.ratio, min_a, available - min_b)
        : available * (min_a / (min_a + min_b));
    auto ra = rect;
    auto rb = rect;
    auto splitter = rect;
    if (horizontal) {
        ra.width = first;
        splitter.x += first; splitter.width = gap;
        rb.x += first + gap; rb.width = available - first;
    } else {
        ra.height = first;
        splitter.y += first; splitter.height = gap;
        rb.y += first + gap; rb.height = available - first;
    }
    out.splitters.push_back({node.id, splitter});
    geometry(node.children[0], ra, out);
    geometry(node.children[1], rb, out);
}
JsonObject unknownFields(const JsonValue& json, std::initializer_list<std::string_view> known) {
    JsonObject out;
    for (const auto& field : json.asObject()) {
        if (std::find(known.begin(), known.end(), field.first) == known.end()) out.push_back(field);
    }
    return out;
}
JsonValue encode(const AreaNode& node) {
    JsonValue out{node.extra_fields};
    out.setKey("id", static_cast<std::uint64_t>(node.id));
    if (node.children.empty()) {
        out.setKey("kind", "tabs");
        JsonArray tabs;
        for (auto editor : node.tabs) tabs.emplace_back(std::string(workspacePanelSlug(editor)));
        out.setKey("tabs", std::move(tabs));
        out.setKey("active", static_cast<std::uint64_t>(node.active_tab));
    } else {
        out.setKey("kind", "split");
        out.setKey("axis", node.axis == AreaAxis::Horizontal ? "horizontal" : "vertical");
        out.setKey("ratio", static_cast<double>(node.ratio));
        out.setKey("children", JsonArray{encode(node.children[0]), encode(node.children[1])});
    }
    return out;
}
std::optional<AreaId> integer(const JsonValue* value) {
    if (!value || !value->isNumber()) return std::nullopt;
    const double n = value->asNumber();
    if (!std::isfinite(n) || n < 0 || n > std::numeric_limits<AreaId>::max() || std::floor(n) != n) return std::nullopt;
    return static_cast<AreaId>(n);
}
bool decode(const JsonValue& json, AreaNode& node, std::size_t depth, std::size_t& count) {
    if (depth > AreaLayout::max_depth || ++count > AreaLayout::max_nodes || !json.isObject()) return false;
    const auto id = integer(json.findKey("id"));
    const auto* kind = json.findKey("kind");
    if (!id || !kind || !kind->isString()) return false;
    node.id = *id;
    node.extra_fields = unknownFields(json, {"id", "kind", "axis", "ratio", "children", "tabs", "active"});
    if (kind->asString() == "tabs") {
        const auto active = integer(json.findKey("active"));
        const auto* tabs = json.findKey("tabs");
        if (!active || !tabs || !tabs->isArray() || tabs->asArray().size() > kWorkspacePanelCount || json.findKey("children")) return false;
        node.active_tab = *active;
        for (const auto& tab : tabs->asArray()) {
            if (!tab.isString()) return false;
            const auto editor = parseWorkspacePanelSlug(tab.asString());
            if (!editor) return false;
            node.tabs.push_back(*editor);
        }
        return true;
    }
    if (kind->asString() != "split" || json.findKey("tabs") || json.findKey("active")) return false;
    const auto* axis = json.findKey("axis");
    const auto* ratio = json.findKey("ratio");
    const auto* children = json.findKey("children");
    if (!axis || !axis->isString() || !ratio || !ratio->isNumber() ||
        !children || !children->isArray() || children->asArray().size() != 2) return false;
    if (axis->asString() == "horizontal") node.axis = AreaAxis::Horizontal;
    else if (axis->asString() == "vertical") node.axis = AreaAxis::Vertical;
    else return false;
    const double r = ratio->asNumber();
    if (!std::isfinite(r) || r < 0.05 || r > 0.95) return false;
    node.ratio = static_cast<float>(r);
    node.children.resize(2);
    return decode(children->asArray()[0], node.children[0], depth + 1, count) &&
           decode(children->asArray()[1], node.children[1], depth + 1, count);
}
} // namespace

bool AreaRect::contains(float px, float py) const noexcept {
    return width > 0 && height > 0 && px >= x && px < x + width && py >= y && py < y + height;
}
AreaLayout::AreaLayout() { root_.tabs = {WorkspacePanelId::Viewport3D}; }
const AreaNode* AreaLayout::find(AreaId id) const noexcept { return lookup(root_, id); }
core::Status AreaLayout::validate() const {
    std::set<AreaId> ids;
    if (!check(root_, 0, ids)) return invalid();
    const auto* focused = find(focused_);
    const auto* maximized = maximized_ ? find(*maximized_) : nullptr;
    if (!focused || !focused->children.empty() || (maximized_ && (!maximized || !maximized->children.empty())) ||
        next_id_ <= *ids.rbegin()) return invalid();
    return core::Status::ok();
}
core::Result<AreaId> AreaLayout::split(AreaId leaf, AreaAxis axis, WorkspacePanelId editor) {
    const auto* old = find(leaf);
    if (!old || !old->children.empty() || !editorValid(editor) ||
        next_id_ >= std::numeric_limits<AreaId>::max() - 1) return invalid().error();
    auto next = *this;
    auto* node = lookup(next.root_, leaf);
    AreaNode retained = *node;
    retained.id = next.next_id_++;
    retained.extra_fields.clear(); // extensions stay with the original stable node ID
    AreaNode added;
    added.id = next.next_id_++;
    added.tabs = {editor};
    const auto result = added.id;
    node->tabs.clear(); node->active_tab = 0; node->axis = axis; node->ratio = 0.5f;
    node->children = {std::move(retained), std::move(added)};
    next.focused_ = result;
    if (next.maximized_ == leaf) next.maximized_.reset();
    const auto status = next.validate();
    if (!status) return status.error();
    *this = std::move(next);
    return result;
}
core::Status AreaLayout::resize(AreaId split_id, float ratio) {
    auto* node = lookup(root_, split_id);
    if (!node || node->children.empty() || !std::isfinite(ratio) || ratio < 0.05f || ratio > 0.95f) return invalid();
    node->ratio = ratio;
    return core::Status::ok();
}
core::Status AreaLayout::close(AreaId leaf) {
    const auto* node = find(leaf);
    if (!node || !node->children.empty() || leaf == root_.id) return invalid();
    auto next = *this;
    if (!removeLeaf(next.root_, leaf)) return invalid();
    if (next.focused_ == leaf) next.focused_ = firstLeaf(next.root_);
    if (next.maximized_ == leaf) next.maximized_.reset();
    *this = std::move(next);
    return core::Status::ok();
}
core::Status AreaLayout::addTab(AreaId leaf, WorkspacePanelId editor) {
    auto* node = lookup(root_, leaf);
    if (!node || !node->children.empty() || !editorValid(editor) ||
        std::find(node->tabs.begin(), node->tabs.end(), editor) != node->tabs.end()) return invalid();
    node->tabs.push_back(editor);
    node->active_tab = node->tabs.size() - 1;
    focused_ = leaf;
    return core::Status::ok();
}
core::Status AreaLayout::selectTab(AreaId leaf, std::size_t index) {
    auto* node = lookup(root_, leaf);
    if (!node || !node->children.empty() || index >= node->tabs.size()) return invalid();
    node->active_tab = index; focused_ = leaf;
    return core::Status::ok();
}
core::Status AreaLayout::moveTab(AreaId source, std::size_t index, AreaId destination) {
    const auto* src = find(source);
    if (source == destination || !src || !src->children.empty() || index >= src->tabs.size()) return invalid();
    auto next = *this;
    auto status = next.addTab(destination, src->tabs[index]);
    if (!status) return status;
    auto* remaining = lookup(next.root_, source);
    if (remaining->tabs.size() == 1) {
        status = next.close(source);
        if (!status) return status;
    } else {
        remaining->tabs.erase(remaining->tabs.begin() + static_cast<std::ptrdiff_t>(index));
        if (remaining->active_tab > index) --remaining->active_tab;
        else if (remaining->active_tab >= remaining->tabs.size()) remaining->active_tab = remaining->tabs.size() - 1;
    }
    next.focused_ = destination;
    *this = std::move(next);
    return core::Status::ok();
}
core::Status AreaLayout::focus(AreaId leaf) {
    const auto* node = find(leaf);
    if (!node || !node->children.empty()) return invalid();
    focused_ = leaf;
    return core::Status::ok();
}
core::Status AreaLayout::toggleMaximize(AreaId leaf) {
    const auto status = focus(leaf);
    if (!status) return status;
    if (maximized_ == leaf) maximized_.reset(); else maximized_ = leaf;
    return core::Status::ok();
}
AreaGeometry AreaLayout::compute(AreaRect bounds) const {
    AreaGeometry out;
    if (!std::isfinite(bounds.x) || !std::isfinite(bounds.y) || !std::isfinite(bounds.width) ||
        !std::isfinite(bounds.height) || bounds.width <= 0 || bounds.height <= 0) return out;
    geometry(maximized_ ? *find(*maximized_) : root_, bounds, out);
    return out;
}
std::optional<AreaId> AreaLayout::hitTest(AreaRect bounds, float x, float y) const {
    for (const auto& leaf : compute(bounds).leaves) if (leaf.rect.contains(x, y)) return leaf.id;
    return std::nullopt;
}
JsonValue AreaLayout::toJson() const {
    JsonValue out{extra_fields_};
    out.setKey("version", 1);
    out.setKey("root", encode(root_));
    out.setKey("focused", static_cast<std::uint64_t>(focused_));
    out.setKey("next_id", static_cast<std::uint64_t>(next_id_));
    out.setKey("maximized", maximized_ ? JsonValue{static_cast<std::uint64_t>(*maximized_)} : JsonValue{});
    return out;
}
core::Result<AreaLayout> AreaLayout::fromJson(const JsonValue& json) {
    if (!json.isObject() || integer(json.findKey("version")) != AreaId{1}) return invalid().error();
    const auto* root = json.findKey("root");
    const auto focused = integer(json.findKey("focused"));
    const auto next_id = integer(json.findKey("next_id"));
    const auto* maximized = json.findKey("maximized");
    if (!root || !focused || !next_id || !maximized) return invalid().error();
    AreaLayout out;
    out.extra_fields_ = unknownFields(json, {"version", "root", "focused", "next_id", "maximized"});
    out.root_ = AreaNode{};
    std::size_t count = 0;
    if (!decode(*root, out.root_, 0, count)) return invalid().error();
    out.focused_ = *focused; out.next_id_ = *next_id;
    if (!maximized->isNull()) {
        out.maximized_ = integer(maximized);
        if (!out.maximized_) return invalid().error();
    }
    const auto status = out.validate();
    if (!status) return status.error();
    return out;
}
core::Result<AreaLayout> AreaLayout::fromLegacy(const WorkspaceState& state) {
    AreaLayout out;
    out.next_id_ = 1;
    auto group = [&](DockRegion region) -> std::optional<AreaNode> {
        std::vector<WorkspacePanelState> panels;
        for (const auto& panel : state.panels) if (panel.visible && panel.dock_region == region) panels.push_back(panel);
        std::stable_sort(panels.begin(), panels.end(), [](const auto& a, const auto& b) { return a.tab_order < b.tab_order; });
        if (panels.empty()) return std::nullopt;
        AreaNode node;
        node.id = out.next_id_++;
        for (const auto& panel : panels) {
            if (panel.id == state.focused_panel) node.active_tab = node.tabs.size();
            node.tabs.push_back(panel.id);
        }
        return node;
    };
    for (const auto& panel : state.panels) if (panel.visible && panel.dock_region == DockRegion::Floating) {
        return core::Error(core::ErrorCode::ValidationError, "Floating legacy panels require a floating UI host; migration not applied");
    }
    auto center = group(DockRegion::Center);
    auto left = group(DockRegion::Left);
    auto right = group(DockRegion::Right);
    auto bottom = group(DockRegion::Bottom);
    auto combine = [&](std::optional<AreaNode> a, std::optional<AreaNode> b, AreaAxis axis, float ratio) -> std::optional<AreaNode> {
        if (!a) return b;
        if (!b) return a;
        AreaNode parent;
        parent.id = out.next_id_++; parent.axis = axis; parent.ratio = std::clamp(ratio, 0.05f, 0.95f);
        parent.children = {std::move(*a), std::move(*b)};
        return parent;
    };
    if (!std::isfinite(state.left_dock_width_ratio) || !std::isfinite(state.right_dock_width_ratio) ||
        !std::isfinite(state.bottom_dock_height_ratio)) return invalid().error();
    const float lw = left ? std::clamp(state.left_dock_width_ratio, 0.08f, 0.35f) : 0.0f;
    const float rw = right ? std::clamp(state.right_dock_width_ratio, 0.08f, 0.38f) : 0.0f;
    auto mid = combine(std::move(center), std::move(bottom), AreaAxis::Vertical,
                       1.0f - std::clamp(state.bottom_dock_height_ratio, 0.08f, 0.45f));
    auto rest = combine(std::move(mid), std::move(right), AreaAxis::Horizontal, (1.0f - lw - rw) / (1.0f - lw));
    auto root = combine(std::move(left), std::move(rest), AreaAxis::Horizontal, lw);
    if (!root) return invalid().error();
    out.root_ = std::move(*root);
    out.focused_ = firstLeaf(out.root_);
    auto focusEditor = [&](auto&& self, const AreaNode& node) -> void {
        if (node.children.empty() && node.tabs[node.active_tab] == state.focused_panel) out.focused_ = node.id;
        for (const auto& child : node.children) self(self, child);
    };
    focusEditor(focusEditor, out.root_);
    const auto status = out.validate();
    if (!status) return status.error();
    return out;
}
} // namespace finaleffect::project
