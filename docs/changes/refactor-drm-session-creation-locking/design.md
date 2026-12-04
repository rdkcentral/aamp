## Context

`createDrmSession()` now holds `mDrmSessionLock` only while checking manager state and selecting/reserving a slot. The lock is released before session lookup, state waits, replacement/creation, initialization, callbacks, and license acquisition. Same-identity requests wait on the manager condition variable without retaining the lock; a different key cannot claim an in-progress slot.

The slot contains a raw `DrmSession*`. An active-operation count and resize gate keep the context/cache arrays alive while a create or slot lookup is in flight. Per-slot generations reject stale publication and AAMP license responses. Custom data is request-local. The shared pooled Security Manager session retains its existing semantics and is protected by a dedicated mutex; Security Manager acquisitions remain serialized with one another, while unrelated DRM work can progress.

## Lock Ownership and Ordering

The following describes the locking and lifetime contract implemented by the
refactor.

| Lock | Fields/state it protects | Current use and refactor contract |
|---|---|---|
| `mDrmSessionLock` | Manager state, reservation identity, checked slot/cache publication, and storage-resize admission | Used for short state/slot-selection/reservation transitions. Array-using operations, creates, and slot lookups increment an active-operation count; resizing waits for that count to drain, then blocks new operations until the arrays are replaced. |
| AAMP operation gate | `AampDRMLicenseManager` lifetime, session-indexed downloader/renewal arrays, and operations entering manager wrappers | Shutdown closes admission and drains active AAMP operations before destroying the session manager or downloader storage. Resize closes manager storage admission and drains active users before atomically replacing the downloader and renewal-worker arrays. |
| `DrmSessionContext::sessionMutex` | That slot's `drmSession` pointer and `data` key identity | Protects slot pointer and key data. Reservation and session-identity generations are atomic; reserved key/system identity is protected by `mDrmSessionLock`. The slot lock is released before waits, session creation, initialization, and network/IPC work; sessions are pinned while used outside the lock. |
| `cachedKeyMutex` | Contents of `cachedKeyIDs` entries | Protects key IDs, failed flags, primary-slot status, and creation timestamps. Slot selection takes it under the short manager lock. It does not by itself protect the array allocation; the active-operation/resize gate does. |
| `mContentSecurityManagerSessionMutex` | The shared pooled Security Manager session | Preserves current pool reuse behavior. It is held across Security Manager/Firebolt license acquisition and result association because the API mutates the shared session by reference; only those configured license operations serialize on this lock. A callback may then acquire a slot mutex, so code must never wait for this mutex while holding a slot mutex. |
| `DrmSession::mLifecycleMutex` | `mActiveOperations` and `mMarkedForDestruction` for one session | Used by `AcquireForUse()`, `ReleaseAfterUse()`, and `PrepareForDestruction()`. It does not protect the manager's slot pointer. Use it briefly while pinning or marking a session; do not acquire manager, slot, or cached-key locks while holding it. |

Custom data is now local to each creation request. The manager-wide Security
Manager session remains pooled for compatibility and is protected separately;
this is an intentional exception to full parallelism for Security Manager and
Firebolt license paths only. Ordinary license requests do not acquire this lock.

### Current observed nesting

- Slot selection and reservation-owned cache updates take `mDrmSessionLock` before `cachedKeyMutex`.
- Checked session publication takes `mDrmSessionLock` before a slot mutex. A Security Manager license operation may already hold its pool mutex when it enters that short publication section.
- Renewal identity capture and session pinning take `mDrmSessionLock` before a slot mutex. A renewal carries the slot and the manager-unique session generation, not a raw session pointer.
- Existing-session key matching may take `cachedKeyMutex` while holding the slot mutex. No path takes the manager lock while holding the cache or slot mutex.
- Session replacement detaches the pointer under the slot mutex, then releases the lock before `PrepareForDestruction()` and session creation.
- No path acquires the manager or Security Manager pool mutex while holding
  `cachedKeyMutex` or a slot mutex. Never acquire a slot mutex while holding
  `cachedKeyMutex`.

### Required order after refactoring

1. Use `mDrmSessionLock` for manager-state validation and atomic slot metadata/reservation transitions only. It may precede `cachedKeyMutex` or a slot lock for short checked updates; release it before blocking work.
2. Keep `cachedKeyMutex` out of manager and slot lock acquisition: never acquire a manager or slot lock while holding it. Existing-session identity reads may take it under a slot lock.
3. Pin or detach a session while its pointer is protected by the slot lock. Release the slot lock before session calls that may block, key waits, network/IPC, or `PrepareForDestruction()`.
4. The Security Manager pool mutex may precede the manager and slot locks in the license-completion publication path. Never acquire the pool or manager mutex while holding a slot mutex, and never acquire the pool mutex while holding the manager mutex. Prefer copying/pinning a slot session under its mutex, releasing it, then acquiring the pool mutex.

Session-array resizing waits for active operations and gates new ones. Teardown
invalidates reservation generations before detaching sessions, so late AAMP
responses are rejected before applying keys.

## Teardown and OCDM IPC Contract

The checked-in OpenCDM API (`open_cdm.h`) exposes no cancellation or deadline
operation for a blocking `opencdm_session_update()` call. Closing/removing a
session is not documented as canceling an update already in progress, so the
implementation does not attempt concurrent close as a cancellation mechanism.
Teardown marks the session as destroying, wakes interruptible key-state waits,
and drains existing session pins before freeing it. Consequently, if an OCDM
IPC call never returns, session teardown, Stop, or manager destruction can also
remain blocked indefinitely. This is the safe lifetime policy until the
platform supplies a supported cancellation/deadline contract; a timeout must
not be treated as permission to free a session still in use.

## Goals / Non-Goals

- Goals:
  - Allow independent slots and unrelated manager operations to progress while one request blocks.
  - Keep at most one active creation for a given key/slot and coalesce same-key callers.
  - Ensure an invalidated request cannot publish a session, mutate cached-key failure state, or apply its late license response to a newer slot owner.
  - Preserve session lifetime safety, license error reporting, DRM key validation, and public callback compatibility.
- Non-Goals:
  - Increase the configured number of DRM slots or introduce a general-purpose work queue.
  - Change license protocol, retry policy, DRM key selection, or player-facing APIs.
  - Guarantee progress when every eligible slot is occupied; retain the existing no-eligible-slot failure path.

## Decisions

- **Reserve, perform blocking work, then publish.** Under short synchronization, check manager state, choose a slot, and record a reservation containing the key identity and a monotonically changing generation. Release manager and slot locks before waits, session creation, initialization, network, or IPC work. Reacquire only to publish state if the manager is active and the reservation generation still matches.
- **Define reservation identity using existing reuse semantics.** A request has the same reservation identity when its DRM system matches and its requested key ID matches the slot's cached key-ID set, using the same key-ID comparison already used by `getDrmSession()`. This preserves existing session reuse behavior; a matching key ID under a different DRM system is not the same reservation.
- **Coalesce matching in-progress requests.** A caller matching an in-progress reservation joins it and receives its terminal result. It must not create another session or issue another license request. If the owner fails, joined callers receive the existing failure result; the slot's failed-key state continues to prevent an immediate duplicate attempt according to current cache behavior.
- **Treat reservations as unavailable to other keys.** A different reservation identity cannot claim an in-progress slot. If no eligible non-primary, unreserved slot remains, return through the existing no-slot failure path (`KEY_ERROR`, then a null session result) without waiting on a queue. A same-identity caller may still join its existing reservation.
- **Make request identity explicit.** License callbacks must be able to associate challenge and response handling with the reservation that started them. Add an internal request context (slot plus generation, and any needed request-local state). Preserve existing callback registration through an adapter if the callback type changes.
- **Pin only while accessing a session.** Obtain `DrmSession::AcquireForUse()` while the slot pointer is protected, then release the slot mutex before invoking session methods. Pair every successful acquire with `ReleaseAfterUse()`. Do not keep a session pointer in use across a network wait: retain request identity, then reacquire/validate the current slot generation and pin the session before applying a response.
- **Invalidate before teardown/replacement.** Stop, cleanup, and a newer reservation advance or invalidate the generation before detaching a slot. Late callbacks detect invalidation and discard their result. `PrepareForDestruction()` remains responsible for aborting key waits and draining active session operations before deletion.
- **Separate request state from manager state.** Make custom data and Security Manager session results request- or slot-scoped where concurrent requests could otherwise overwrite `mCustomData` or `mContentSecurityManagerSession`.
- **Define lock ordering.** Keep the manager-wide lock out of blocking operations and avoid nesting it with a slot mutex. Document the order for slot reservation, cached-key metadata, and session lifetime operations; keep critical sections limited to atomic metadata/pointer transitions.

## Alternatives Considered

- Keep `mDrmSessionLock` and only add a timeout: rejected because it retains cross-slot serialization.
- Drop the manager lock but keep `sessionMutex` around network/IPC: rejected because it still blocks cleanup and same-slot users for the full license latency and does not satisfy the selected lock-scope requirement.
- Drop locks without reservation generations or session pins: rejected because concurrent requests, teardown, and late license responses can race slot reuse and cause use-after-free or publish stale sessions.
- Queue all requests when slots are busy: rejected for this change because it adds unbounded wait/cancellation policy not needed to remove global cross-slot contention.

## Risks / Trade-offs

- **Race-prone state transition refactor** → Use generation-checked reservations, atomic manager-guarded cache/session publication, and deterministic concurrency tests.
- **Uninterruptible OCDM calls can delay teardown** → The checked-in `open_cdm.h` has no supported cancellation/deadline API for `opencdm_session_update()` (nor a guarantee that concurrent close cancels it). `PrepareForDestruction()` therefore waits until all pinned operations finish rather than freeing an in-use session after a timeout. `abortKeyWait()` wakes adapter event waits but cannot cancel an OCDM IPC already in progress; teardown may wait indefinitely if that IPC never returns.
- **Late network/license result after Stop** → Invalidate request generation and validate it before response application or publication.
- **Late renewal after slot reuse** → Capture the originating session generation when scheduling renewal; invalidate it on Stop, clear, replacement, or a new slot owner. Validate before challenge generation and before response application, pinning only the matching session.
- **Shared manager fields corrupt concurrent requests** → Move mutable request outputs to local/slot-owned state and add overlapping-request tests.
- **Callback compatibility** → Keep existing registration API via an adapter; add compile-time tests or existing callback tests for the legacy path.
- **All slots reserved** → Preserve current failure behavior; document that this avoids introducing a queue but can reject a concurrent request when no eligible slot is available.

## Migration Plan

1. Add reservation state/generation and request identity without changing player-facing calls.
2. Refactor selection and publication around short critical sections; keep cleanup and failure paths generation-aware.
3. Move blocking session and license operations outside manager and slot locks, with session pinning and response revalidation.
4. Run targeted middleware/AAMP tests, then the broader DRM unit-test suites. No persistent data migration is required.

## Open Questions

- The platform must define a supported cancellation/deadline contract for
  blocking OCDM IPC before teardown can provide bounded completion. Until
  then, safe teardown may wait indefinitely as described above.
- The configured slot capacity and existing no-eligible-slot failure behavior
  are intentionally unchanged.
