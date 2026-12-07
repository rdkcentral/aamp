# Copilot Instructions

This directory contains the GitHub Copilot instruction files that load
automatically through their `applyTo` glob. Keep them short: everything here is
added to the model's context whenever a matching file is in play.

## Files

- **`aamp.instructions.md`** — AAMP architecture and current ("as-is")
  conventions: file naming, include guards, logging macros. Activates on C/C++
  sources.
- **`cpp.instructions.md`** — C++17 coding standards, documentation style,
  ownership, error handling, and the legacy-code modernisation policy.
  Canonical home for general C++ rules.
- **`abr.instructions.md`** — Normative functional spec for ABR and
  latency-control logic. Activates on `abr/**`. Use with the `/abr-*` skills
  in `.github/skills/`.
- **`l1-tests.instructions.md`** — Short summary of the non-negotiable L1 test
  rules. Activates on `test/utests/**`.
- **`copilot-review-behaviour.instructions.md`** — Scope and quality rules for
  pull request reviews.

## Related locations
- `.github/copilot-instructions.md` — repository-wide rules, always loaded.
- `.github/skills/aamp-l1-testing/` — the full L1 workflow, structure,
  fake/mock, oracle and review guidance. Loaded on demand, and followed by the
  `@l1-test-engineer` agent in `.github/agents/`.
- `.github/skills/` — task skills (`/abr-*`, `/aamp-log-debug`,
  `/cyclomatic-complexity`, `/l1-contract-first`,
  `/verify-direct-rialto-docs`). Each is a folder with a `SKILL.md`.
- `AGENTS.md` (repository root) — build and run notes for coding agents.

## Conventions
- Canonical-home rule: each policy lives in one file. Other files refer to it
  by name rather than restating it.
- Keep content AAMP-specific. Do not add generic language tutorials or code
  examples that a model already knows.
- Verify file names, paths and commands against the repository when editing.
- Do not introduce C++20 language or library features in active code.
- Do not broaden `applyTo` globs without justification.
