# Architecture Decision Records

This directory captures the architectural decisions made for the Struct Layout Optimizer project.

Each ADR follows the format: **Context → Options → Decision → Consequences**.

## Index

| # | Title | Status | Date |
|---|---|---|---|
| [0001](0001-wasm-integration.md) | WASM as the integration mechanism between C++ core and VSCode extension | Accepted | 2026-04-30 |
| [0002](0002-file-structure.md) | Source tree layout and module boundaries | Accepted | 2026-04-30 |
| [0003](0003-json-schema.md) | JSON output schema and versioning policy | Accepted | 2026-04-30 |
| [0004](0004-libclang-variant-b.md) | libclang-based deep analysis (Variant B) | Accepted | 2026-04-30 |
| [0005](0005-custom-types-strategy.md) | Strategy for handling user-defined / non-primitive types | Accepted | 2026-04-30 |
| [0006](0006-logging.md) | Logging strategy (callback-based Logger) | Accepted | 2026-04-30 |
| [0007](0007-error-handling.md) | Error handling philosophy ("errors are data") | Accepted | 2026-04-30 |
| [0008](0008-configuration.md) | Configuration management (5-level cascade) | Accepted | 2026-04-30 |
| [0009](0009-i18n.md) | Internationalization (English-only for v1) | Accepted | 2026-04-30 |
| [0010](0010-parser-spec.md) | Lightweight parser specification (Variant A) | Accepted | 2026-04-30 |
| [0011](0011-phase-0-setup.md) | Phase 0 setup — code style, linting, CI, build infrastructure | Accepted | 2026-04-30 |
| [0012](0012-feature-roadmap.md) | Feature roadmap (v1.0 / v1.x / v2.0 / Variant-B-only) | Accepted | 2026-04-30 |
| [0013](0013-platform-test-coverage.md) | Platform-parameterized test coverage | Accepted | 2026-04-30 |

## How to add a new ADR

1. Copy the latest ADR as a template.
2. Increment the number.
3. Add a row to the Index.
4. Default Status: `Proposed` → `Accepted` after team review → `Superseded by ADR-NNNN` if replaced.
