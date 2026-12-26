import assert from 'node:assert/strict';
import * as fs from 'node:fs';
import * as path from 'node:path';
import { test } from 'node:test';

import { explainPadding, gridRows, segments } from '../src/layout-view';
import type { Layout } from '../src/types';
import { EXTENSION_ROOT, HAS_WASM, analyze, analyzeOne } from './helpers';

const opts = { skip: HAS_WASM ? false : 'extension/wasm is not built' };

function assertCovers(layout: Layout, what: string): void
{
    let pos = 0;
    let padding = 0;
    const segs = segments(layout);
    for (const s of segs)
    {
        assert.equal(s.offset, pos, what);
        assert.ok(s.size > 0, what);
        pos += s.size;
        if (s.kind === 'padding') padding += s.size;
    }
    assert.equal(pos, layout.total_size, what);
    // Gaps between bitfields are counted by the analyzer but not located.
    if (segs.some((s) => s.kind === 'hidden')) assert.ok(padding <= layout.total_padding, what);
    else assert.equal(padding, layout.total_padding, `${what}: padding`);

    pos = 0;
    for (const r of gridRows(segs))
    {
        assert.equal(r.offset, pos, `${what}: rows`);
        pos += r.kind === 'cells' ? r.cells.reduce((n, c) => n + c.span, 0) : r.bytes;
    }
    assert.equal(pos, layout.total_size, `${what}: rows`);
}

test('the drawing accounts for every byte of every struct in the corpus', opts, async () =>
{
    const src = fs.readFileSync(
        path.join(EXTENSION_ROOT, '..', 'test', 'fixtures', 'abi', 'structs.hpp'), 'utf8');
    let checked = 0;
    for (const s of (await analyze(src)).structs)
    {
        if (s.kind === 'union' || s.is_partial) continue;
        assertCovers(s.original, s.name);
        if (s.optimized) assertCovers(s.optimized, `${s.name} (reordered)`);
        checked++;
    }
    assert.ok(checked > 40);
});

test('bitfield storage is drawn as used, not as padding', opts, async () =>
{
    const s = await analyzeOne('struct B {\n char a;\n int f : 3;\n double d;\n};', 'B');
    assert.deepEqual(segments(s.original).map((x) => [x.kind, x.size]),
        [['field', 1], ['hidden', 1], ['padding', 6], ['field', 8]]);
});

test('long members are folded, huge ones stay cheap', opts, async () =>
{
    const s = await analyzeOne('struct H {\n char a;\n char buf[1073741824];\n int z;\n};', 'H');
    assertCovers(s.original, 'H');
    assert.ok(gridRows(segments(s.original)).length < 10);
});

test('padding is explained by the member that needs it', opts, async () =>
{
    const { original } = await analyzeOne('struct P {\n char a;\n double b;\n char c;\n};', 'P');
    const why = segments(original).filter((x) => x.kind === 'padding')
        .map((x) => explainPadding(original, x));
    assert.match(why[0], /^7 bytes skipped: b must start at a multiple of 8.* from 1 to 8/);
    assert.match(why[1], /^7 bytes added at the end/);
});
