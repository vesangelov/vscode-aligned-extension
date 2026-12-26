import {
    ROW_BYTES, bytes, displayName, explainPadding, gridRows, segments
} from '../src/layout-view';
import type { Segment, StructView, ViewMessage, ViewState } from '../src/layout-view';
import type { FieldLayout, Layout } from '../src/types';
import './style.css';

declare function acquireVsCodeApi(): {
    postMessage(message: ViewMessage): void;
    getState(): Saved | undefined;
    setState(state: Saved): void;
};

interface Saved
{
    onlyWasteful: boolean;
    selected: string | null;
}

const vscode = acquireVsCodeApi();
const app = document.getElementById('app')!;
const saved: Saved = vscode.getState() ?? { onlyWasteful: false, selected: null };
let state: ViewState | undefined;

type Child = Node | string | null | undefined | false;

function el<K extends keyof HTMLElementTagNameMap>(
    tag: K, className = '', ...children: Child[]
): HTMLElementTagNameMap[K]
{
    const e = document.createElement(tag);
    if (className) e.className = className;
    for (const c of children) if (c) e.append(c);
    return e;
}

function button(label: string, className: string, onClick: () => void): HTMLButtonElement
{
    const b = el('button', className, label);
    b.type = 'button';
    b.addEventListener('click', onClick);
    return b;
}

const hex = (n: number): string => '0x' + n.toString(16).padStart(2, '0');
const keyOf = (v: StructView): string => v.analysis.qualified_name ?? v.analysis.name;

function save(): void
{
    vscode.setState(saved);
}

// ─── Drawing ─────────────────────────────────────────────────────────────────

/** A member keeps its colour when it moves: it depends on the declared order. */
function paint(e: HTMLElement, layout: Layout, seg: Segment): void
{
    e.classList.add(seg.kind);
    e.title = describe(layout, seg);
    if (seg.kind !== 'field') return;
    const f = layout.fields[seg.field];
    e.classList.add(`c${f.original_index % 8}`);
    e.dataset.member = String(f.original_index);
}

function describe(layout: Layout, seg: Segment): string
{
    if (seg.kind === 'padding') return explainPadding(layout, seg);
    if (seg.kind === 'hidden') return `${bytes(seg.size)} of bitfields, including any gaps between them`;
    const f = layout.fields[seg.field];
    return `${displayName(f.name)}: ${f.type}\n`
        + `offset ${f.offset}, ${bytes(f.size)}, alignment ${f.alignment}`;
}

function strip(layout: Layout, isUnion: boolean): HTMLElement
{
    const e = el('div', 'strip');
    const segs: Segment[] = isUnion
        ? largestMember(layout)
        : segments(layout);
    for (const seg of segs)
    {
        const part = el('span');
        part.style.flexGrow = String(seg.size);
        paint(part, layout, seg);
        e.append(part);
    }
    return e;
}

function largestMember(layout: Layout): Segment[]
{
    let best = -1;
    layout.fields.forEach((f, i) =>
    {
        if (best < 0 || f.size > layout.fields[best].size) best = i;
    });
    return best < 0 ? [] : memberBar(layout, best);
}

/** One union member and the bytes it leaves unused. */
function memberBar(layout: Layout, i: number): Segment[]
{
    const size = layout.fields[i].size;
    const out: Segment[] = [{ kind: 'field', offset: 0, size, field: i }];
    if (layout.total_size > size)
        out.push({ kind: 'padding', offset: size, size: layout.total_size - size, field: -1 });
    return out;
}

function grid(layout: Layout, cacheLine: number): HTMLElement
{
    const segs = segments(layout);
    const e = el('div', 'grid');
    const header = el('div', 'grid-row grid-header', el('span', 'offset'));
    for (let i = 0; i < ROW_BYTES; i++) header.append(el('span', '', String(i)));
    header.setAttribute('aria-hidden', 'true');
    e.append(header);

    for (const row of gridRows(segs))
    {
        if (cacheLine > 0 && row.offset > 0 && row.offset % cacheLine === 0)
            e.append(el('div', 'cache-line', `cache line ${row.offset / cacheLine + 1}`));
        const line = el('div', 'grid-row', el('span', 'offset', hex(row.offset)));
        if (row.kind === 'cells')
        {
            for (const c of row.cells)
            {
                const seg = segs[c.segment];
                const cell = el('span', 'cell');
                cell.style.gridColumn = `${c.column + 2} / span ${c.span}`;
                paint(cell, layout, seg);
                if (c.first) cell.append(el('span', 'label', label(layout, seg)));
                line.append(cell);
            }
        }
        else
        {
            const cell = el('span', 'cell skip',
                el('span', 'label', `⋯ ${bytes(row.bytes)} ${row.kind === 'more' ? 'more' : ''}`));
            cell.style.gridColumn = `2 / span ${ROW_BYTES}`;
            if (row.kind === 'skip') paint(cell, layout, segs[row.segment]);
            line.append(cell);
        }
        e.append(line);
    }
    return e;
}

function label(layout: Layout, seg: Segment): string
{
    if (seg.kind === 'field') return displayName(layout.fields[seg.field].name);
    return seg.kind === 'hidden' ? 'bitfields' : seg.size > 1 ? `${seg.size} padding` : 'pad';
}

function unionBars(layout: Layout): HTMLElement
{
    const e = el('div', 'union');
    layout.fields.forEach((f, i) =>
    {
        const bar = el('div', 'strip');
        for (const seg of memberBar(layout, i))
        {
            const part = el('span');
            part.style.flexGrow = String(seg.size);
            paint(part, layout, seg);
            if (seg.kind === 'padding') part.title = `${bytes(seg.size)} unused by ${f.name}`;
            bar.append(part);
        }
        e.append(el('span', 'union-name', displayName(f.name)), bar,
            el('span', 'dim', bytes(f.size)));
    });
    return e;
}

function memberTable(layout: Layout): HTMLElement
{
    const table = el('table', 'members');
    const head = el('tr');
    for (const h of ['Member', 'Type', 'Offset', 'Size', 'Align']) head.append(el('th', '', h));
    table.append(el('thead', '', head));
    const body = el('tbody');
    for (const f of layout.fields) body.append(memberRow(f));
    table.append(body);
    return table;
}

function memberRow(f: FieldLayout): HTMLElement
{
    const tr = el('tr', '',
        el('td', '', el('span', `chip field c${f.original_index % 8}`), displayName(f.name)),
        el('td', 'dim', f.type),
        el('td', 'num', String(f.offset)),
        el('td', 'num', String(f.size)),
        el('td', 'num', String(f.alignment)));
    tr.dataset.member = String(f.original_index);
    const line = f.source_line;
    if (line)
    {
        tr.classList.add('link');
        tr.title = `Go to line ${line}`;
        tr.addEventListener('click', () => vscode.postMessage({ type: 'reveal', line }));
    }
    return tr;
}

// ─── Page ────────────────────────────────────────────────────────────────────

function visible(): StructView[]
{
    return (state?.structs ?? []).filter((v) => !saved.onlyWasteful || v.canReorder);
}

function toolbar(): HTMLElement
{
    const structs = state!.structs;
    const wins = structs.filter((v) => v.canReorder);
    const total = wins.reduce((n, v) => n + (v.analysis.bytes_saved ?? 0), 0);
    const box = el('input');
    box.type = 'checkbox';
    box.checked = saved.onlyWasteful;
    box.addEventListener('change', () =>
    {
        saved.onlyWasteful = box.checked;
        save();
        render();
    });
    return el('div', 'toolbar',
        el('strong', '', state!.file ?? ''),
        el('span', 'dim', `${structs.length} struct${structs.length === 1 ? '' : 's'}`
            + ` · ${state!.platform}`
            + (total > 0 ? ` · ${bytes(total)} to save` : ' · nothing to save')),
        el('span', 'spacer'),
        el('label', 'control', box, 'Only wasteful'),
        wins.length > 1
            && button('Reorder all', 'secondary', () => vscode.postMessage({ type: 'reorderAll' })));
}

function structList(list: StructView[], selected: StructView | undefined): HTMLElement
{
    const table = el('div', 'table');
    table.tabIndex = 0;
    table.setAttribute('role', 'listbox');
    table.setAttribute('aria-label', 'Structs in this file');
    table.append(el('div', 'row header', el('span', '', 'Memory'), el('span', '', 'Struct'),
        el('span', 'num', 'Size'), el('span', 'num', 'Padding'), el('span', 'num', 'Can save')));
    list.forEach((v, i) =>
    {
        const a = v.analysis;
        const row = el('div', v === selected ? 'row selected' : 'row',
            strip(a.original, a.kind === 'union'),
            el('span', 'name', a.qualified_name ?? a.name),
            el('span', 'num', a.is_partial ? '?' : `${a.original.total_size} B`),
            el('span', 'num dim', a.is_partial ? '?' : `${a.original.total_padding} B`),
            el('span', 'num saving', v.canReorder ? `−${a.bytes_saved} B` : ''));
        row.id = `s${i}`;
        row.setAttribute('role', 'option');
        row.setAttribute('aria-selected', String(v === selected));
        row.setAttribute('aria-label', `${a.kind} ${a.name}, `
            + (a.is_partial ? 'size unknown' : `${bytes(a.original.total_size)}, `
                + `${bytes(a.original.total_padding)} of padding`)
            + (v.canReorder ? `, can save ${bytes(a.bytes_saved ?? 0)}` : ''));
        row.addEventListener('click', () => select(v));
        row.addEventListener('dblclick', () => reveal(v));
        table.append(row);
        if (v === selected) table.setAttribute('aria-activedescendant', row.id);
    });
    table.addEventListener('keydown', (e) =>
    {
        const at = selected ? list.indexOf(selected) : -1;
        const to = { ArrowDown: at + 1, ArrowUp: at - 1, Home: 0, End: list.length - 1 }[e.key];
        if (e.key === 'Enter' && selected) reveal(selected);
        else if (to !== undefined && list[to]) select(list[to]);
        else return;
        e.preventDefault();
    });
    return table;
}

function select(v: StructView): void
{
    saved.selected = keyOf(v);
    save();
    render();
}

function reveal(v: StructView): void
{
    vscode.postMessage({ type: 'reveal', line: v.analysis.source_location.line });
}

function details(v: StructView): HTMLElement
{
    const a = v.analysis;
    const before = a.original;
    const after = v.canReorder ? a.optimized : null;
    const cacheLine = state!.cacheLine;
    const e = el('div', 'details');

    e.append(el('div', 'title',
        el('strong', '', `${a.kind} ${a.qualified_name ?? a.name}`),
        after && el('span', '', `${before.total_size} → ${after.total_size} bytes`),
        after && el('span', 'saving',
            `${Math.round(100 * (a.bytes_saved ?? 0) / before.total_size)}% smaller`),
        el('span', 'spacer'),
        button('Go to code', 'secondary', () => reveal(v)),
        after && button('Reorder fields', 'primary', () => vscode.postMessage(
            { type: 'reorder', line: a.source_location.line, name: a.name }))));

    if (a.is_partial)
        e.append(el('p', 'note', '⚠ Some members could not be sized, so the real struct is larger '
            + 'than drawn here. Put // @struct-align: size=N align=M above the member, '
            + 'or run deep analysis.'));

    if (a.kind === 'union')
    {
        e.append(el('p', 'dim', `All members share the same ${bytes(before.total_size)}.`),
            unionBars(before), memberTable(before));
        return e;
    }

    const maps = el('div', 'maps');
    maps.append(figure(after ? 'Now' : 'Layout', before, cacheLine));
    if (after) maps.append(figure('Reordered', after, cacheLine));
    e.append(maps);

    const why = segments(before).filter((s) => s.kind === 'padding');
    if (why.length > 0)
    {
        const list = el('ul', 'why');
        for (const s of why) list.append(el('li', '', explainPadding(before, s)));
        e.append(el('h2', '', 'Why there is padding'), list);
        if (!after && a.is_already_optimal)
            e.append(el('p', 'dim', '✓ No other order of these members makes it smaller.'));
    }
    if (v.split.length > 0)
        e.append(el('p', 'note', `Split across two cache lines: ${v.split.map(displayName).join(', ')}`));
    e.append(el('h2', '', 'Members'), memberTable(before));
    if (v.hasBitfields)
        e.append(el('p', 'dim', 'Bitfields count towards the size but are not listed.'));
    return e;
}

function figure(name: string, layout: Layout, cacheLine: number): HTMLElement
{
    return el('section', 'map',
        el('h2', '', name, el('span', 'dim', ` ${bytes(layout.total_size)}, `
            + (layout.total_padding > 0 ? `${layout.total_padding} of them padding` : 'no padding'))),
        grid(layout, cacheLine));
}

function render(): void
{
    if (!state) return;
    const old = app.querySelector<HTMLElement>('.table');
    const hadFocus = document.activeElement === old && old !== null;
    const scroll = [old?.scrollTop ?? 0, app.querySelector('.details')?.scrollTop ?? 0];
    const previous = app.dataset.selected;

    if (state.file === null || state.structs.length === 0)
    {
        app.replaceChildren(el('p', 'empty', state.file === null
            ? 'Open a C or C++ file to see how its structs are laid out in memory.'
            : `No structs in ${state.file}.`));
        return;
    }
    const list = visible();
    const selected = list.find((v) => keyOf(v) === saved.selected) ?? list[0];
    const table = structList(list, selected);
    app.replaceChildren(toolbar(), table,
        selected ? details(selected) : el('p', 'empty', 'Nothing to save in this file.'));
    app.dataset.selected = selected ? keyOf(selected) : '';
    table.scrollTop = scroll[0];
    if (previous === app.dataset.selected)
        app.querySelector('.details')?.scrollTo(0, scroll[1]);
    table.querySelector('.selected')?.scrollIntoView({ block: 'nearest' });
    if (hadFocus) table.focus();
}

// Pointing at a member lights it up everywhere in the details.
app.addEventListener('mouseover', (e) =>
{
    const box = app.querySelector('.details');
    if (!box) return;
    const target = e.target as HTMLElement;
    const member = box.contains(target)
        ? target.closest<HTMLElement>('[data-member]')?.dataset.member : undefined;
    box.classList.toggle('focusing', member !== undefined);
    for (const m of box.querySelectorAll<HTMLElement>('[data-member]'))
        m.classList.toggle('lit', m.dataset.member === member);
});

window.addEventListener('message', (e: MessageEvent<ViewState>) =>
{
    if (e.data?.type !== 'state') return;
    state = e.data;
    const wanted = state.structs[state.selected];
    if (wanted)
    {
        saved.selected = keyOf(wanted);
        // The cursor is on a struct the filter hides: show it anyway.
        if (saved.onlyWasteful && !wanted.canReorder) saved.onlyWasteful = false;
        save();
    }
    render();
});

vscode.postMessage({ type: 'ready' });
