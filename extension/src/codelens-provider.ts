import * as vscode from 'vscode';

import type { DiagnosticProvider } from './diagnostic-provider';
import { canReorder } from './reorder';
import type { StructAnalysis } from './types';

/** One-line size summary above every struct, plus an "apply" lens. */
export class LayoutCodeLensProvider implements vscode.CodeLensProvider
{
    readonly onDidChangeCodeLenses: vscode.Event<void>;

    constructor(private readonly diagnosticProvider: DiagnosticProvider)
    {
        this.onDidChangeCodeLenses = diagnosticProvider.onDidUpdate;
    }

    provideCodeLenses(doc: vscode.TextDocument): vscode.CodeLens[]
    {
        const cfg = vscode.workspace.getConfiguration('structAlign', doc.uri);
        if (!cfg.get<boolean>('codeLens', true)) return [];
        const result = this.diagnosticProvider.getLatestResult(doc.uri);
        if (!result) return [];
        const cacheLine = cfg.get<number>('cacheLineSize', 64);

        const lenses: vscode.CodeLens[] = [];
        for (const s of result.structs)
        {
            const line = s.source_location.line - 1;
            if (line < 0 || line >= doc.lineCount) continue;
            const range = new vscode.Range(line, 0, line, 0);
            lenses.push(new vscode.CodeLens(range, {
                title: summary(s, cacheLine),
                tooltip: 'Show the memory layout',
                command: 'structAlign.showLayout',
                arguments: [doc.uri, s.source_location.line],
            }));
            if (canReorder(s))
            {
                lenses.push(new vscode.CodeLens(range, {
                    title: `$(zap) Reorder to save ${s.bytes_saved} B `
                        + `(${s.original.total_size} → ${s.optimized!.total_size})`,
                    command: 'structAlign.applyReorder',
                    arguments: [doc.uri, s.source_location.line, s.name],
                }));
            }
        }
        return lenses;
    }
}

export function summary(s: StructAnalysis, cacheLine: number): string
{
    if (s.is_partial)
        return 'size unknown — some members could not be resolved';
    const l = s.original;
    const parts = [`${l.total_size} B`, `align ${l.total_alignment}`];
    parts.push(l.total_padding > 0
        ? `${l.total_padding} B padding (${l.padding_percentage.toFixed(0)}%)`
        : 'no padding');
    if (cacheLine > 0 && l.total_size > cacheLine)
        parts.push(`${Math.ceil(l.total_size / cacheLine)} cache lines`);
    return parts.join(' · ');
}
