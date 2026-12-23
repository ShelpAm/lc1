# Tests

Test observable behavior and explicit contracts, not the current implementation.

- Before adding or retaining an assertion, ask: if it fails, does that demonstrate a broken feature or contract? If it only reports that the implementation changed, remove it or test the behavior instead.
- Do not pin tuning defaults, internal collection sizes, mesh counts, animation key times, or algorithm constants merely because those are the current values.
- Numeric assertions are appropriate when the numbers follow from explicit test inputs or a functional rule: damage reduces health by the requested amount, saved values survive loading, collision prevents crossing a wall, and one input triggers one action.
- Prefer controlled fixtures and observable outcomes. For configurable behavior, set the relevant input explicitly; for tuning, test the required effect or relationship instead of copying the production formula into the test.
- Preserve meaningful boundary, failure, regression, ownership/lifetime and CPU/GPU interface checks. Do not remove an assertion solely because it uses a number, a count, or a compile-time check.
- Do not replace a precise functional test with a weak assertion just to make it pass. Keep unrelated tests and production behavior unchanged, and run the checks affected by test edits.

## Mutable content and regression tests

- When writing or reviewing a test, identify the behavior it protects. Would a valid edit to the demo map, seed save, dialogue order, assets or tuning break the test while that behavior still works? If so, remove the dependency from both setup and assertions. Moving the test to another suite does not resolve the dependency.
- Give behavior tests controlled inputs. For example, supply a patrol route and arrival radius and check that the NPC reaches the destination and returns. For a crafting test, select the response by ID. Use fixed positions in a menu fixture when testing input order itself. Checks of shipped content should enforce only its explicit contracts.
- Keep precise numeric expectations grounded in a design rule or explicit fixture inputs. For example, [the crouch contract](../docs/technical-design/character.md#下蹲与站起) specifies a duration and a height ratio. Preserve those checks. When the basis for a value or tolerance is unclear, trace it to the relevant design or regression before changing it.
- When decoupling a regression test, preserve the original trigger and the specific wrong outcome it detects. Verify that the test still catches the defect when reproducible, and that an unrelated content edit no longer breaks it.
