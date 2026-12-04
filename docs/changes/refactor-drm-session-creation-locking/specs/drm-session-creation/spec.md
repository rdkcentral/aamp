## ADDED Requirements

### Requirement: DRM session creation uses short reservation and publication locks
The system SHALL protect manager state and slot selection with short critical sections, perform blocking session and license work without holding the manager-wide session lock, and publish the completed session only if its slot reservation remains current.

#### Scenario: Slow creation in one slot does not serialize another slot
- **WHEN** session creation or license acquisition for one reserved slot is delayed
- **THEN** a request for a different eligible slot can perform lookup and progress without waiting for the delayed request's blocking work

#### Scenario: Current reservation publishes a ready session
- **WHEN** session creation and license processing complete while the manager remains active and the slot reservation generation is unchanged
- **THEN** the session and its associated key metadata are published atomically for that reservation

### Requirement: Concurrent requests with the same DRM key identity coalesce
The system SHALL treat requests as having the same reservation identity when their DRM system matches and their requested key ID matches the slot's cached key-ID set under the existing `getDrmSession()` matching rules. A caller with the same identity as an in-progress reservation SHALL join it and receive its terminal result without starting another session or license operation.

#### Scenario: Matching request arrives during creation
- **WHEN** a caller requests a key ID already represented by an in-progress reservation for the same DRM system
- **THEN** the caller joins that reservation and receives its success or failure result without creating a duplicate session or issuing a duplicate license request

#### Scenario: Matching key ID uses a different DRM system
- **WHEN** a caller requests a key ID present in an in-progress reservation but its DRM system differs
- **THEN** the caller does not join that reservation and follows normal slot selection rules

#### Scenario: In-progress reservation fails
- **WHEN** a reservation owner fails to create the session or acquire a usable key
- **THEN** joined callers receive the existing failure result and the slot retains the existing failed-key behavior

#### Scenario: No eligible slot is available
- **WHEN** a request has no matching in-progress reservation and every non-primary slot is either reserved for another key or otherwise ineligible
- **THEN** the request follows the existing no-slot path (`KEY_ERROR` and a null session result) without waiting for a slot queue

### Requirement: Blocking DRM work does not hold the per-slot mutex
The system SHALL release the slot mutex during blocking session waits, session creation/initialization, and license network or IPC operations, while protecting each session method call with a valid session lifetime guard.

#### Scenario: Session operation runs outside the slot mutex
- **WHEN** a request invokes a DRM session method
- **THEN** it pins the session while the slot pointer is protected, releases the slot mutex before the operation, and releases the session guard after the operation completes

#### Scenario: License transport is delayed
- **WHEN** a license request is waiting on network or middleware IPC
- **THEN** neither the manager-wide session lock nor the slot mutex is held by that request

### Requirement: Invalidated session work cannot publish or apply a stale response
The system SHALL associate asynchronous/blocking creation and license work with a slot reservation generation, invalidate that generation before teardown or replacement, and reject results that no longer belong to the current reservation.

#### Scenario: Stop invalidates an in-flight license request
- **WHEN** Stop or cleanup invalidates a slot while its license request is waiting outside the slot lock
- **THEN** the late response is discarded and is not applied to a session or published into a later slot generation

#### Scenario: Slot is reused before old work completes
- **WHEN** a newer reservation takes ownership of a slot before an older request completes
- **THEN** the older request detects the generation mismatch and cannot alter the newer session pointer, key metadata, or Security Manager state
