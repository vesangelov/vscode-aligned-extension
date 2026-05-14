#!/usr/bin/env node
//
// Reads docs/schema/struct-align.schema.json from the project root and writes
// it as a TypeScript module at extension/src/schema-data.ts. The generated
// file is committed (gitignored regeneration would break fresh clones); a CI
// check ensures it stays in sync with the source schema (same pattern as the
// committed .clang-tidy default).
//
// Trigger: `npm run embed-schema` (auto-run as part of `npm run build`).

'use strict';

const fs   = require('fs');
const path = require('path');

const HERE      = __dirname;
const ROOT      = path.resolve(HERE, '..', '..');
const SRC_PATH  = path.join(ROOT, 'docs', 'schema', 'struct-align.schema.json');
const OUT_PATH  = path.join(HERE, '..', 'src', 'schema-data.ts');

if (!fs.existsSync(SRC_PATH))
{
    console.error('embed-schema: source schema not found at', SRC_PATH);
    process.exit(1);
}

const raw    = fs.readFileSync(SRC_PATH, 'utf-8');

// Parse + re-stringify (compact-with-newlines) to normalise formatting.
// Any parse error here aborts — better to fail loud than embed corrupt JSON.
let parsed;
try
{
    parsed = JSON.parse(raw);
}
catch (e)
{
    console.error('embed-schema: source JSON is malformed:', e.message);
    process.exit(1);
}

const pretty = JSON.stringify(parsed, null, 4);

const header =
    '// AUTO-GENERATED — do not edit by hand.\n'
  + '// Source: docs/schema/struct-align.schema.json\n'
  + '// Regenerate: cd extension && npm run embed-schema\n'
  + '//\n'
  + '// This file is committed; CI verifies it stays in sync with the source.\n'
  + '\n'
  + 'export const SCHEMA_JSON: Record<string, unknown> = ';

const footer = ';\n';

fs.mkdirSync(path.dirname(OUT_PATH), { recursive: true });
fs.writeFileSync(OUT_PATH, header + pretty + footer, 'utf-8');

console.log('embed-schema: wrote', path.relative(ROOT, OUT_PATH));
