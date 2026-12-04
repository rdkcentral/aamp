## 1. Specify slot reservation and request identity

- [x] 1.1 Add per-slot reservation state and a generation/token that distinguishes successive owners of the same slot.
- [x] 1.2 Define reservation identity (DRM system plus existing cached key-ID matching), same-identity coalescing and failure propagation, and the existing no-eligible-slot failure path.
- [x] 1.3 Add an internal license request context and route legacy license callback registrations through a slot-based compatibility adapter.
- [x] 1.4 Document current and target lock order and the fields protected by manager, slot, cached-key, and session-lifecycle synchronization.

## 2. Refactor session lookup and publication

- [x] 2.1 Limit manager-wide locking to manager-state validation, slot reservation/lookup, and publication metadata transitions.
- [x] 2.2 Move blocking wait, session replacement/creation, and initialization outside the manager-wide lock.
- [x] 2.3 Publish session pointers and associated key metadata only when the reservation generation is still current; safely dispose of stale or failed results.
- [x] 2.4 Keep concurrent same-key callers attached to one in-progress reservation and ensure a different key cannot overwrite a reserved slot.

## 3. Make license work independent of blocking locks

- [x] 3.1 Pin the selected session while generating its challenge, then release the slot lock and session guard before network/IPC waits.
- [x] 3.2 Carry reservation identity through license callbacks and validate it before processing a response.
- [x] 3.3 Reacquire the slot protection and session lifetime guard before applying a license; discard responses for invalidated generations.
- [x] 3.4 Keep custom data request-local and protect the shared pooled Security Manager session with a dedicated lock; only configured Security Manager/Firebolt license operations remain serialized for compatibility.
- [x] 3.5 Make Stop, cleanup, and slot replacement invalidate reservations before teardown; preserve `PrepareForDestruction()` behavior and balance every acquired session guard.

## 4. Verify concurrency and compatibility

- [ ] 4.1 Add deterministic tests proving a delayed wait/license operation in one slot does not block creation or manager work in another slot.
- [ ] 4.2 Add tests proving concurrent same-key requests coalesce and create/apply a license only once.
- [ ] 4.3 Add a test proving a different-key request follows the existing `KEY_ERROR`/null result when no eligible slot is available; a matching same-identity request must still join its reservation.
- [ ] 4.4 Add tests proving Stop/replacement invalidates a delayed response and stale work cannot publish into a reused slot.
- [ ] 4.5 Add tests for session guard release on success, failure, cancellation, and callback errors, plus compatibility of existing license callback registration.
- [ ] 4.6 Run `DrmSessionManagerTests`, OCDM adapter/DRM tests, focused AAMP license tests, and the relevant build/type/compiler checks.
