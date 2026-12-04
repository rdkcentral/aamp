## Why

`DrmSessionManager::createDrmSession()` currently holds `mDrmSessionLock` while it selects a slot, waits for an existing key, creates and initializes sessions, and calls the license-acquisition callback. A slow key wait, OCDM operation, license server, or Security Manager therefore blocks unrelated session slots and manager operations.

## What Changes

- Replace the whole-call manager lock with a short reservation/lookup phase and a short publication phase.
- Release both the manager-wide lock and the per-slot `sessionMutex` during blocking session creation, key waits, and license network/IPC work.
- Coordinate in-progress work per slot; coalesce requests for the same key and identify stale completions with a reservation generation.
- Pin a session while calling it, revalidate the reservation before applying a license response, and discard results invalidated by teardown or a newer slot owner.
- Keep the fixed slot capacity and current no-eligible-slot failure path; do not add a queue or change player-facing session APIs.

No intentional player-facing behavior or API break is proposed. If the license callback needs request identity, retain existing callback registrations through a compatibility adapter while adding the internal request context.

## Impact

- Affected specs: `drm-session-creation` (new; no existing `docs/specs` found).
- Affected code: `middleware/drm/DrmSessionManager.{h,cpp}`, `middleware/drm/DrmSession.{h,cpp}`, `middleware/drm/DrmSessionFactory.*`, `middleware/drm/ocdm/*`, and the AAMP license callback in `drm/AampDRMLicManager.{h,cpp}`.
- Affected tests: middleware `DrmSessionManagerTests`, OCDM adapter tests, and focused AAMP license-manager tests.
- Internal synchronization and callback context may change; preserve source compatibility for existing callback registration where practical.
