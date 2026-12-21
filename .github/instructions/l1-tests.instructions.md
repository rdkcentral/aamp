---
description: L1 unit test rules summary; full workflow lives in the aamp-l1-testing skill
applyTo:
  - "test/utests/**"
---

# L1 Unit Tests

For creating, reviewing or diagnosing L1 tests, use the `aamp-l1-testing` skill
(`.github/skills/aamp-l1-testing/SKILL.md`) or the `@l1-test-engineer` agent.
Read the skill files before writing or reviewing tests. They are the only home
for L1 build, structure, fake/mock, oracle and review rules.

Non-negotiable rules:
- Tests live in `test/utests/tests/[ComponentName]Tests/`. Check for an
  existing suite before creating one.
- New suites: run `cd test/utests && ./run.sh` first. Do not invent other
  build commands.
- Link `fakes` first and include only the component under test as a source.
- Assert on the component's behaviour, never on fake or mock behaviour.
- Derive the expected behaviour (the oracle) from the contract, not from what
  the code currently does.
