# Tests

Test observable behavior and explicit contracts, not the current implementation.

- Before adding or retaining an assertion, ask: if it fails, does that demonstrate a broken feature or contract? If it only reports that the implementation changed, remove it or test the behavior instead.
- Do not pin tuning defaults, internal collection sizes, mesh counts, animation key times, or algorithm constants merely because those are the current values.
- Numeric assertions are appropriate when the numbers follow from explicit test inputs or a functional rule: damage reduces health by the requested amount, saved values survive loading, collision prevents crossing a wall, and one input triggers one action.
- Prefer controlled fixtures and observable outcomes. For configurable behavior, set the relevant input explicitly; for tuning, test the required effect or relationship instead of copying the production formula into the test.
- Preserve meaningful boundary, failure, regression, ownership/lifetime and CPU/GPU interface checks. Do not remove an assertion solely because it uses a number, a count, or a compile-time check.
- Do not replace a precise functional test with a weak assertion just to make it pass. Keep unrelated tests and production behavior unchanged, and run the checks affected by test edits.
