---
description: C++ coding standards, documentation, error handling and legacy-code policy for AAMP
applyTo:
  - "**/*.cpp"
  - "**/*.h"
  - "**/*.hpp"
  - "**/*.cxx"
  - "**/*.hxx"
---

# C++ Instructions

AAMP is built as C++17 (`CMAKE_CXX_STANDARD 17`) for embedded targets and
real-time video playback, but much existing code is C++11-style. General C++
knowledge is assumed; this file lists only AAMP-specific rules.

## 1. Language Level
- **New production and L1 test code targets C++17.** Do not use C++20-only
  features (`std::span`, concepts, ranges, `std::format`, coroutines).
- Legacy C++11 patterns exist for compatibility with surrounding APIs. Do not
  copy them into new code unless the surrounding API requires it.
- Follow the C++ Core Guidelines where they do not conflict with the rules here.
- Use `auto` where it removes repetition or the type is obvious from the
  initializer. Use an explicit type where ownership, numeric width, conversions
  or the API contract should be visible.
- Use `constexpr` for compile-time constants, `explicit` on single-argument
  constructors, and const correctness throughout.
- Avoid C-style code in C++ (`memcpy`, `memcmp`, `char*` strings) in new code.
- Keep cyclomatic complexity low in new and refactored code.

## 2. Naming and Structure
- `camelCase` variables, `PascalCase` classes and functions, `UPPER_CASE`
  constants.
- Prefix members with `m` (`mBufferSize`) and globals with `g`.
- Class declarations go in `.h` files and implementations in `.cpp` files.
- Prefer forward declarations; pass by reference or pointer to avoid copies.
- Braces are required on every conditional and loop body.
- Use constructor initializer lists; keep data members `private` where possible.
- Avoid `friend` without strong justification.
- Use `size_t` / `container::size_type` for sizes and indices.
- File naming and include guards: see `aamp.instructions.md`.

## 3. Commenting and Documentation
- Use block Doxygen (`/** ... */`) for classes, public functions, constructors,
  macros and file headers. Place the documentation with the declaration in the
  header; do not duplicate it on the `.cpp` definition.
- Use trailing `///<` for struct/class members and enum values. Do not use bare
  `///` for members, and do not mix `/** */` and `///<` for members in one block.
- Use plain `//` for implementation notes that need no extraction.
- Document meaning, not type: units (ms, bytes), valid range, sentinel values,
  ownership, lifecycle, invariants and thread-safety. Do not restate the name.
- Always document public and protected members; document private members only
  when they carry non-obvious invariants.
- Major classes need a brief "Purpose" in the class-level block.
- Keep comments in sync with the code; remove stale ones.

```cpp
/**
 * @brief Brief description of what the function does.
 *
 * @param[in] positionMs Playback position in milliseconds
 * @return true if the position was applied
 */
bool SetPosition(uint64_t positionMs);

struct Session
{
	int mRetries;	///< Retry attempts before failure (>= 0; -1 disables)
};
```

## 4. Memory and Ownership
- Prefer `std::unique_ptr` for single ownership; use `std::shared_ptr` only when
  ownership is genuinely shared.
- Raw pointers and references are for non-owning access only. Never use raw
  owning pointers in new code; avoid `new`/`delete` outside legacy code paths.
- Use RAII for every resource. Prefer the Rule of Zero.
- Use move semantics for ownership transfer; pass large read-only strings as
  `std::string_view` or `const std::string &`.
- Minimise allocations on playback paths: `reserve()` vectors when the size is
  known and prefer stack storage for small fixed-size data.

## 5. Error Handling
- Match the error-handling style of the surrounding module (return codes,
  status enums, `bool`, `std::optional`). Do not mix paradigms in a component.
- Do not introduce exceptions into playback, buffering, ABR or GStreamer-callback
  paths. Never throw across a C ABI boundary (GStreamer callbacks, `extern "C"`).
- **Never use `assert()` in production code.** It is compiled out of release
  builds. Validate, log with `AAMPLOG_*` and return an error instead.

## 6. Printf Format Specifiers
| Type | Specifier |
|------|----------|
| `int` | `%d` |
| `unsigned int` | `%u` |
| `long` / `unsigned long` | `%ld` / `%lu` |
| `long long` / `unsigned long long` | `%lld` / `%llu` |
| `float` / `double` | `%f` / `%lf` |
| `size_t` | `%zu` |
| `uint64_t` | `PRIu64` (from `<cinttypes>`) |

## 7. Interfaces Shared with Other Languages
Structures and signatures accessed from other languages (for example Python
`ctypes`) must use fixed-width `<cstdint>` types (`int32_t`, `uint64_t`, ...)
rather than `int` or `long`, so the layout is the same on every platform.

## 8. Legacy Code
Modernisation must be proportionate to the task.

| Situation | Approach |
|---|---|
| New code | Modern C++17 by default |
| Lines you are editing | Use the modern equivalent locally (RAII, smart pointers, STL containers, C++ casts); keep the diff focused |
| Legacy interoperability (C APIs, `extern "C"`, `char*` buffers) | Match the contract at the boundary and keep the legacy style isolated there |
| Unrelated existing code | Leave it alone |

- Do not make repository-wide rewrites, large stylistic refactors, or API
  changes that broaden the diff beyond the task. Propose larger refactors as
  their own task.
- Do not change observable behaviour without a test strategy. On performance
  critical paths, measure before and after.
- Reduce coupling when touching a class: depend on interfaces and inject
  dependencies through the constructor instead of creating concrete objects,
  calling singletons, or calling static helpers directly. This is also what
  makes the class testable with fakes and mocks.
- Red flags: manual `new`/`delete`, unchecked pointer arithmetic, C-style casts
  (especially with `void*`), resource leaks on error paths, macros for simple
  constants.
- When reviewing, raise legacy patterns only where they appear in the diff.
