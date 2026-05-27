#!/usr/bin/env bash
# Build the WASM module + TypeScript extension end-to-end.
#
# Requires:
#   - Emscripten (`emcmake` and `emmake` on PATH — activate emsdk first)
#   - Node.js 18+ and npm
#   - CMake 3.20+
#
# Usage:
#   ./scripts/build-extension.sh
#
# After this completes successfully, open `extension/` in VSCode and press F5
# to launch the Extension Development Host with the extension loaded.

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

echo "=== [1/4] Configuring WASM build ==="
emcmake cmake -S . -B build-wasm \
    -DBUILD_WASM=ON \
    -DBUILD_CLI=OFF \
    -DBUILD_TESTS=OFF \
    -DCMAKE_BUILD_TYPE=Release

echo "=== [2/4] Compiling WASM module ==="
emmake cmake --build build-wasm -j

echo "=== [3/4] Copying WASM artefacts to extension/wasm/ ==="
mkdir -p extension/wasm
# CMake places the artefacts under the source-tree-mirroring path:
#   build-wasm/src/wasm/struct_align.{js,wasm}
WASM_OUT_DIR="build-wasm/src/wasm"
cp -v "${WASM_OUT_DIR}/struct_align.js"   extension/wasm/
cp -v "${WASM_OUT_DIR}/struct_align.wasm" extension/wasm/
# Sentinel: tells Node.js 18+ to load struct_align.js as an ES module
# (Emscripten EXPORT_ES6=1 produces ESM; without this, CommonJS-mode Node
# refuses to load it via dynamic import() in the extension host).
printf '{ "type": "module" }\n' > extension/wasm/package.json

# Show size budget delta (ADR-0001: ≤ 500 KB gzipped sum)
GZ_BYTES=$(cat "${WASM_OUT_DIR}/struct_align.js" "${WASM_OUT_DIR}/struct_align.wasm" | gzip -c | wc -c)
echo "    Combined gzipped size: ${GZ_BYTES} bytes (budget 512000)"
if [ "$GZ_BYTES" -gt 512000 ]; then
    echo "    !!! WARN: budget exceeded"
fi

echo "=== [4/4] Building TypeScript extension ==="
cd extension
if [ ! -d node_modules ]; then
    npm install --no-fund --no-audit
fi
npm run build

echo ""
echo "✅ Build complete."
echo ""
echo "Next:"
echo "  Option A — Dev host:   open '$ROOT/extension' in VSCode and press F5"
echo "  Option B — Install:    cd '$ROOT/extension' && npx vsce package && \\"
echo "                         code --install-extension struct-align-1.0.0.vsix"
