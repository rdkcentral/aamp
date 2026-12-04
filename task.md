# DRM Session Locking Review Follow-up

## Goal

Address the concurrency and lifetime risks identified in the review of the
DRM session-creation lock-scope change. Preserve parallel progress for unrelated
slots while ensuring teardown, renewals, callbacks, and slot reuse cannot
deadlock or operate on stale session state.

## Ordered Tasks

### 1. Resolve Security Manager lock ordering

- [x] 1.1 Define and enforce one lock order for the Security Manager pool mutex
  and per-slot `sessionMutex`; no thread may wait for the pool mutex while
  holding a slot mutex if a license callback can hold the pool mutex while
  acquiring that slot.
- [x] 1.2 Review the ready-session reuse path and Security Manager/Firebolt
  renewal path against that lock order.
- [x] 1.3 Add a deterministic regression test that overlaps a delayed renewal
  response with a create/reuse request for the same slot and proves both
  operations complete without deadlock.

### 2. Guarantee session lifetime during blocking operations

**Current interim policy:** teardown waits until all pins are released; it does
not delete an active session after a timeout. Follow-up task 8 must resolve the
unbounded-wait risk without permitting use-after-free.

- [x] 2.1 Ensure teardown cannot delete a `DrmSession` while any pinned
  initialization, key-processing, state-wait, or decrypt operation is still
  using it, including when an OCDM IPC call exceeds the current destruction
  timeout.
- [x] 2.2 Verify cancellation/abort behavior for each blocking operation;
  distinguish interruptible event waits from blocking calls that cannot be
  cancelled by signaling an event.
- [x] 2.3 Add deterministic teardown tests for a delayed initialization call
  and a delayed `opencdm_session_update()` call; verify no use-after-free and
  that teardown has a defined completion/error outcome.

### 3. Make all slot side effects reservation-owned

- [x] 3.1 Before changing cached-key failure state or publishing session
  metadata after blocking work, verify that the request still owns the slot
  generation.
- [x] 3.2 Audit initialization failure, license failure, multi-key
  validation, cancellation, and fake-tune paths for writes that can affect a
  newer reservation.
- [x] 3.3 Add a deterministic test where request A is invalidated while delayed,
  request B reuses the slot, and A's late failure cannot mark B's key entry
  failed or otherwise change B's state.

### 4. Carry session identity through renewal

- [x] 4.1 Associate each renewal with the originating session identity and
  generation rather than only a slot number.
- [x] 4.2 Reject renewal challenge generation and response application if the
  originating session was replaced, cleared, or the slot was reused.
- [x] 4.3 Test slot reuse between renewal scheduling, challenge generation, and
  response processing; confirm a stale renewal cannot affect the new session.

### 5. Cover all session-array users during resize and destruction

- [x] 5.1 Audit every reader of `drmSessionContexts`, `cachedKeyIDs`, and
  session-slot-indexed AAMP state; include renewal workers and callbacks in
  storage-lifetime admission/drain rules.
- [x] 5.2 Close admission and drain all admitted users before session-array
  resize or manager destruction. Include active creates, callbacks, renewal
  workers, and license-network operations; do not rely on `clearSessionData()`
  alone to wait for other active requests.
- [x] 5.3 Add a deterministic manager storage-admission test modeling an
  in-flight renewal identity lookup overlapping a session-count update; verify
  resize waits for the lookup and does not expose stale slot storage.
- [x] 5.4 Add a test that destroys the manager while a create/license callback
  is blocked; verify destruction waits for the request to exit before freeing
  manager state and that the request does not access freed context/cache data.

### 6. Complete concurrency validation

- [ ] 6.1 Add deterministic tests for cross-slot progress, same-key coalescing,
  no-eligible-slot behavior, and stale responses after slot reuse.
- [ ] 6.2 Verify every successful session lifetime pin is released on success,
  failure, cancellation, and callback error paths.
- [ ] 6.3 Run `DrmSessionManagerTests`, OCDM adapter/DRM tests, focused AAMP
  license tests, and the relevant build/compiler checks.
- [x] 6.4 Record any platform-specific assumptions that cannot be exercised in
  the test environment, especially OCDM IPC cancellation and teardown timing.

### 7. Make session teardown safe for reentrant callbacks

- [x] 7.1 Change teardown so it prevents new session pins and detaches or marks
  the session as closing under the slot lock, then releases that lock before
  waiting for existing pins to drain. Keep the session object alive until the
  drain completes.
- [x] 7.2 Add a deterministic test where a pinned OpenCDM operation invokes a
  renewal callback that needs the slot lock while teardown is in progress;
  verify both callback and teardown complete without deadlock.

### 8. Define bounded behavior for blocked OCDM IPC during teardown

- [x] 8.1 Determine whether the supported OCDM API provides a cancellation or
  deadline for blocking IPC. Implement a teardown strategy with a defined
  completion/error outcome; never free a session while an operation may still
  access it. If the IPC cannot be interrupted, document the platform limitation
  and the resulting shutdown contract rather than silently treating a timeout
  as safe reclamation.
- [x] 8.2 Add a test with a deliberately stalled `opencdm_session_update()`;
  verify the selected teardown outcome, pin/lifetime safety, and that Stop or
  manager destruction does not deadlock on a slot mutex.
