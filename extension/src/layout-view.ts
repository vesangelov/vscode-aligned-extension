// Turns a Layout into drawable pieces. Shared by the extension host and the
// webview, so it must not import `vscode` or touch the DOM.
import type { Layout, StructAnalysis } from './types';

/** `hidden` is storage the analyzer counts but doesn't list: bitfields. */
export type SegmentKind = 'field' | 'padding' | 'hidden';

export interface Segment
{
    kind: SegmentKind;
    offset: number;
    size: number;
    /** Index into `layout.fields`; for padding, the member that caused it (-1: the end). */
    field: number;
}

export interface Cell
{
    segment: number;
    column: number;
    span: number;
    /** The segment starts here, so this is where its label goes. */
    first: boolean;
}

export type GridRow =
    | { kind: 'cells'; offset: number; cells: Cell[] }
    | { kind: 'skip'; offset: number; bytes: number; segment: number }
    | { kind: 'more'; offset: number; bytes: number };

export interface StructView
{
    analysis: StructAnalysis;
    canReorder: boolean;
    hasBitfields: boolean;
    split: string[];
}

export interface ViewState
{
    type: 'state';
    file: string | null;
    platform: string;
    cacheLine: number;
    structs: StructView[];
    /** Index into `structs`, or -1 to leave the selection alone. */
    selected: number;
}

export type ViewMessage =
    | { type: 'ready' }
    | { type: 'reveal'; line: number }
    | { type: 'reorder'; line: number; name: string }
    | { type: 'reorderAll' };

export const ROW_BYTES = 8;
const MAX_ROWS = 256;

/** Covers [0, total_size) without holes or overlaps. Not meaningful for unions. */
export function segments(layout: Layout): Segment[]
{
    const out: Segment[] = [];
    let pos = 0;
    const fill = (end: number, padding: number, field: number): void =>
    {
        const gap = end - pos;
        if (gap <= 0) return;
        const pad = Math.min(gap, padding);
        if (gap > pad) out.push({ kind: 'hidden', offset: pos, size: gap - pad, field: -1 });
        if (pad > 0) out.push({ kind: 'padding', offset: end - pad, size: pad, field });
        pos = end;
    };
    layout.fields.forEach((f, i) =>
    {
        if (f.size <= 0 || f.offset < pos) return;
        fill(f.offset, f.padding_before, i);
        out.push({ kind: 'field', offset: f.offset, size: f.size, field: i });
        pos = f.offset + f.size;
    });
    fill(layout.total_size, layout.trailing_padding, -1);
    return out;
}

/** Rows of ROW_BYTES; the middle of long members is folded into one `skip` row. */
export function gridRows(segs: readonly Segment[]): GridRow[]
{
    const rows: GridRow[] = [];
    const last = segs[segs.length - 1];
    const total = last ? last.offset + last.size : 0;
    let s = 0;
    for (let offset = 0; offset < total;)
    {
        if (rows.length >= MAX_ROWS)
        {
            rows.push({ kind: 'more', offset, bytes: total - offset });
            break;
        }
        while (segs[s].offset + segs[s].size <= offset) s++;

        const left = segs[s].offset + segs[s].size - offset;
        const full = Math.floor(left / ROW_BYTES);
        const isInside = segs[s].offset < offset;
        if (isInside && full > 3)
        {
            const bytes = (full - 1) * ROW_BYTES;
            rows.push({ kind: 'skip', offset, bytes, segment: s });
            offset += bytes;
            continue;
        }

        const end = Math.min(offset + ROW_BYTES, total);
        const cells: Cell[] = [];
        for (let i = s; i < segs.length && segs[i].offset < end; i++)
        {
            const from = Math.max(segs[i].offset, offset);
            const to = Math.min(segs[i].offset + segs[i].size, end);
            cells.push({
                segment: i,
                column: from - offset,
                span: to - from,
                first: from === segs[i].offset,
            });
        }
        rows.push({ kind: 'cells', offset, cells });
        offset += ROW_BYTES;
    }
    return rows;
}

export function bytes(n: number): string
{
    return `${n} byte${n === 1 ? '' : 's'}`;
}

/** Plain-language reason a run of padding exists. */
export function explainPadding(layout: Layout, seg: Segment): string
{
    const f = layout.fields[seg.field];
    if (f)
        return `${bytes(seg.size)} skipped: ${displayName(f.name)} must start at a multiple of `
            + `${f.alignment}, so it moves from ${seg.offset} to ${f.offset}.`;
    return `${bytes(seg.size)} added at the end: the size must be a multiple of `
        + `${layout.total_alignment}, so that every element of an array is aligned.`;
}

export function displayName(name: string): string
{
    if (name === '__vtable_ptr') return 'vtable pointer';
    if (name === '__base') return 'base class';
    return name;
}
