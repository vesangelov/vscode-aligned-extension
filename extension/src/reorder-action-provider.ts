import * as vscode from 'vscode';

import type { DiagnosticProvider } from './diagnostic-provider';
import { canReorder, hasPositionalInit, planReorder } from './reorder';
import type { ReorderPlan } from './reorder';
import type { StructAnalysis } from './types';

const REORDER_KIND = vscode.CodeActionKind.QuickFix.append('structAlign.reorder');
const ASSERT_KIND = vscode.CodeActionKind.Refactor.append('structAlign.assertSize');

export function documentLines(doc: vscode.TextDocument): string[]
{
    return doc.getText().split(/\r\n|\r|\n/);
}

export function addPlanToEdit(
    edit: vscode.WorkspaceEdit,
    doc: vscode.TextDocument,
    plan: ReorderPlan
): void
{
    const range = new vscode.Range(
        new vscode.Position(plan.startLine, 0), doc.lineAt(plan.endLine).range.end);
    edit.replace(doc.uri, range, plan.lines.join('\n'));
}

/**
 * Code actions for a struct under the cursor:
 *   * Reorder its fields (Quick Fix). When the source can't be rewritten
 *     safely, offers to show the suggested order instead.
 *   * Pin its current size with a static_assert (Refactor).
 */
export class ReorderCodeActionProvider implements vscode.CodeActionProvider
{
    static readonly metadata: vscode.CodeActionProviderMetadata = {
        providedCodeActionKinds: [REORDER_KIND, vscode.CodeActionKind.QuickFix, ASSERT_KIND]
    };

    constructor(private readonly diagnosticProvider: DiagnosticProvider) {}

    provideCodeActions(
        doc: vscode.TextDocument,
        range: vscode.Range
    ): vscode.CodeAction[]
    {
        // getCurrentResult() is undefined while the analysis lags behind the
        // text; acting on stale line numbers would corrupt the file.
        const result = this.diagnosticProvider.getCurrentResult(doc);
        if (!result) return [];

        const lines = documentLines(doc);
        const actions: vscode.CodeAction[] = [];
        for (const s of result.structs)
        {
            const first = s.source_location.line - 1;
            const last = (s.source_end_line ?? s.source_location.line) - 1;
            if (range.end.line < first || range.start.line > last) continue;

            if (canReorder(s)) actions.push(this.buildReorder(doc, lines, s));
            if (range.start.line === first)
            {
                const a = this.buildSizeAssert(doc, lines, s);
                if (a) actions.push(a);
            }
        }
        return actions;
    }

    private buildReorder(
        doc: vscode.TextDocument,
        lines: string[],
        s: StructAnalysis
    ): vscode.CodeAction
    {
        const outcome = planReorder(lines, s);
        const saving = `saves ${s.bytes_saved} bytes: `
            + `${s.original.total_size}B → ${s.optimized!.total_size}B`;

        let action: vscode.CodeAction;
        if (outcome.ok)
        {
            const risky = hasPositionalInit(lines, s.name);
            action = new vscode.CodeAction(
                `Reorder fields in ${s.kind} ${s.name} (${saving})`
                    + (risky ? ' — check positional initializers' : ''),
                REORDER_KIND);
            action.edit = new vscode.WorkspaceEdit();
            addPlanToEdit(action.edit, doc, outcome.plan);
            action.isPreferred = !risky;
        }
        else
        {
            action = new vscode.CodeAction(
                `Show better field order for ${s.kind} ${s.name} (${saving})`, REORDER_KIND);
            action.command = {
                title: 'Show suggested order',
                command: 'structAlign.applyReorder',
                arguments: [doc.uri, s.source_location.line, s.name],
            };
        }
        action.diagnostics = vscode.languages.getDiagnostics(doc.uri).filter(
            (d) => d.code === 'OPTIMIZATION_AVAILABLE'
                && d.range.start.line === s.source_location.line - 1);
        return action;
    }

    private buildSizeAssert(
        doc: vscode.TextDocument,
        lines: string[],
        s: StructAnalysis
    ): vscode.CodeAction | null
    {
        if (s.is_partial || !s.source_end_line) return null;
        const endText = lines[s.source_end_line - 1] ?? '';
        if (!/}[^{}]*;\s*(\/[/*].*)?$/.test(endText)) return null;

        const isC = doc.languageId === 'c';
        const tagged = new RegExp(`\\b${s.kind}\\s+${s.name}\\b`)
            .test(lines[s.source_location.line - 1] ?? '');
        const type = isC && tagged ? `${s.kind} ${s.name}` : s.name;
        if (lines.some((l) => l.includes(`sizeof(${type}) ==`))) return null;

        const indent = /^\s*/.exec(endText)![0];
        const keyword = isC ? '_Static_assert' : 'static_assert';
        const action = new vscode.CodeAction(
            `Add ${keyword} for the size of ${s.name} (${s.original.total_size} bytes)`,
            ASSERT_KIND);
        action.edit = new vscode.WorkspaceEdit();
        action.edit.insert(
            doc.uri,
            doc.lineAt(s.source_end_line - 1).range.end,
            `\n${indent}${keyword}(sizeof(${type}) == ${s.original.total_size}, `
                + `"${s.name}: unexpected size");`);
        return action;
    }
}
