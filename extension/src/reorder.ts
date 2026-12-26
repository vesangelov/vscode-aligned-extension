import type { StructAnalysis } from './types';

// Pure text logic behind the "Reorder fields" Quick Fix. Kept free of any
// `vscode` import so it can be unit-tested with plain Node.

export interface ReorderPlan
{
    /** 0-based, inclusive line range to replace. */
    startLine: number;
    endLine: number;
    lines: string[];
}

export type ReorderOutcome =
    | { ok: true; plan: ReorderPlan }
    | { ok: false; reason: string };

const ACCESS_LABEL = /^\s*(public|private|protected|signals|Q_SIGNALS)\b[^:;]*:(?!:)/;

/**
 * Returns `lines` with comments and the contents of string/char literals
 * blanked out, so the remaining text is code only.
 */
export function codeOnly(lines: readonly string[]): string[]
{
    const out: string[] = [];
    let inBlock = false;
    for (const line of lines)
    {
        let code = '';
        for (let i = 0; i < line.length; ++i)
        {
            if (inBlock)
            {
                if (line.startsWith('*/', i)) { inBlock = false; ++i; }
                continue;
            }
            if (line.startsWith('//', i)) break;
            if (line.startsWith('/*', i)) { inBlock = true; ++i; continue; }
            const c = line[i];
            // An apostrophe between digits is a separator: 1'000.
            const separator = c === '\'' && i > 0 && /[0-9a-fA-F]/.test(line[i - 1]);
            if (c === '"' || (c === '\'' && !separator))
            {
                code += c;
                for (++i; i < line.length && line[i] !== c; ++i)
                    if (line[i] === '\\') ++i;
                code += c;
                continue;
            }
            code += c;
        }
        out.push(code);
    }
    return out;
}

/** Number of `;`-terminated statements outside braces; -1 if text is left over. */
function statementCount(code: readonly string[]): number
{
    let depth = 0;
    let count = 0;
    let pending = false;
    for (const c of code.join('\n'))
    {
        if (c === '{') ++depth;
        else if (c === '}') --depth;
        if (c === ';' && depth === 0) { ++count; pending = false; }
        else if (/\S/.test(c)) pending = true;
    }
    return pending ? -1 : count;
}

export function isSynthetic(kind: string): boolean
{
    return kind === 'vtable' || kind === 'base';
}

/**
 * Works out the edit that puts the members of `s` in `suggested_order`.
 *
 * Each member moves together with its trailing comment and the comment lines
 * above it. Refuses (with a user-readable reason) whenever moving whole lines
 * would not be equivalent to moving members.
 */
export function planReorder(docLines: readonly string[], s: StructAnalysis): ReorderOutcome
{
    const no = (reason: string): ReorderOutcome => ({ ok: false, reason });

    if (!s.optimized || !s.suggested_order) return no('there is no better order');

    const fields = s.original.fields.filter((f) => !isSynthetic(f.kind));
    const synthetic = new Set(
        s.original.fields.filter((f) => isSynthetic(f.kind)).map((f) => f.name));
    const order = s.suggested_order.filter((n) => !synthetic.has(n));
    if (fields.length < 2 || order.length !== fields.length)
        return no('the member list is incomplete');

    const structLine = s.source_location.line - 1;
    const structEnd = (s.source_end_line ?? docLines.length) - 1;
    if (structLine < 0 || structEnd >= docLines.length) return no('the file has changed');

    const code = codeOnly(docLines.slice(0, structEnd + 1));

    let openLine = structLine;
    while (openLine <= structEnd && !code[openLine].includes('{')) ++openLine;

    const blocks = new Map<string, string[]>();
    let previousEnd = -1;
    let startLine = -1;
    for (const f of fields)
    {
        if (!f.source_line) return no('a member has no source position');
        const first = f.source_line - 1;
        const last = (f.source_end_line ?? f.source_line) - 1;

        if (first <= openLine || last >= structEnd)
            return no('members share a line with the struct\'s braces');
        if (first <= previousEnd) return no('several members are declared on one line');
        if (ACCESS_LABEL.test(code[first])) return no('an access specifier precedes a member');
        if (statementCount(code.slice(first, last + 1)) !== 1)
            return no('a member\'s line contains other code');

        let from: number;
        if (previousEnd < 0)
        {
            // Only comments directly above the first member belong to it.
            from = first;
            while (from - 1 > openLine && code[from - 1].trim() === ''
                   && docLines[from - 1].trim() !== '')
                --from;
            startLine = from;
        }
        else
        {
            from = previousEnd + 1;
            for (let i = from; i < first; ++i)
                if (code[i].trim() !== '')
                    return no('methods, access specifiers or directives sit between the members');
            while (from < first && docLines[from].trim() === '') ++from;
        }
        if (blocks.has(f.name)) return no('two members have the same name');
        blocks.set(f.name, docLines.slice(from, last + 1));
        previousEnd = last;
    }

    const lines: string[] = [];
    for (const name of order)
    {
        const block = blocks.get(name);
        if (!block) return no('the member list is incomplete');
        lines.push(...block);
    }
    return { ok: true, plan: { startLine, endLine: previousEnd, lines } };
}

/**
 * True when the file seems to initialise `name` positionally
 * (`Order o{'A', 1.0}` / `Order o = {…}`): reordering members would silently
 * change what each value means.
 */
export function hasPositionalInit(docLines: readonly string[], name: string): boolean
{
    const text = codeOnly(docLines).join('\n');
    const escaped = name.replace(/[$]/g, '\\$&');
    const re = new RegExp(
        `(?<!\\b(?:struct|class|union|public|private|protected)\\s+|:\\s*)\\b${escaped}\\b`
        + `\\s*(?:[A-Za-z_]\\w*\\s*(?:\\[[^\\]]*\\]\\s*)?)?=?\\s*\\{\\s*[^\\s.}]`);
    const cStyle = new RegExp(
        `\\bstruct\\s+${escaped}\\s+[A-Za-z_]\\w*\\s*(?:\\[[^\\]]*\\]\\s*)?=\\s*\\{\\s*[^\\s.}]`);
    return re.test(text) || cStyle.test(text);
}

const IGNORE = /\/[/*]\s*struct-align:\s*ignore\b/;

/** `// struct-align: ignore` on the struct's line or the line above it. */
export function isIgnored(docLines: readonly string[], s: StructAnalysis): boolean
{
    const line = s.source_location.line - 1;
    return IGNORE.test(docLines[line] ?? '')
        || (line > 0 && /^\s*\/[/*]/.test(docLines[line - 1]) && IGNORE.test(docLines[line - 1]));
}

/** Names of members that straddle a cache-line boundary they could avoid. */
export function straddlingFields(s: StructAnalysis, cacheLine: number): string[]
{
    return s.original.fields
        .filter((f) => f.size > 0 && f.size <= cacheLine
            && Math.floor(f.offset / cacheLine)
               !== Math.floor((f.offset + f.size - 1) / cacheLine))
        .map((f) => f.name);
}

export function canReorder(s: StructAnalysis): boolean
{
    return !!s.optimized && !!s.suggested_order && (s.bytes_saved ?? 0) > 0;
}
