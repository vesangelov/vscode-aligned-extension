import * as vscode from 'vscode';

import type { DiagnosticProvider } from './diagnostic-provider';
import type { FieldLayout, StructAnalysis } from './types';

/**
 * Renders a markdown hover when the user points at a struct name or one of
 * its fields. Two hover styles:
 *
 *   * **Struct hover** — full byte map (offsets, sizes, padding rows),
 *     padding percentage, optimization suggestion if available.
 *   * **Field hover** — compact one-field view (offset, size, padding
 *     before, alignment, parent struct).
 *
 * Reads from the cached AnalysisResult in DiagnosticProvider — no extra
 * analyzer call per hover.
 */
export class LayoutHoverProvider implements vscode.HoverProvider
{
    constructor(private readonly diagnosticProvider: DiagnosticProvider) {}

    provideHover(
        doc: vscode.TextDocument,
        position: vscode.Position,
        _token: vscode.CancellationToken
    ): vscode.ProviderResult<vscode.Hover>
    {
        const result = this.diagnosticProvider.getLatestResult(doc.uri);
        if (!result) return null;

        const wordRange = doc.getWordRangeAtPosition(
            position, /[A-Za-z_][A-Za-z0-9_]*/);
        if (!wordRange) return null;

        const word = doc.getText(wordRange);
        const line = position.line;

        for (const s of result.structs)
        {
            // Struct name hover — on the declaration line.
            if (s.source_location.line - 1 === line && s.name === word)
                return new vscode.Hover(formatStructHover(s), wordRange);

            // Field name hover — on the field's source line.
            for (const f of s.original.fields)
            {
                if (f.source_line !== null
                    && f.source_line !== undefined
                    && f.source_line - 1 === line
                    && f.name === word)
                {
                    return new vscode.Hover(formatFieldHover(s, f), wordRange);
                }
            }
        }
        return null;
    }
}

function hex(n: number): string
{
    return '0x' + n.toString(16).padStart(2, '0');
}

function formatStructHover(s: StructAnalysis): vscode.MarkdownString
{
    const md = new vscode.MarkdownString();
    md.supportThemeIcons = true;

    const sizeWord = s.original.total_size === 1 ? 'byte' : 'bytes';
    md.appendMarkdown(`**${s.kind} \`${s.name}\`** — \`${s.original.total_size}\` ${sizeWord}, align \`${s.original.total_alignment}\``);
    if (s.qualified_name && s.qualified_name !== s.name)
        md.appendMarkdown(`  \n*${s.qualified_name}*`);
    md.appendMarkdown('\n\n');

    if (s.original.total_padding > 0)
    {
        const pct = s.original.padding_percentage.toFixed(1);
        md.appendMarkdown(`Padding: **${s.original.total_padding} bytes** (${pct} %)\n\n`);
    }
    else
    {
        md.appendMarkdown(`No padding.\n\n`);
    }

    // Byte map.
    md.appendMarkdown('| Offset | Size | Field | Type |\n');
    md.appendMarkdown('|---:|---:|---|---|\n');

    for (const f of s.original.fields)
    {
        if (f.padding_before > 0)
        {
            const padStart = f.offset - f.padding_before;
            const padEnd = f.offset - 1;
            md.appendMarkdown(
                `| \`${hex(padStart)}\`–\`${hex(padEnd)}\` | ${f.padding_before} | _padding_ | — |\n`
            );
        }
        md.appendMarkdown(
            `| \`${hex(f.offset)}\` | ${f.size} | \`${f.name}\` | \`${f.type}\` |\n`
        );
    }

    if (s.original.trailing_padding > 0 && s.original.fields.length > 0)
    {
        const last = s.original.fields[s.original.fields.length - 1];
        const padStart = last.offset + last.size;
        const padEnd = s.original.total_size - 1;
        md.appendMarkdown(
            `| \`${hex(padStart)}\`–\`${hex(padEnd)}\` | ${s.original.trailing_padding} | _trailing padding_ | — |\n`
        );
    }

    if (s.optimized
        && s.suggested_order
        && s.bytes_saved !== null
        && s.bytes_saved !== undefined
        && s.bytes_saved > 0)
    {
        md.appendMarkdown(
            `\n⚡ **Reorder saves ${s.bytes_saved} bytes** `
            + `(${s.original.total_size}B → ${s.optimized.total_size}B):\n\n`
        );
        md.appendMarkdown('`' + s.suggested_order.join('`, `') + '`\n');
        md.appendMarkdown('\n*(Use the lightbulb 💡 to apply.)*\n');
    }
    else if (s.is_already_optimal)
    {
        if (s.original.total_padding > 0)
        {
            // Bytes-saved == 0 means no reorder reduces total size, but the
            // user can still see padding — explain that it's unavoidable
            // for this set of fields (size constrained by max alignment).
            md.appendMarkdown(
                `\n✅ **Alignment-optimal** — ${s.original.total_padding} byte`
                + (s.original.total_padding === 1 ? '' : 's')
                + ` of unavoidable padding `
                + `(${s.original.useful_data_size}B useful data → must round up `
                + `to ${s.original.total_size}B for align ${s.original.total_alignment}).\n\n`
                + `Reorder may consolidate internal padding to trailing position, `
                + `but cannot reduce total size.\n`
            );
        }
        else
        {
            md.appendMarkdown('\n✅ **Perfectly packed** — no padding.\n');
        }
    }
    else if (!s.optimized)
    {
        md.appendMarkdown(
            '\nℹ️ Optimization not offered '
            + '(bitfield, virtual method, inheritance, packing, '
            + 'preprocessor in body, or an unresolvable field type).\n'
        );
    }

    return md;
}

function formatFieldHover(s: StructAnalysis, f: FieldLayout): vscode.MarkdownString
{
    const md = new vscode.MarkdownString();
    md.appendMarkdown(`**\`${f.name}\`** : \`${f.type}\`\n\n`);

    const rows: [string, string][] = [
        ['Offset',    `\`${hex(f.offset)}\` (${f.offset})`],
        ['Size',      `${f.size} bytes`],
        ['Alignment', `${f.alignment}`],
        ['Kind',      `\`${f.kind}\``],
    ];
    if (f.padding_before > 0)
        rows.push(['⚠ Padding before', `**${f.padding_before} bytes**`]);
    if (f.original_index !== f.offset)
        rows.push(['Original index', `${f.original_index}`]);

    md.appendMarkdown('| | |\n|---|---|\n');
    for (const [k, v] of rows)
        md.appendMarkdown(`| ${k} | ${v} |\n`);

    md.appendMarkdown(
        `\nIn ${s.kind} \`${s.name}\` `
        + `(\`${s.original.total_size}\` bytes total, align \`${s.original.total_alignment}\`)\n`
    );

    return md;
}
