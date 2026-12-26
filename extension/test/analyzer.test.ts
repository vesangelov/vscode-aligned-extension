import assert from 'node:assert/strict';
import * as fs from 'node:fs';
import * as path from 'node:path';
import { test } from 'node:test';

import { validate } from '../src/schema-validator';
import { EXTENSION_ROOT, HAS_WASM, analyze, analyzeOne } from './helpers';

const opts = { skip: HAS_WASM ? false : 'extension/wasm is not built' };

test('WASM output conforms to the published schema', opts, async () =>
{
    const root = path.join(EXTENSION_ROOT, '..', 'test', 'fixtures');
    const files = [path.join(root, 'abi', 'structs.hpp'),
        ...fs.readdirSync(path.join(root, 'parser'))
            .map((d) => path.join(root, 'parser', d, 'input.hpp'))];
    for (const f of files)
        assert.deepEqual(validate(await analyze(fs.readFileSync(f, 'utf8'), f)).errors, [], f);
});

test('README example', opts, async () =>
{
    const s = await analyzeOne(
        'struct Order {\n char order_type;\n double price;\n uint32_t quantity;\n uint64_t order_id;\n};',
        'Order');
    assert.equal(s.original.total_size, 32);
    assert.equal(s.optimized?.total_size, 24);
});

test('unknown member types make the result partial, never a wrong suggestion', opts, async () =>
{
    const src = 'struct A {\n char c;\n Mystery m;\n double d;\n char e;\n};\n'
        + 'struct B {\n char c;\n A a;\n double d;\n char e;\n};';
    for (const name of ['A', 'B'])
    {
        const s = await analyzeOne(src, name);
        assert.equal(s.is_partial, true);
        assert.equal(s.bytes_saved, null);
    }
});

// Every prefix of a file is something the analyzer sees while the user types.
test('survives half-typed code', opts, async () =>
{
    const src = fs.readFileSync(
        path.join(EXTENSION_ROOT, '..', 'test', 'fixtures', 'abi', 'structs.hpp'), 'utf8');
    for (let n = 0; n < src.length; n += 23) await analyze(src.slice(0, n));
    for (let n = 0; n < src.length; n += 23) await analyze(src.slice(n));
});
