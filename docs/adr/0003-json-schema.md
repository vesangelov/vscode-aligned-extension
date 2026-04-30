# ADR-0003: JSON output schema and versioning policy

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

The CLI's JSON output is the **public API** between the C++ core and any consumer (the VSCode extension, CI integrations, third-party tools). [TASK_4.md](../../TASK_4.md) sketches an example but lacks: a versioning field, an error-reporting structure, source-location info, and a formal schema document.

Without a versioned, validated schema, every refactor risks silently breaking downstream consumers.

## Decision

Define a formal **JSON Schema (Draft 2020-12)** stored in [docs/schema/struct-align.schema.json](../schema/struct-align.schema.json), versioned with **semantic versioning**, validated in CI.

### Top-level shape

```jsonc
{
  "schema_version": "1.0.0",
  "generator": {
    "name": "struct-align-optimizer",
    "version": "1.0.0",
    "variant": "lightweight"        // "lightweight" (Variant A) | "libclang" (Variant B)
  },
  "platform": "x86_64-linux",       // x86_64-linux | x86_64-windows | x86_32
  "input": {
    "file": "path/to/input.hpp",
    "analyzed_at": "2026-04-30T12:34:56Z"   // ISO 8601 UTC
  },
  "structs": [ /* StructAnalysis[] */ ],
  "warnings": [ /* Diagnostic[] */ ],
  "errors":   [ /* Diagnostic[] */ ]
}
```

### `StructAnalysis`

```jsonc
{
  "name": "Order",
  "qualified_name": "trading::Order",   // null if not in a namespace
  "kind": "struct",                     // "struct" | "class" | "union"
  "source_location": {
    "file": "path/to/input.hpp",
    "line": 42,
    "column": 1
  },
  "original":  { /* Layout */ },
  "optimized": { /* Layout */ },
  "bytes_saved": 16,
  "is_already_optimal": false,
  "suggested_order": ["price", "order_id", "timestamp", "quantity", "venue_id", "order_type", "status"]
}
```

### `Layout`

```jsonc
{
  "total_size": 48,
  "total_alignment": 8,
  "total_padding": 16,
  "useful_data_size": 32,
  "padding_percentage": 33.33,         // rounded to 2 decimals
  "trailing_padding": 6,
  "fields": [ /* FieldLayout[] */ ]
}
```

### `FieldLayout`

```jsonc
{
  "name": "order_type",
  "type": "char",
  "kind": "primitive",                 // "primitive" | "pointer" | "array" | "bitfield" | "custom"
  "size": 1,
  "alignment": 1,
  "offset": 0,
  "padding_before": 0,
  "original_index": 0,                 // position in the source file (used for Quick Fix)
  "source_line": 43                    // null if Variant A could not determine
}
```

### `Diagnostic` (info, warnings, errors)

```jsonc
{
  "code": "UNKNOWN_TYPE",              // stable, machine-readable
  "severity": "warning",               // "info" | "warning" | "error"
  "message": "Type 'MyEnum' could not be resolved; struct 'Order' was skipped.",
  "location": {
    "file": "path/to/input.hpp",
    "line": 50,
    "column": 5
  },
  "struct_name": "Order",              // optional context
  "field_name": "amount"               // optional context (for field-level diagnostics)
}
```

`info`-severity entries belong in `warnings[]` (never in `errors[]`). The extension renders them with a distinct icon (e.g., 💡 vs ⚠️ vs ❌). `info` exists so the user can see *which resolution path was used* without confusing it with "something is wrong."

### Diagnostic codes — full set

#### 🔴 Errors (fatal — analysis incomplete or impossible)
| Code | Meaning |
|---|---|
| `PARSE_ERROR` | Source file could not be parsed at all |
| `IO_ERROR` | File read/write failure |
| `INTERNAL_ERROR` | Unexpected internal failure (assertion, OOM, etc.) |
| `LIBCLANG_NOT_FOUND` | Variant B: libclang could not be located on this system |
| `TIMEOUT` | Variant B: parsing exceeded the configured timeout |

#### 🟡 Warnings (data quality — results may be incomplete or approximate)
| Code | Meaning |
|---|---|
| `UNKNOWN_TYPE` | Custom type could not be resolved; field/struct excluded from optimization |
| `UNSUPPORTED_FEATURE` | A C++ feature is detected but not yet modeled (catch-all) |
| `BITFIELD_DETECTED` | Bitfield encountered; layout calculation may differ from compiler |
| `INHERITANCE_IGNORED` | Base class size and vtable pointer not modeled |
| `VIRTUAL_METHOD_DETECTED` | Polymorphic struct (has at least one `virtual` method); vtable pointer not modeled in v1.0 — see ADR-0012 |
| `STRUCT_PACKING_ENFORCED` | Reserved for v1.x — emitted when a packed struct is reported with correct size but optimization is suppressed (reorder would change ABI) |
| `PRAGMA_PACK_DETECTED` | `#pragma pack` directive detected; results may differ from compiler |
| `PACKED_ATTRIBUTE_DETECTED` | `__attribute__((packed))` or `[[gnu::packed]]` detected |
| `TEMPLATE_INSTANCE_REQUIRED` | Uninstantiated template — cannot compute concrete layout |
| `STDLIB_HEURISTIC` | Stdlib type resolved via built-in heuristic; depends on stdlib impl |
| `EMPTY_STRUCT` | Struct has no fields |
| `ANONYMOUS_STRUCT` | Anonymous nested struct/union — partial support |
| `MULTIPLE_DECL_ON_LINE` | Variant A: `int a, b, c;`-style declaration — handling may be imperfect |
| `COMPILE_DB_MISSING` | Variant B: no `compile_commands.json` found; using default flags |
| `ANNOTATION_PARSE_ERROR` | Malformed `// @struct-align:` annotation; ignored |

#### 🔵 Info (transparency — data is fine; reports the resolution path)
| Code | Meaning |
|---|---|
| `ANNOTATION_OVERRIDE_USED` | Field's size/alignment came from an inline `@struct-align:` annotation |
| `REGISTRY_OVERRIDE_USED` | Field's type was resolved via `struct-align.config.json` |
| `IN_FILE_CASCADE_USED` | Custom type was resolved by recursively analyzing its definition in the same file |
| `STATIC_FIELD_SKIPPED` | A `static` member was skipped (intended behavior) |
| `METHOD_SKIPPED` | A method was skipped (intended behavior) |

#### Rules for the code set

1. **Stable, machine-readable, additive.** New codes can be added without a major schema bump. Codes are never renamed; if retired, mark as deprecated and keep emitting until the next major version, then stop.
2. **One concept per code.** Don't merge `BITFIELD_DETECTED` with `UNSUPPORTED_FEATURE` — the consumer (extension UI) wants to render different hints.
3. **`message` is human-readable** and may include localized context. The `code` is the contract; the `message` is for display only.
4. **`info` codes are emitted at most once per struct** to avoid noise. If a struct uses three annotations, emit `ANNOTATION_OVERRIDE_USED` once with the field count in the message.

## Versioning policy

Follow **SemVer** for `schema_version`:

| Change | Bump |
|---|---|
| Adding an optional field | minor (`1.0.0` → `1.1.0`) |
| Adding a new diagnostic code | minor |
| Renaming/removing a field | **major** (`1.x.y` → `2.0.0`) |
| Changing a field's type | **major** |
| Changing the meaning of an existing value | **major** |

The VSCode extension declares the **range** of schema versions it supports (e.g., `^1.0.0`). Mismatch on the major version → extension shows an "incompatible CLI version" error.

## CLI behavior

- Default output: human-readable text (per [TASK_4.md:122](../../TASK_4.md#L122)).
- `--json` flag: emit JSON conforming to the schema above on stdout.
- Exit codes:
  - `0` — analysis completed (may include warnings/errors in JSON)
  - `1` — fatal error (file not found, IO error, internal panic) — JSON still emitted with `errors[]` populated when possible
- Errors that prevent any JSON output (e.g., out of memory) write a one-line message to stderr.

## CI validation

- The schema file `docs/schema/struct-align.schema.json` is the source of truth.
- A CI step runs the CLI against fixture inputs and validates output with `ajv-cli`. Failure breaks the build.
- The VSCode extension uses the same schema for runtime validation in dev builds (skipped in production for performance).

### How the VSCode extension obtains the schema

The schema is **embedded as a string constant** in the extension's bundle at build time. The extension's `npm run build` reads `docs/schema/struct-align.schema.json` from the repo root and inlines it into the compiled JS bundle (e.g., as `import schema from '../../docs/schema/struct-align.schema.json'` resolved at bundle time).

The WASM module itself does **not** validate — validation happens in the TypeScript layer that consumes the WASM result. This avoids:
- File-system access from the WASM sandbox (impossible in browser-based VSCode).
- Network fetch on every analysis (latency, offline failure mode).
- Schema drift between the embedded version and the CLI version — the build-time read enforces consistency between the schema and the extension version that ships together.

## Consequences & implementation rules for the Developer

1. Hand-roll the JSON serializer (no external lib for the core — keeps it header-only and WASM-lean).
2. Always emit `schema_version` first — consumers can fail-fast on mismatch.
3. Every numeric field is an integer except `padding_percentage` (float).
4. Floats: round to 2 decimal places before emission. Use locale-independent formatting (always `.` decimal separator, never `,`).
5. Strings must be properly escaped (`\"`, `\\`, control chars).
6. `null` is permitted only where the schema explicitly allows it; otherwise omit the field.
7. Maintain a curated set of fixture files under `test/fixtures/` for schema validation tests.
8. When adding a field: update schema → bump minor → add fixture covering it → update VSCode extension types.

## References
- JSON Schema spec: https://json-schema.org/draft/2020-12/release-notes
- ajv-cli: https://github.com/ajv-validator/ajv-cli
- [TASK_4.md](../../TASK_4.md) — original example
