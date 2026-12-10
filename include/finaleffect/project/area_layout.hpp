// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Final Effect 3D Contributors
#pragma once

#include "finaleffect/project/json.hpp"
#include <cstdint>
#include <optional>
#include <vector>

namespace finaleffect::project {
struct WorkspaceState;
enum class WorkspacePanelId : std::uint8_t;
using AreaId = std::uint32_t;
enum class AreaAxis : std::uint8_t { Horizontal, Vertical };

// A value-owned binary tree: split nodes have two children; leaves are tab stacks.
// IDs identify area instances (not editor types). Multiple viewports are representable,
// but rendering multiple simultaneous viewports is outside the Stage 2A foundation.
struct AreaNode {
    AreaId id{1};
    AreaAxis axis{AreaAxis::Horizontal};
    float ratio{0.5f};
    std::vector<AreaNode> children;
    std::vector<WorkspacePanelId> tabs;
    std::size_t active_tab{0};
    JsonObject extra_fields;
};
struct AreaRect {
    float x{0}, y{0}, width{0}, height{0};
    [[nodiscard]] bool contains(float px, float py) const noexcept;
};
struct PositionedArea { AreaId id; AreaRect rect; };
struct AreaGeometry {
    std::vector<PositionedArea> leaves;
    std::vector<PositionedArea> splitters;
};

class AreaLayout {
public:
    static constexpr std::size_t max_nodes = 255;
    static constexpr std::size_t max_depth = 16;
    AreaLayout();
    [[nodiscard]] const AreaNode& root() const noexcept { return root_; }
    [[nodiscard]] AreaId focusedArea() const noexcept { return focused_; }
    [[nodiscard]] std::optional<AreaId> maximizedArea() const noexcept { return maximized_; }
    [[nodiscard]] const AreaNode* find(AreaId id) const noexcept;
    [[nodiscard]] core::Status validate() const;

    // All mutations reject invalid input transactionally, leaving the old tree intact.
    [[nodiscard]] core::Result<AreaId> split(AreaId leaf, AreaAxis axis, WorkspacePanelId editor);
    [[nodiscard]] core::Status resize(AreaId split, float ratio);
    [[nodiscard]] core::Status close(AreaId leaf); // sibling promoted; final area cannot close
    [[nodiscard]] core::Status addTab(AreaId leaf, WorkspacePanelId editor);
    [[nodiscard]] core::Status selectTab(AreaId leaf, std::size_t index);
    [[nodiscard]] core::Status moveTab(AreaId source, std::size_t index, AreaId destination);
    [[nodiscard]] core::Status focus(AreaId leaf);
    [[nodiscard]] core::Status toggleMaximize(AreaId leaf);
    [[nodiscard]] AreaGeometry compute(AreaRect bounds) const;
    [[nodiscard]] std::optional<AreaId> hitTest(AreaRect bounds, float x, float y) const;

    [[nodiscard]] JsonValue toJson() const;
    [[nodiscard]] static core::Result<AreaLayout> fromJson(const JsonValue& json);
    // Preserves visible legacy dock ordering and proportions. Floating legacy panels
    // are rejected explicitly until floating-host support exists; never silently lost.
    [[nodiscard]] static core::Result<AreaLayout> fromLegacy(const WorkspaceState& state);
private:
    AreaNode root_;
    AreaId focused_{1};
    std::optional<AreaId> maximized_;
    AreaId next_id_{2};
    JsonObject extra_fields_;
};
} // namespace finaleffect::project
