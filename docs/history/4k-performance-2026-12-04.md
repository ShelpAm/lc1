# 4K performance investigation — 2026-12-04

## Target and environment

Target: native 3840×2160 at stable 60 FPS (16.67 ms/frame). The user permits per-effect quality adjustments, with render scale fixed at 100%. Preserve the existing High preset. Native Performance is implemented and meets the frame budget at P99 in three short and one sustained hidden-window swapchain run of the tested save/view. It does not guarantee every frame or every scene stays below 16.67 ms.
Revision: 2aca99a, isolated branch perf/native-4k-60. GPU: RTX 4060 Laptop, 8 GiB. Linux Release.
Do not open visible test windows or take over the desktop. The user explicitly requested background testing.

## Measurement

Local artifacts/4k/build-bench.py builds measurement-only overlays from the Release compile commands. The application updates its real GameSession and renders the full scene and UI into two 3840×2160 images. The two slots wait their own fences; no swapchain acquire or present occurs. GLFW_VISIBLE is false and OpenAL uses the null driver. The harness enters gameplay, provides empty player input, clones save 01, warms up for 10 seconds and samples for 20 seconds. These are offscreen throughput measurements, not presentation FPS. The desktop client inventory confirmed zero visible lc1 windows.

Validation was enabled in a separate run and reported no Vulkan diagnostics. Validation and timestamp runs are excluded from ordinary timing results. GPU timestamps are read only after each slot fence. Timestamp instrumentation affects scheduling, so its frame-time numbers are not pooled with ordinary runs.

| Run | Mean ms | P95 ms | Throughput FPS |
|---|---:|---:|---:|
| High baseline, no timestamps/validation | 134.52 | 145.26 | 7.43 |
| High diagnostic with GPU timestamps | 110.00 | 118.36 | 9.09 |
| High with stencil depth prepass | 108.98 | 118.84 | 9.18 |
| Native floor, serial skin cache | 25.64 | 63.30 | 39.00 |
| Native performance, serial skin cache | 36.16 | 58.95 | 27.66 |
| Native floor, four skin workers | 14.84 | 19.90 | 67.37 |
| Native performance, four skin workers | 15.77 | 19.09 | 63.41 |
| Native floor, eight skin workers | 21.06 | 26.74 | 47.48 |
| Native performance, eight skin workers | 14.88 | 19.06 | 67.21 |
| Native floor, worker-computed vertex metadata | 11.79 | 16.42 | 84.79 |
| Native balanced, metadata, after reboot | 12.65 | 19.96 | 79.06 |
| Native performance, metadata, after reboot | 17.08 | 22.72 | 58.53 |

Native balanced disables DDGI and shadows, uses MSAA 1, and retains clouds (24 view steps / 3 light steps) and bloom. On December 5 the machine restarted after losing the Wayland compositor; the interrupted native-performance-metadata run is incomplete and excluded. Post-reboot timings are a separate batch (NVIDIA driver 615.78.08, AC connected, platform profile balanced). The balanced batch had P99 22.39 ms and 9.11% of sampled frames above 16.67 ms, so it does not establish stable 60 FPS. A compiler process was briefly observed during this batch; repeat in isolation before attributing the tail to a particular rendering stage.

Native floor uses MSAA 1 and disables shadows, DDGI, clouds and bloom. Native performance uses MSAA 1, disables shadows, and retains DDGI (32 rays), clouds and bloom. These are measurement configurations, not shipped presets. Both use native 4K. The serial-cache diagnostic batch contained a long interruption (mean 774.94 ms versus median 30.56 ms); its aggregate FPS is unsuitable for comparison. Its pass samples still identify Scene::draws at about 20–21 ms and HDR lighting at about 6.9 ms.

Largest baseline GPU pass times from the diagnostic batch: Shadow visibility 68.16 ms; HDR lighting 18.05 ms; Spatial shadow filter 14.59 ms; Skinned geometry 4.28 ms; Temporal shadow resolve 2.19 ms. CPU Scene::draws was 15.5–18.3 ms for 185 skinned meshes / 661231 vertices / 454147 triangles. GPU saturation was observed. CPU skinning alone cannot close the 4K gap.

## Experiments

1. PreferFastTrace for dynamic BLAS: ordinary mean 130.28 ms / P95 140.28 ms; diagnostic Shadow visibility 67.03 ms, Skinned geometry 5.34 ms. This single comparison does not establish a useful stable improvement. The flag change was reverted.
2. Shadow depth prepass: the initial EQUAL-only prototype was replaced by a vertex-only prepass with stencil coverage. The visibility pass consumes the coverage bit, preserving the first nearest primitive, including coplanar primitives within one mesh. Far-plane fragments retain the original LESS behavior. D32 depth precision is preserved; unsupported stencil formats retain the single pass. Hidden GPU tests cover these cases with clean validation, including 1x and 4x MSAA. High ordinary mean improved from 134.52 to 108.98 ms in single runs; stable 60 FPS remains far away.
3. Spatial shadow filter: a fixed-index unroll experiment produced identical bytes in a deterministic ten-area-light fixture with a moving caster across 48 frames (786432 bytes, zero differences). No isolated performance benefit was established, so it was reverted. The patch remains in local artifacts for investigation.
4. Scene skinning cache: unchanged model-space matrices and asset identity reuse immutable CPU vertex results. Tests cover world translation, joint changes, reset and snapshot lifetime after model removal. Animated workload Scene::draws remains around 20 ms, so caching alone does not remove the CPU bottleneck.
5. Bounded parallel CPU skinning: up to four workers calculate independent changed meshes, then join before committing cache results or producing draw snapshots. Small previews remain serial. Native performance reached 15.77 ms mean, but P95 19.09 ms fails the stable-60 target. Diagnostic Scene::draws fell to about 6.24 ms. Eight workers did not consistently improve tail times, so the implementation retains four. The regression fixture compares four dense meshes against serial results exactly.
6. Deformation bounds and tangent availability now travel with the immutable CPU vertex snapshot. The same workers compute these properties, removing two full vertex scans from GPU recording. Regression tests compare metadata against the exact deformed vertices; GPU validation passed. Diagnostic Skinned geometry recording fell from about 3.92 to 2.37 ms in separate batches, while Scene::draws includes the transferred work. Lowest-effects P95 reached 16.42 ms once but this did not repeat with retained effects after reboot. Mesh jobs now start largest-first to avoid leaving a large deformation until the end of the batch; new timing is pending.

Visible/fullscreen attempts were rejected because desktop scaling and window placement changed the framebuffer dimensions. They are not 4K performance evidence. The temporary compositor rule was disabled and our visible benchmark was terminated at the user's request.

## Native Performance acceptance — December 5

`Native Performance` is a selectable preset in the existing Graphics UI, with every setting still editable. It keeps render scale 1.0, uses MSAA 1, disables shadows and DDGI, and retains clouds at 24/3 steps and bloom. High and existing user settings remain unchanged.

The presentation overlay keeps the production FrameLoop and swapchain acquire/present. Only startup, empty input, sample logging and hidden window creation are adapted. GLFW creates no Wayland shell object when GLFW_VISIBLE is false; no visible lc1 client was present. The actual swapchain reports 3840×2160, three images, mailbox. These runs exercise the full application submission/presentation path, but do not measure a physically displayed window's compositor cost.

| Hidden swapchain run | Mean ms | P95 ms | P99 ms | FPS |
|---|---:|---:|---:|---:|
| Native balanced / final preset values | 10.924 | 12.161 | 14.298 | 91.54 |
| Native Performance repeat 2 | 10.906 | 12.215 | 14.510 | 91.69 |
| Native Performance repeat 3 | 10.829 | 11.950 | 14.015 | 92.35 |
| Native Performance, 60-second sample | 11.026 | 12.622 | 15.346 | 90.70 |

All rows exclude ten warmup seconds; the first three sample twenty seconds, the last samples sixty seconds (5432 frames). Frames over 16.67 ms were 0.05–0.16% in short runs and 0.405% in the sustained run. A separate validation run completed with no VUID, synchronization hazard or validation warning and is excluded from performance results. Release compilation, scene and graphics-settings CPU tests passed. Hidden shadow-path GPU tests cover cache lifetime, dense parallel deformation and matching metadata as well as shadow prepass behavior. Windows remains untested.

A same-quality offscreen control used the preserved initial binary and the final binary with identical Native Performance values, save, output size and shaders used by that preset. Mean changed from 17.778 to 10.759 ms (56.25 to 92.95 FPS); P95 from 18.752 to 11.960 ms and P99 from 19.116 to 14.489 ms. This comparison separates implementation gains from the quality reductions relative to High.

## Next work

Future performance checks should keep the same save/view and actual framebuffer size and verify no other lc1 workload is running. Do not terminate a user-owned process. High does not meet the 4K 60 FPS target on this GPU; physically visible presentation and Windows have not been validated. Camera movement, different saves and longer gameplay sessions are outside these measurements.

## Local evidence

artifacts/4k contains build-bench.py, run-bench.py, offscreen-frame-loop.hpp, relink-bench.py; ordinary and diagnostic JSON/logs; hidden GPU test overlays; and the rejected prepass-experiment.patch. lc1-baseline and lc1-baseline-diagnostic preserve the original measurement executables, but shaders must also be restored when comparing the original implementation. Rebuild overlays after header/layout changes; relinking alone is sufficient only when those remain compatible.
