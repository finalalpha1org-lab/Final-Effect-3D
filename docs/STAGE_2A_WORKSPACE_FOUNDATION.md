# Stage 2A — Workspace / Area Foundation

## Scope and baseline

Implemented on `arena/397a9c32-final-effect-3d`, based on merged Stage 1.1
`ddbb717089b4ae948639a6143aea7377303303d6`. The post-merge baseline CI run
[42004241931](https://github.com/finalalpha1org-lab/Final-Effect-3D/actions/runs/42004241931)
passed all eight jobs before implementation.

This is the **portable layout-model checkpoint**, not the complete Stage 2 Studio
redesign. Existing Native Home Hub, Web Studio DOM, viewport rendering, shortcuts,
mobile code, and scene editing behavior are unchanged. No visual Studio shell or
interactive splitter widget is claimed here.

## Model and operations

`project::AreaLayout` is a UI-toolkit-independent, value-owned binary tree:

- Internal `AreaNode`s have exactly two children, a horizontal (left/right) or
  vertical (top/bottom) axis, and a split ratio in `[0.05, 0.95]`.
- Leaves are nonempty tab stacks of existing `WorkspacePanelId` editor types.
  Area IDs identify instances, not editor types; separate leaves may represent
  the same editor type. A leaf cannot contain duplicate editor tabs.
- Operations cover split, ratio resize, area close/collapse, tab addition,
  selection and transfer/redocking, focus, and non-destructive maximize/restore.
  Moving the last tab out of a leaf collapses its parent and promotes its sibling.
- Closing the final area is rejected. Removed IDs are not reused; surviving nodes
  keep their IDs. Splitting converts the original node to a split and allocates
  fresh child IDs, including one for the retained tab stack.
- Invalid mutations leave the old tree unchanged. Trees are bounded to 255 nodes
  and depth 16. JSON decoding checks the same bounds before recursive allocation.
- Geometry reports leaf and splitter rectangles. Each leaf has a nominal minimum
  of 80 by 60 layout units, and splitters use 4 units. Below aggregate minimum size,
  available space is apportioned proportionally instead of producing negative sizes.
  Splitter gaps do not route pointer hits to an editor. Maximize shows only the
  chosen leaf without modifying the saved split ratios or tree.

Coordinates are **host-provided layout units**. Future Native/Web adapters must
convert DPI, canvas coordinates, and chrome insets consistently. This checkpoint
is not a claim of DPI-tested visual widgets. Multiple viewport *areas* are
representable, but simultaneous multi-viewport rendering belongs to Stage 3.

## Safe Stage 1 coexistence

`WorkspaceState::area_layout` is optional. A newly created or old imported project
continues to use the legacy dock model until explicitly activated:

```cpp
// Status handling omitted in this short usage example.
auto status = manager.enableAreaLayout(); // migrate visible legacy groups
if (!status) return status;
auto layout = *manager.areaLayout();      // edit a value copy
const auto created = layout.split(layout.focusedArea(),
    finaleffect::project::AreaAxis::Vertical,
    finaleffect::project::WorkspacePanelId::Timeline);
if (!created) return created.error();
return manager.setAreaLayout(std::move(layout));
```

The current `computeDockLayout` and legacy input routing remain authoritative for
Stage 1 hosts. New hosts will use `AreaLayout::compute` / `hitTest` after Stage 2
integration. Legacy visibility, dock, ratio, and preset edits invalidate the
optional tree; callers can explicitly re-import it. This policy avoids retaining
an apparently active but stale tree alongside changed legacy layout fields.
It is intentionally a migration bridge, not two synchronized layout authorities.

## Persistence and old-workspace importer

- Standalone workspace and full project serialization use the existing
  `ProjectSerializer::encodeWorkspaceJson` / `decodeWorkspaceJson` path.
- `workspace.area_layout` is an optional **version 1 extension** with `root`,
  `focused`, `maximized` and monotonic `next_id`. Project schema remains v1.3;
  no global v1.4 schema bump is needed for this opt-in foundation. The eventual
  Stage 2 default-layout/schema decision remains for shell integration.
- Legacy v1.2/v1.3 projects without the extension retain their old representation.
  `AreaLayout::fromLegacy` explicitly imports visible dock groups as tab stacks,
  preserving stable tab order and preferred focus and approximating old dock
  proportions (splitter space is now accounted for).
- Hidden panels remain in the legacy panel records, not as fake visible leaves.
  A legacy state with no visible editors cannot be migrated until an editor is
  enabled. Visible floating panels are explicitly rejected without changing the
  original workspace: floating-window hosts are not implemented in Stage 2A.
- Malformed or unsupported area-layout versions return a validation error, without
  partially overwriting a live `WorkspaceManager`.
- Unknown extension fields at workspace, area-layout and node level survive
  load/save. The older serializer's workspace unknown-field preservation also
  allows the new optional extension to travel through older hosts until an
  intentional legacy-layout edit.
- `.fe3dbin` geometry remains unchanged. The tree lives in the companion `.fe3d`
  workspace metadata and shares the Native/Web controller import/export path.

## Automated validation

`finaleffect.area_workspace` is registered in CTest and therefore runs in the
existing Linux GCC/Clang, Windows MSVC and macOS AppleClang matrix without a new
workflow. Ten cases cover:

1. Split/resize/close and surviving node IDs.
2. Tab transfer, empty-source collapse, maximize/restore and focus.
3. Transactional rejection of invalid operations, non-finite ratios and bad IDs.
4. Non-overlapping geometry and hit testing at 1366x768, 1920x1080, 2560x1440,
   undersized bounds and invalid dimensions.
5. Legacy import, explicit manager opt-in, standalone persistence, and legacy-edit
   invalidation.
6. Invalid JSON shape, duplicate IDs, invalid editor types/indices, stale focus,
   unsupported versions and depth limits.
7. Node-count limits and unknown-field preservation.
8. Real `.fe3d` + `.fe3dbin` save/load with populated scene geometry.
9. `EditorController` inline import/export used by the WebAssembly bridge.
10. Full project roundtrip, legacy v1.2/v1.3 import and transactional manager load.

Local verification uses GCC 12 with warnings-as-errors:

- Debug (desktop and WebGL adapter targets disabled): 20/20 CTests.
- Release (desktop + WebGL adapter targets enabled): 22/22 CTests.
- Native Stage 1 Home Hub remains included in both suites.
- AddressSanitizer + UndefinedBehaviorSanitizer (including leak detection):
  all ten area-workspace cases passed.

The first hosted Windows build exposed MSVC C4389 in an optional unsigned-version
comparison with a signed integer literal. The version literal is now explicitly
`AreaId{1}`; no warning suppression was added. The core-matrix build step also
publishes compiler failures as check annotations while preserving its exit status,
so diagnostics remain readable if raw Actions log storage is inaccessible.

Local OpenGL/WebGL adapter tests use their supported no-context paths: GLFW/system
OpenGL are unavailable in this sandbox. No physical GPU execution or new visual
screenshots are claimed for this model-only change. Real-window graphics and
Chromium E2E regression results are tracked separately by GitHub Actions.

## Deferred checkpoints

Stage 2B command/state-delta contracts, Stage 2C Native/Web Studio shell and
interactive area widgets, and Stage 2D visual/integration acceptance are not part
of this change. Floating hosts, a new Inspector/Outliner UI, shortcut remapping,
and mobile removal are not implemented. Stage 0 specifications and LICENSE,
NOTICE and .gitignore are untouched.
