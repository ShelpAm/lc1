# AGENTS.md

Avoid unnecessary secondary labels and descriptions. Let the layout do the explaining.

Fix a bug at its cause, reasoning from first principles and established best practice. Do not patch over the symptom

Follow DRY and SOLID principles.

1、要为一个推测出来的、几乎不会发生的并发或安全边界加复杂度之前，先跟用户讲清楚：具体会出什么问题、概率多大、要多写多少，用户点头了再加。不许为了「理论上更稳」悄悄扩大范围。

2、外面进来的数据只在入口校验一次，往里传就用定好类型的值，不要每一层再判断一遍。

3、只用一次的逻辑不要提前抽成函数，直接写在调用的地方，除非它会复用，或者真藏着一块复杂的东西。

4、能不用 try/catch 就不用，能一个函数写完就别拆。

不要在随时可能改变的地方加validate。

## Scope and workflow

- C++23, Vulkan 1.4 with vulkan-hpp / `vk::raii`, VMA-Hpp, GLFW and Slang.
  Linux first, Windows supported. No third-party rendering abstraction or volk.
- Read the relevant entry in [docs/README.md](docs/README.md) before editing a subsystem.
  Subsystem contracts belong in those documents; do not duplicate them here.
- Architecture may change to meet requirements. Tell the user explicitly if you want to make changes to the architecture. Update the affected contract with the code;
  do not treat current implementation as an immutable design or add speculative infrastructure.
- Keep changes scoped to the task. Preserve unrelated edits, including staged changes, and
  user comments and intentional code choices, including committed ones. Do not remove or
  rewrite them merely for cleanup or stylistic preference; suggest such changes instead.
- Investigate the full diagnostic and
  configuration; distinguish evidence from hypotheses. Fix causes without weakening contracts,
  removing `constexpr`, disabling checks or suppressing compiler jobs to hide failures.

## Build and verification

When changing behavior, fixtures or test registration, follow the [test contracts and runtime isolation rules](tests/AGENTS.md).

Use [BUILD.md](BUILD.md) for prerequisites, profiles, runtime environment and GPU test commands.

```sh
make
make run
ctest --test-dir build/linux-x86_64/Debug --output-on-failure --no-tests=error
```

- Keep build trees separate by platform, build type and toolchain; specify Conan build type.
- Check defaults before adding overrides. Local `JOBS=8` is a memory limit, not CI policy.
- Run checks appropriate to the change. Report compilation, CPU tests, GPU execution and
  platform coverage separately; local success does not establish remote CI success.
- Rendering checks require clean validation output. `enable_validation: false` is an explicit
  diagnostic/performance opt-out and cannot establish validation success.

## C++ conventions

- Follow the C++ Core Guidelines. Types/enumerators: `PascalCase`; functions, variables and
  constants: `snake_case`; private members: trailing `_`; macros: `ALL_CAPS`.
  No type/scope/storage prefixes; preserve Vulkan API spelling.
- Headers: `.hpp` with `#pragma once`; sources: `.cpp`. Run
  `clang-format --style=file -i <changed .hpp/.cpp files>` before finishing C++ changes.
- Prefer standard-library facilities, `const`/`constexpr` and views (`std::span`,
  `std::string_view`). Check preconditions, boundaries and return types.
- Use RAII rather than `init()`/`destroy()` or owning raw pointers. Non-owning members use
  pointers; document required non-null borrows and lifetimes. Reference parameters/returns are fine.
- No C-style casts. Explain the C API requirement for each `reinterpret_cast`.
- Use `throw lc1::Error(...)`, without subclasses or parallel error-code/out-param schemes.
  Log `diagnostic()`, show `what()` in UI, and preserve `location()` when adding context.
  Let `vk::SystemError` carry Vulkan diagnostics without routine wrapping.
- Preserve both intentional Debug `throw;` handlers in `main`; Release returns `EXIT_FAILURE`.

## Required reading by change

| Change | Contract |
|---|---|
| Module boundaries, session update, application lifetime | [Code layout](docs/technical-design/code-layout.md) |
| Gameplay goals, map, shared world and views | [Core systems](docs/game-design/content.md), [continent gameplay](docs/game-design/continent.md), [world map](docs/technical-design/world-map.md), [continent](docs/technical-design/continent.md) |
| Character intent, coordinates, import correction | [Character](docs/technical-design/character.md) |
| Device input, actions, focus and cursor capture | [Input](docs/technical-design/input.md) |
| CPU/GPU resource loading and borrowed lifetimes | [Resources](docs/technical-design/resources.md) |
| Vulkan layers, dispatch, device and VMA setup | [Vulkan layers](docs/technical-design/vulkan-layers.md) |
| Frame slots, swapchain, submission and synchronization | [Vulkan frame](docs/technical-design/vulkan-minimal.md) |
| Shader stages, dynamic state, descriptor heaps | [Shader objects](docs/technical-design/shader-objects.md), [heap interfaces](docs/technical-design/heap-struct-generator.md), [heap tests](docs/technical-design/descriptor-heap-test.md) |
| Materials, normal maps, MSAA and output encoding | [Lighting](docs/technical-design/lighting.md) |
| BLAS/TLAS, shadow sampling and temporal history | [Ray-query shadows](docs/technical-design/ray-query-shadows.md) |
| Dependencies, Conan and platform linking | [Build guide](BUILD.md) |
| CI, Slang, XKB, Wine or driver workarounds | [CI](docs/technical-design/development/ci.md), [environment](docs/technical-design/development/development-environment.md), [external defects](docs/technical-design/external-defects.md) |

## Maintaining guidance

- Keep AI-proposed plans, including additions to existing documents, in
  [docs/game-design/ai-generated/](docs/game-design/ai-generated/README.md).
  Treat “记下来” as a request to archive the proposal only. Move a point into the
  official design documents or Roadmap only after a human explicitly approves it.
- Keep one primary document per contract; link instead of copying implementation summaries.
- Put dated investigations and superseded plans in [history](docs/history/README.md).
  Keep active external workarounds in [external defects](docs/technical-design/external-defects.md).
- Distinguish implemented behavior from future plans. Do not remove a durable constraint
  merely because current code disagrees with it.
