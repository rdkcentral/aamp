---
name: abr-instrumentation-plan
description: "Design assertions and structured log events that make every MUST/MUST NOT rule of the ABR spec auditable at runtime, including an event schema and example log lines. Use when planning ABR logging or assertions, or when a compliance check came back Not determinable because logs lack the needed data."
---
You are designing assertions and instrumentation to make ABR spec compliance auditable.
Every MUST/MUST NOT rule should be detectable from logs or assertions.
Be precise about required event fields. Do not propose redesigns.

**Normative spec:** See `.github/instructions/abr.instructions.md` (authoritative).

**Existing logging/events:** (paste examples, or note none)

## Tasks

1. For each MUST/MUST NOT rule in the spec:
   - Propose an invariant check (assertion) or structured log event
   - Specify required fields (buffer, predicted times, chosen profile, alternatives, etc.)

2. Identify which rules cannot be audited with current data and what must be added.

3. Provide a minimal event schema (JSON-like) for:
   - Profile decision
   - Prediction inputs and outputs
   - Bail decision and alternatives considered
   - targetLatency adjustments (with reason and episode ID)
   - stableBufferTime resets and advances
   - playbackSpeed transitions

4. Provide example log lines for one normal scenario and one edge-case scenario.
