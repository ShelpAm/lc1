# Graphics settings and Release measurements — 2026-12-03

## Scope

Branch `feat/graphics-settings`, worktree `/home/shelpam/Projects/lc1-graphics-settings`,
base `c637526`. Includes the previous uncommitted BLAS UPDATE/batching work from
`/home/shelpam/Projects/lc1-blas-update`; the original main worktree remains unchanged.
No commit, merge or remote CI run was performed.

Application owns editable/active GraphicsSettings and persistence. Presets live in
`runtime/graphics-presets.yaml`; individual changes become Custom. The current contract,
supported controls and deferred paths are in [RenderGraph](../technical-design/render-graph.md#graphics-settings).
GPU skinning and Shadow Map are not implemented in this change.

## Verification

- Linux Release build: passed, including application and relevant CPU/GPU test binaries.
- CPU: graphics_settings, game_ui, render_graph and descriptor_heap_shader_interfaces passed.
- GPU shadow_path: passed with validation, including shadow disable/enable after deformation,
  independent DDGI at a reduced ray budget, spatial filter bypass, MSAA/render-scale changes,
  and pixel equality after restoring the original settings.
- GPU PBR `--player-models`: passed with validation on real imported characters and weapons.
- GPU clouds: passed with validation, including coverage, occlusion, debug views and enable/disable.
- Actual game High configuration: 30-second diagnostic run completed with validation enabled and
  no validation warnings/errors. This run is excluded from performance comparisons.
- Full PBR suite reaches the pre-existing static LED showcase assertion failure. The original
  BLAS-optimized version reproduces the same maximum frame delta, 0.0126514, against the unchanged
  0.005 threshold. Both logs are retained; this change does not relax that check.
- Windows and remote CI were not tested. The Graphics window was rendered and visually inspected via a temporary UI harness. Manual Settings-menu interaction remains a separate check;
  serialization and renderer transitions have automated coverage.

## Release workload and results

RTX 4060 Laptop GPU. Same cloned save 01, no player input, one process, actual output 1280×720.
Simulation and animation continue. Each valid run excludes ten seconds of warmup and samples
approximately twenty seconds. Main frame measurements disable validation and GPU timestamps.
Low uses 75% render scale, 1x MSAA and disables shadows/DDGI/clouds/Bloom; High retains the previous
rendering budgets. Screen text and ImGui stay at output resolution.

Two valid runs each:

| Configuration | Mean frame time | FPS | Interpretation |
|---|---:|---:|---|
| High | 19.26 ms | 51.9 | Existing quality budgets |
| Low | 19.16 ms | 52.2 | No meaningful frame-rate improvement in this workload |

The earlier BLAS-optimized baseline varied from 18.81 to 24.37 ms in complete control runs.
Current High runs also vary; these observations do not support a stable speedup from the settings
architecture itself. One early exit and a run resized to 778×948 were excluded. The runner checks
sample duration and actual framebuffer dimensions. An attempted Hyprland floating-window override failed on this host
and was removed from the runner. Reported runs are accepted by observed framebuffer dimensions,
not by assuming that window hints or a desktop override succeeded.

Separate timestamp diagnostics confirm Low has no Shadow, DDGI or Ray-query scene passes.
Its CPU `Scene::draws()` still processes 185 skinned meshes / 661231 vertices / 454147 triangles,
with roughly 17 ms observed in that diagnostic. Skinning output is still generated on CPU and
uploaded for rasterization even when BLAS/TLAS work is skipped. Diagnostic instrumentation and
system load changed frame timings substantially, so timestamp-run FPS is not pooled with the table.
The next performance change should remove CPU vertex deformation/upload through GPU skinning;
300 FPS requires approximately 3.33 ms per frame and has not been achieved.

## Local evidence

`artifacts/graphics/` retains build logs, CPU/GPU validation logs, benchmark source overlays,
per-frame logs, run JSON files and `summary.json`. `baseline-showcase.log` and `pbr-validation.log`
record the matching LED failure. `high-validation.log` records the full-scene validation run.

`build-bench.py` builds temporary measurement overlays from the real Release compile/link commands;
it does not add benchmark switches to production code. `run-bench.py` clones save data, selects a
preset in an isolated settings directory and rejects early or resized runs. The local scripts use
absolute worktree/toolchain paths and the host Hyprland environment. GPU timings use query pools
per frame slot and are read after its fence. Normal frame-time and timestamp runs are separate.
