# Project Context

## Purpose

AAMP (Advanced Adaptive Media Player), also called the Universal Video Engine
(UVE), is a native playback engine built on GStreamer. It supports adaptive
streaming and playback of HLS, MPEG-DASH, progressive media, and related
operator/device integrations. The repository includes the player, middleware
interfaces and DRM support, stream parsers, subtitles, time-shift buffer (TSB)
components, and test suites.

Start with [README.md](README.md), [AAMP-UVE-API.md](AAMP-UVE-API.md), and
[UbuntuSetup.md](UbuntuSetup.md) for user-facing overview, API, and setup
information.

## Tech Stack

- C++17 for the player and middleware (`CMAKE_CXX_STANDARD` is set in the
  root and middleware CMake projects).
- CMake for project configuration and builds; pkg-config resolves most
  system/library dependencies.
- GStreamer 1.x for media pipelines and playback. The current root CMake
  configuration requires GStreamer 1.18.0 or newer.
- GStreamer middleware/player interfaces and DRM adapters, including OpenCDM
  where enabled.
- libcurl, OpenSSL, libxml2, libdash, libcjson, uuid, and threads.
- GoogleTest and GoogleMock for C++ unit tests.
- GLib and JavaScriptCoreGTK are additional middleware unit-test dependencies
  on supported platforms.
- Kotlin/JavaScript bindings and platform-specific C/C++ integration code are
  present alongside the native player.

There is no top-level `package.json`, `requirements.txt`, or equivalent
application package manifest. Build dependencies and options are defined in
the root and component `CMakeLists.txt` files. The older Ubuntu setup guide
mentions GStreamer 1.16; follow the current CMake requirement when they differ.

## Project Conventions

### Code Style

- Match the surrounding C++ style: tabs are common for indentation; braces and
  line breaks follow the existing file; avoid broad formatting-only changes.
- Types use PascalCase (for example, `DrmSessionManager`); methods commonly
  use camelCase (for example, `createDrmSession`); member names commonly use
  `m`-prefixed camelCase; constants and macros are often uppercase.
- Keep public interfaces and implementation in corresponding `.h`/`.cpp`
  files. Middleware-specific implementations and tests belong under
  `middleware/`.
- Preserve existing logging, error propagation, and ownership conventions.
  Do not convert a failure into a success-shaped fallback.
- No repository-wide formatter or `.clang-format` policy was found; follow
  nearby code and compiler settings in CMake.

### Architecture Patterns

- The root contains AAMP player and streaming code. `dash/`, `downloader/`,
  `drm/`, `isobmff/`, `subtitle/`, `subtec/`, and `tsb/` hold related
  streaming, DRM, container, subtitle, and time-shift components.
- `middleware/` builds `playergstinterface` and contains middleware DRM
  sessions, OpenCDM adapters, GStreamer plugins, external service interfaces,
  and a dedicated middleware unit-test tree.
- DRM helpers parse DRM metadata and construct license requests; the
  `DrmSessionManager` selects/reuses a session slot, creates and initializes
  a `DrmSession`, and invokes a registered license callback. `AampDRMLicenseManager`
  supplies that callback and handles challenge generation, token retrieval,
  license transport, response processing, and key application.
- `DrmSessionManager` stores raw session pointers in fixed session slots and
  tracks key IDs and slot status in cached-key metadata. Session lifetime
  operations must coordinate slot publication, the slot's `sessionMutex`,
  and `DrmSession::AcquireForUse()` / `ReleaseAfterUse()` guards.
- `DrmSession::PrepareForDestruction()` marks a session unavailable, aborts
  supported key waits, and waits without a timeout for active guarded users
  before deletion. Adapter event waits can be aborted, but an in-flight OCDM
  IPC call cannot be cancelled by signaling those events, so teardown may wait
  for that call to return. Every new raw-pointer call path must pin the session
  before releasing the lock that protects access to its slot pointer.
- No symbol named `m_sessionCreator` was found in this checkout. The blocking
  work discussed here is performed by `DrmSessionFactory`,
  `initializeDrmSession()`, `AcquireLicenseCb`, and the AAMP license-manager
  callback.

#### DRM license-acquisition workflow and lock contention

1. A DRM caller (for example, through `drm/DrmInterface.cpp` or the GStreamer
   DRM plugin) calls the AAMP or middleware `createDrmSession()` path.
2. `DrmSessionManager::createDrmSession()` checks manager state and reserves a
   slot under `mDrmSessionLock`. It releases the manager lock before session
   waits, replacement/creation, initialization, callbacks, and license work.
   An active-operation count and resize gate keep the raw slot/cache arrays
   alive while those operations run.
3. `getDrmSession()` matches a cached key or chooses the oldest eligible
   non-primary, unreserved slot. Same-system/same-key callers wait for the
   reservation to finish; a different key cannot claim that slot. Session
   waits, replacement, and factory creation occur outside the manager lock.
   Reservation generations guard publication and cleanup.
4. `initializeDrmSession()` generates init data and calls
   `generateDRMSession()` while holding a session lifetime pin, but not the
   slot mutex or manager mutex.
5. The manager invokes a request-context license callback. AAMP pins the
   selected session while generating the challenge, then releases the slot
   mutex and session pin before network work. The response is checked against
   the reservation generation and the session is pinned again before applying
   the key. Legacy slot-based callback registration remains supported.
6. The Security Manager/Firebolt paths retain pooled-session behavior. Because
   the API mutates the manager-owned session by reference, those configured
   license operations use a separate mutex through acquisition and result
   association. Ordinary license requests do not take this lock. Custom
   session data is request-local.

The current implementation uses `mDrmSessionLock` only for short manager-state,
slot-selection, reservation, and storage-admission transitions. Waits, session
replacement/creation, initialization, callbacks, and ordinary license work
run without it. Slot generations and session lifetime pins protect unlocked
work; a result is published only if its reservation remains current. The
active-operation count prevents session-array resizing while operations are
using those arrays. This lock-scope change was not part of PR
`rdkcentral/middleware-player-interface#392`; that PR addressed aborting OCDM
key waits during teardown.

The Security Manager/Firebolt pool mutex is intentionally held across its
blocking license path because the API mutates a shared pooled session by
reference. This serializes only those configured operations, not ordinary
license work or manager-wide operations.

### Testing Strategy

- CMake unit tests use GoogleTest/GoogleMock. Middleware tests are under
  `middleware/test/utests/tests/`; root AAMP tests are under
  `test/utests/tests/`.
- Focus DRM changes with the closest existing suites:
  `OCDMSessionAdapter`, `DrmSessionManagerTests`, and `DrmOcdm`.
- Add focused tests for new behavior and concurrency edges, using the
  repository's fake/mock OpenCDM and DRM helpers. Prefer deterministic
  synchronization over sleeps for race tests.
- Root CMake includes root unit tests when `UTEST_ENABLED` is set.
  Middleware unit tests have their own CMake project and register tests with
  CTest through `player_utest_run_add()`.
- Build and test commands depend on the target platform and configured
  dependencies; see the component CMake files and [UbuntuSetup.md](UbuntuSetup.md).

### Git Workflow

- [CONTRIBUTING.md](CONTRIBUTING.md) directs contributors to fork the project
  and submit a GitHub pull request; RDK Contributor License Agreement (CLA)
  is required.
- Recent commit subjects commonly begin with a ticket identifier (for example,
  `VPAAMP-1521:` or `RDKEMW-27691:`) followed by a concise imperative
  description. This is observed practice, not an enforced format.
- Branch naming, review requirements, and a mandatory commit-message
  convention are [Not clearly defined in repository].

## Domain Context

- HLS and DASH content can carry DRM initialization data (including PSSH/key
  IDs). A session slot may be reused for a matching key or selected for a new
  key; primary slots are protected from ordinary eviction.
- License acquisition is asynchronous across network and middleware
  boundaries but includes synchronous wait points such as
  `waitForState()`, OpenCDM calls, and callback execution. A successful
  challenge or transport response is distinct from a usable/ready decryption
  key.
- External-license DRM flows differ from player-managed challenge/response
  flows. Security Manager integrations may also provide license/session
  services and pooled session state.
- Multi-key sessions require checking that requested key IDs appear among the
  usable keys. Failed slot/key state influences later lookup and retries.
- During Stop, retune, slot eviction, or rapid channel changes, pipeline
  decryptors, license workers, and DRM teardown can overlap. Treat session
  pointer safety, cancellation, and lock duration as correctness concerns,
  not only performance optimizations.

## Important Constraints

- Do not hold `mDrmSessionLock` across waits, session creation, license
  acquisition, network calls, or IPC. Shortening its scope requires explicit
  slot reservation and publication rules; simply unlocking around the current
  call is unsafe.
- Do not hold a raw `DrmSession*` over an unlocked boundary unless its
  lifetime is pinned with `AcquireForUse()` and paired with
  `ReleaseAfterUse()`. Teardown must reject new users and drain active users
  before deletion.
- Keep the manager active/inactive state, slot generation, key cache, and
  session pointer consistent when concurrent creation, replacement, or Stop
  occurs. Audit the manager-wide mutable callback/request fields before
  allowing parallel slot operations.
- Preserve key-ready/error behavior, license failure reporting, cancellation,
  HDCP/output-protection failures, multi-key validation, and Security Manager
  cleanup when changing lock boundaries.
- Root CMake currently requires GStreamer >= 1.18.0 and several native
  libraries; platform build configuration and middleware feature flags affect
  which DRM adapters are compiled.
- Project license is Apache-2.0; contributions require the RDK CLA.

## External Dependencies

- GStreamer and its app/base libraries provide the media pipeline and plugin
  interfaces.
- OpenCDM/OCDM and Thunder-related interfaces provide DRM session/key
  operations when enabled by the target build.
- License servers are contacted using libcurl. Access-token retrieval may use
  the local auth-service endpoint
  `http://localhost:50050/authService/getSessionToken` or an application
  supplied token.
- RDK Content Security Manager/Security Manager integrations may provide
  DRM license and session services; Firebolt-related integrations are also
  present.
- libdash, libxml2, libcjson, OpenSSL, uuid, and GLib provide media parsing,
  JSON, cryptography, platform/system, and middleware support.
- Exact deployed service versions, endpoint configuration, and target-device
  provisioning are [Not clearly defined in repository].

## Additional Notes

- The source of truth for build dependencies is the current CMake
  configuration; setup prose can describe older platform versions.
- Key DRM files:
  - [`middleware/drm/DrmSessionManager.cpp`](middleware/drm/DrmSessionManager.cpp)
  - [`middleware/drm/DrmSessionManager.h`](middleware/drm/DrmSessionManager.h)
  - [`middleware/drm/DrmSession.cpp`](middleware/drm/DrmSession.cpp)
  - [`middleware/drm/ocdm/opencdmsessionadapter.cpp`](middleware/drm/ocdm/opencdmsessionadapter.cpp)
  - [`drm/AampDRMLicManager.cpp`](drm/AampDRMLicManager.cpp)
  - [`drm/DrmInterface.cpp`](drm/DrmInterface.cpp)
- The `mDrmSessionLock` issue is documented here as an identified contention
  and design target; this document does not itself implement the refactor.
