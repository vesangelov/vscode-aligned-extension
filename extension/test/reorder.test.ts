import assert from 'node:assert/strict';
import * as fs from 'node:fs';
import * as path from 'node:path';
import { test } from 'node:test';

import {
    canReorder, codeOnly, hasPositionalInit, isIgnored, planReorder
} from '../src/reorder';
import { EXTENSION_ROOT, HAS_WASM, analyze, analyzeOne } from './helpers';

const opts = { skip: HAS_WASM ? false : 'extension/wasm is not built' };

async function reorder(source: string, name: string): Promise<string>
{
    const lines = source.split('\n');
    const outcome = planReorder(lines, await analyzeOne(source, name));
    if (!outcome.ok) throw new Error(outcome.reason);
    const { startLine, endLine, lines: replacement } = outcome.plan;
    lines.splice(startLine, endLine - startLine + 1, ...replacement);
    return lines.join('\n');
}

async function refusal(source: string, name: string): Promise<string>
{
    const outcome = planReorder(source.split('\n'), await analyzeOne(source, name));
    return outcome.ok ? 'not refused' : outcome.reason;
}

test('edits the struct itself, not the top of the file', opts, async () =>
{
    const source = [
        '#include <cstdint>', 'int a;', 'int b;', 'int c;', '',
        'struct Order {', '    char type;', '    double price;', '    char side;', '};',
    ].join('\n');
    assert.equal(await reorder(source, 'Order'), [
        '#include <cstdint>', 'int a;', 'int b;', 'int c;', '',
        'struct Order {', '    double price;', '    char type;', '    char side;', '};',
    ].join('\n'));
});

test('comments, attributes and initializers travel with their member', opts, async () =>
{
    const source = [
        'struct S {',
        '    // the flag',
        '    char flag = \';\'; // trailing; comment, with punctuation',
        '',
        '    /* price',
        '       in cents */',
        '    double price{1.5};',
        '    char last[3]; ///< tail',
        '};',
    ].join('\n');
    assert.equal(await reorder(source, 'S'), [
        'struct S {',
        '    /* price',
        '       in cents */',
        '    double price{1.5};',
        '    char last[3]; ///< tail',
        '    // the flag',
        '    char flag = \';\'; // trailing; comment, with punctuation',
        '};',
    ].join('\n'));
});

test('multi-line members move as a block', opts, async () =>
{
    const source = [
        'struct Outer {', '    char tag;', '    struct Inner {', '        double x;',
        '    } inner;', '    char end;', '};',
    ].join('\n');
    assert.equal(await reorder(source, 'Outer'), [
        'struct Outer {', '    struct Inner {', '        double x;', '    } inner;',
        '    char tag;', '    char end;', '};',
    ].join('\n'));
});

test('a base class or vtable does not block the fix', opts, async () =>
{
    const source = [
        'struct B { virtual ~B(); int id; };', 'struct D : B {', '    double d;',
        '    int i;', '};',
    ].join('\n');
    assert.match(await reorder(source, 'D'), /int i;\n {4}double d;/);
});

test('refuses edits that could change meaning', opts, async () =>
{
    const wrap = (...body: string[]) => ['struct S {', ...body, '};'].join('\n');
    assert.match(await refusal(wrap('  char a, b;', '  double d;', '  char c;'), 'S'), /one line/);
    assert.match(await refusal('struct S { char a; double d; char c; };', 'S'), /braces/);
    assert.match(
        await refusal(wrap('  char a;', 'private:', '  double d;', '  char c;'), 'S'), /between/);
    assert.match(
        await refusal(wrap('  char a;', '  void f();', '  double d;', '  char c;'), 'S'), /between/);
    assert.match(
        await refusal(wrap('  char a;', '  double d; void f();', '  char c;'), 'S'), /other code/);
});

test('codeOnly blanks comments and literals but keeps digit separators', () =>
{
    assert.deepEqual(
        codeOnly(['int a = 1\'000; // x', 'char c = \'"\'; /* {', '} */ int b;']),
        ['int a = 1\'000; ', 'char c = \'\'; ', ' int b;']);
});

test('hasPositionalInit', () =>
{
    const yes = ['Order o{1, 2};', 'Order o = {1, 2};', 'f(Order{1});', 'struct Order o = {1};',
        'Order all[2] = {{1}, {2}};'];
    const no = ['struct Order {', 'Order o{};', 'Order o = {.a = 1};', 'struct X : Order { int y; };',
        'struct X : public Order { int y; };', 'Order make() { return x; }', 'MyOrder o{1};'];
    for (const l of yes) assert.equal(hasPositionalInit([l], 'Order'), true, l);
    for (const l of no) assert.equal(hasPositionalInit([l], 'Order'), false, l);
});

test('struct-align: ignore', opts, async () =>
{
    for (const source of [
        '// struct-align: ignore\nstruct S { char a; double b; };',
        'struct S { // struct-align: ignore (wire format)\n char a; double b; };'])
        assert.equal(isIgnored(source.split('\n'), await analyzeOne(source, 'S')), true);
    const other = 'struct A { int x; }; // struct-align: ignore\nstruct S { char a; double b; };';
    assert.equal(isIgnored(other.split('\n'), await analyzeOne(other, 'S')), false);
});

// For every struct in the ABI corpus: apply the fix, analyze the new text and
// check the promised size is what comes out.
test('applying a suggestion yields the promised size', opts, async () =>
{
    const corpus = path.join(EXTENSION_ROOT, '..', 'test', 'fixtures', 'abi', 'structs.hpp');
    // One member per line, so that the corpus one-liners become fixable.
    const source = fs.readFileSync(corpus, 'utf8').split('\n').map((l) =>
        /^(struct|class) [^(]*\{ [^{}()]*\};$/.test(l)
            ? l.replace('{ ', '{\n').replace(/; /g, ';\n') : l).join('\n');
    let applied = 0;
    for (const s of (await analyze(source)).structs.filter(canReorder))
    {
        const lines = source.split('\n');
        const outcome = planReorder(lines, s);
        if (!outcome.ok) continue;
        const { startLine, endLine, lines: replacement } = outcome.plan;
        lines.splice(startLine, endLine - startLine + 1, ...replacement);
        const after = await analyzeOne(lines.join('\n'), s.name);
        assert.equal(after.original.total_size, s.optimized!.total_size, s.name);
        assert.equal(after.is_already_optimal, true, s.name);
        ++applied;
    }
    assert.ok(applied >= 10, `only ${applied} structs were fixable`);
});
