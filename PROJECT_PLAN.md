# Struct Layout Optimizer — Project Plan

## Overview
A VSCode extension + CLI tool that analyzes C/C++ struct/class member layout,
detects suboptimal padding, and suggests reordering for minimal memory waste.

## Architecture

```
┌──────────────────────────────────────────────────────┐
│                    Core Library (C++20)               │
│                                                      │
│  TypeInfo       → size/alignment data for C++ types  │
│  LayoutEngine   → simulates compiler struct layout   │
│  Optimizer      → finds optimal member ordering      │
│  Reporter       → generates human-readable output    │
└──────────────┬──────────────────────┬────────────────┘
               │                      │
       ┌───────▼───────┐    ┌────────▼─────────┐
       │  Variant A    │    │   Variant B       │
       │  Lightweight  │    │   libclang-based  │
       │  (regex/TS)   │    │   (full AST)      │
       │  Real-time    │    │   On-save/manual  │
       │  Basic types  │    │   Templates,      │
       │               │    │   typedefs, etc.  │
       └───────┬───────┘    └────────┬─────────┘
               │                      │
       ┌───────▼──────────────────────▼────────┐
       │         VSCode Extension (TS)         │
       │  DiagnosticProvider                   │
       │  CodeActionProvider (Quick Fix)       │
       │  HoverProvider (visual layout)        │
       │  Settings (variant A/B toggle)        │
       └───────────────────────────────────────┘
```

## Phases

### Phase 1: Core Layout Calculator (C++20) ← CURRENT
- TypeInfo: mapping of C++ primitive types to {size, alignment}
- FieldInfo: represents a single struct member
- StructLayout: computes actual layout (offsets, padding, total size)
- LayoutOptimizer: finds optimal ordering
- Unit tests

### Phase 2: CLI Tool
- Parse simple struct definitions from stdin or file
- Output current vs optimal layout
- JSON output mode (for VSCode integration)

### Phase 3: VSCode Extension — Variant A
- TypeScript lightweight parser (Tree-sitter or regex)
- Calls core calculator (compiled to WASM or spawns CLI)
- DiagnosticProvider + CodeActionProvider
- Real-time analysis on document change

### Phase 4: VSCode Extension — Variant B
- libclang-based deep analysis
- Template instantiation support
- Triggered on save or manual command
- User setting to switch A/B

### Phase 5: Polish & Publish
- Hover visualization
- Configuration (target platform, threshold)
- VS Code Marketplace publishing
- CI/CD integration mode
