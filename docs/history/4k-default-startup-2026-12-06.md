# Native 4K default startup — 2026-12-06

The user's reported approximately 10 FPS was reproduced from main aa5716f.
No graphics-settings.yaml existed in the inspected Release runtime directory, so Application
selected High. PR #56 added Native Performance but retained High as the startup default.
The earlier Native Performance measurements therefore did not establish the performance of
the default startup path.

This change uses Native Performance when no saved graphics settings exist. Existing saved
settings take precedence, including High. Startup logs include the settings path and effective
rendering options. Native Performance keeps render scale 1.0, uses MSAA 1, disables shadows
and DDGI, and retains clouds (16/2 view/light steps) and bloom. This changes the initial quality choice; it does not
make High reach 60 FPS.

## Reproduction

Fresh branch/worktree from main; Linux Release; RTX 4060 Laptop. The measurement overlay
keeps the production swapchain and FrameLoop, creates a hidden 3840×2160 Wayland window,
resumes gameplay with empty input, and logs frame durations. The main save 01 and the same
config are used before and after. No graphics-settings.yaml is supplied in either run.
Validation remains `auto`, which resolves to false in Release. OpenAL uses its null driver
to avoid audible playback. Ten warmup seconds are excluded, followed by thirty sample seconds.
The actual swapchain reports 3840×2160, three images, mailbox. Physically visible compositor
cost is not covered. Later runs use sixty sample seconds; scripted movement is described below.

| Default startup | Mean ms | FPS | P95 ms | P99 ms |
|---|---:|---:|---:|---:|
| main, High | 109.513 | 9.13 | 121.140 | 127.578 |
| Native Performance | 11.518 | 86.82 | 13.406 | 15.435 |

The second run logged render_scale=1, msaa=1, shadows=false, ddgi=false, clouds=true,
bloom=true, vsync=false and fps_limit=0. 0.308% of frames exceeded 16.67 ms.

A subsequent sixty-second sample averaged 12.303 ms (81.28 FPS), P95 15.986 ms and
P99 18.393 ms, with 3.573% of frames above budget. The short run alone was insufficient
to establish stable 60 FPS. CPU instrumentation then separated game update, draw preparation
and command recording; average times were approximately 0.80, 7.02 and 4.56 ms respectively.
The dynamic vertex staging and frame uniform allocations now request persistent mapping
while retaining the existing VMA copy/flush path and frame-slot synchronization. Sustained
performance verification of this additional change follows below.

One mapping run overlapped eight clang++ compilation processes in the user's main checkout
(ninja-build PID 2283745). Its mean 17.482 ms and P99 34.321 ms are recorded as contaminated,
not as evidence of a rendering regression or improvement. The next run starts after that build
has exited and samples compiler activity throughout the benchmark.

With both persistent mappings enabled, a sixty-second run sampled 5102 frames:
mean 11.745 ms (85.14 FPS), P95 13.986 ms, P99 16.492 ms, and 0.921% above 16.67 ms.
The compiler monitor observed activity only 0.1 and 1.1 seconds after process launch,
before gameplay initialization and the excluded warmup; none appeared during sampling.
This result is close to the budget and requires repetition. Hidden shadow-path tests
passed with clean validation after the mapping changes.

The uncontaminated mapping repeat averaged 11.889 ms, P95 14.278 ms and P99 17.476 ms.
Persistent mapping alone did not consistently keep P99 within the frame budget.

Scene-owned reusable skinning workers replace per-frame std::async thread creation.
The initial four-worker version (three background workers plus the caller) averaged
10.749 ms (93.03 FPS) over 5574 frames and 59.918 sampled seconds, P95 14.463 ms,
P99 17.700 ms, with 1.633% of frames above budget. No compiler or additional game
process was observed. This improved the mean but still failed the P99 budget.
A separate instrumented run measured mean game update 0.727 ms, draw preparation
5.147 ms and command recording 3.947 ms; its instrumented timings are not pooled
with the ordinary frame measurements. Eight workers averaged 10.589 ms (94.44 FPS),
P95 15.462 ms, P99 17.908 ms and 2.157% above budget, without observed interference.
This did not improve the tail; the implementation retains four workers.

The reusable-worker tests cover vertex equality against serial skinning, unchanged
older draw snapshots, a subsequent changed pose, propagation of singular-pose errors,
recovery after an error, and moving a Scene with live idle workers. Release scene and
graphics_settings CPU tests and hidden shadow-path GPU tests passed; the latter had
clean Vulkan validation output.

Per-pass CPU instrumentation then measured mean Skinned geometry 2.647 ms and
Material preparation 1.188 ms, with 663 draws. Material preparation rewrote five
image and five sampler descriptors for every draw, including shared resources.
It now reuses descriptor indices for identical texture/sampler objects within each
recording. The lookup does not survive the recording, so later binding changes do
not need cross-frame cache invalidation. Each draw retains its own material UBO;
existing per-slot allocation limits and fence ownership are unchanged.
Hidden GPU tests passed after this change, including pixel comparisons for shared
textures, replacing one binding, reordering draws and restoring the shared binding.

The ordinary material-sharing run averaged 10.136 ms (98.66 FPS), P95 14.584 ms,
P99 17.378 ms, with 1.540% above budget and no observed interference. A diagnostic
run logging each frame's wait/record phases found that its 31 frames over budget
averaged 6.987 ms in swapchain acquire, 0.794 ms waiting for the slot fence and
9.928 ms recording/submitting. This motivates a GPU-work comparison rather than
assuming that more CPU workers would address the remaining stalls.

An experimental Native Performance cloud reduction from 24/3 to 16/2 view/light
steps is not yet accepted: its first run overlapped compilation and then another
lc1 process (PID 2408160). The run is contaminated and cannot establish a gain or
regression. The final preset choice requires an uncontaminated comparison.
The preset is restored to 24/3 while waiting for the competing game to exit.

After that game exited, the uncontaminated 16/2 cloud run sampled 5719 frames over
59.898 seconds: mean 10.474 ms (95.48 FPS), P95 15.100 ms, P99 16.437 ms and
0.839% above budget. This clears the P99 budget narrowly; repetition and scripted
movement/view-switching checks remain necessary before accepting the preset.

## Final verification

The final 16/2 preset was retained after these uncontaminated sixty-second samples.
All runs used native 3840×2160, render scale 1.0 and no saved graphics-settings file.

| Final workload | Mean ms | FPS | P95 ms | P99 ms | Frames above 16.67 ms |
|---|---:|---:|---:|---:|---:|
| Default camera, first run | 10.474 | 95.48 | 15.100 | 16.437 | 0.839% |
| Default camera, repeat | 9.832 | 101.70 | 14.455 | 16.629 | 0.985% |
| Walking and changing views | 9.292 | 107.61 | 11.282 | 14.792 | 0.155% |

The motion overlay injects W/D/S/A in three-second intervals and toggles view every
twelve seconds. Only the test copy bypasses the hidden window's focus gate and suppresses
real cursor capture; production input/focus behavior is unchanged. Logs confirm all three
camera modes and 62 distinct player/camera position records. Per-mode P99 was 15.307 ms
for oblique, 14.404 ms for first-person and 14.091 ms for third-person. It uses the normal
simulation, scene update, Renderer, FrameLoop, swapchain acquisition and presentation.

These runs satisfy the tested P99 frame budget, not a guarantee of zero hitches. The default
camera has little P99 margin; visible compositor costs, other saves/scenes, simultaneous
compilation and other GPU applications remain outside the acceptance workload. High still
does not reach 60 FPS on this device. Saved High settings are preserved: select Native
Performance explicitly when such a settings file exists. The user's original worktree,
saves and running processes were not modified or terminated.

Evidence: `clouds16-idle-long.json`, `clouds16-repeat-long.json`, `clouds16-motion.json`,
`clouds16-motion-modes.json` and corresponding logs under `artifacts/4k`.
`build-presentation.py`, `build-motion.py` and `run-default.py` in that directory reproduce
the hidden-window measurement from the configured Release build; source the build's
`generators/conanrun.sh` and set `ALSOFT_DRIVERS=null` before invoking the runner.
The motion workload uses `run-default.py <label> motion`; the ordinary workload omits
the last argument. Run only one instance, without a competing build or game.

Release compilation and graphics_settings CTest passed. The test checks the missing-file
default, preservation of saved High settings, custom round trips and invalid settings.
Windows and remote CI have not been tested for this change. Local logs and the overlay
builder are under artifacts/4k in the worktree and are not shipping runtime code.
