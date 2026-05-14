import * as vscode from 'vscode';

import type { DiagnosticProvider } from './diagnostic-provider';
import type { StructAnalysis } from './types';

const REORDER_KIND = vscode.CodeActionKind.QuickFix.append('structAlign.reorder');

/**
 * Offers a Quick Fix that rewrites a struct body with the suggested
 * optimal field order, eliminating padding. Only fires when the reorder
 * is *safe* — one field per line, contiguous lines, all fields tagged
 * with `source_line`. When the source is too complex to rewrite reliably
 * (multi-decl line, missing source lines, fields interleaved with other
 * declarations), the action is suppressed rather than risk a wrong edit.
 *
 * The action is associated with the per-struct `OPTIMIZATION_AVAILABLE`
 * diagnostic so the lightbulb appears when hovering the hint.
 */
export class ReorderCodeActionProvider implements vscode.CodeActionProvider
{
    static readonly metadata: vscode.CodeActionProviderMetadata = {
        providedCodeActionKinds: [REORDER_KIND, vscode.CodeActionKind.QuickFix]
    };

    constructor(private readonly diagnosticProvider: DiagnosticProvider) {}

    provideCodeActions(
        doc: vscode.TextDocument,
        range: vscode.Range,
        context: vscode.CodeActionContext,
        _token: vscode.CancellationToken
    ): vscode.CodeAction[]
    {
        const result = this.diagnosticProvider.getLatestResult(doc.uri);
        if (!result) return [];

        const actions: vscode.CodeAction[] = [];
        const handledStructs = new Set<string>();

        // First: diagnostic-driven. If the user is hovering an
        // OPTIMIZATION_AVAILABLE hint, offer the reorder for that struct.
        for (const diag of context.diagnostics)
        {
            if (diag.code !== 'OPTIMIZATION_AVAILABLE') continue;
            const targetLine = diag.range.start.line;
            const s = result.structs.find(
                (st) =>
                    st.source_location.line - 1 === targetLine
                    && st.suggested_order !== null
                    && st.suggested_order !== undefined
                    && st.bytes_saved !== null
                    && (st.bytes_saved ?? 0) > 0
            );
            if (!s) continue;
            const a = this.buildAction(doc, s);
            if (a)
            {
                a.diagnostics = [diag];
                actions.push(a);
                handledStructs.add(s.name);
            }
        }

        // Second: cursor-position fallback. Even without a diagnostic in
        // range, if the cursor is anywhere inside an optimizable struct
        // body, offer the reorder.
        for (const s of result.structs)
        {
            if (handledStructs.has(s.name)) continue;
            if (!s.suggested_order || s.suggested_order.length === 0) continue;
            if ((s.bytes_saved ?? 0) <= 0) continue;
            if (!this.cursorInStruct(range, s)) continue;
            const a = this.buildAction(doc, s);
            if (a) actions.push(a);
        }

        return actions;
    }

    private cursorInStruct(range: vscode.Range, s: StructAnalysis): boolean
    {
        const startLine = s.source_location.line - 1;
        let endLine = startLine;
        for (const f of s.original.fields)
        {
            if (f.source_line && f.source_line - 1 > endLine)
                endLine = f.source_line - 1;
        }
        return range.start.line >= startLine && range.start.line <= endLine + 1;
    }

    private buildAction(
        doc: vscode.TextDocument,
        s: StructAnalysis
    ): vscode.CodeAction | null
    {
        if (!s.suggested_order || s.suggested_order.length === 0) return null;
        if (!s.optimized) return null;

        // Map field name → full source line text.
        const nameToLine = new Map<string, { lineIdx: number; text: string }>();
        let minLine = Number.POSITIVE_INFINITY;
        let maxLine = Number.NEGATIVE_INFINITY;

        for (const f of s.original.fields)
        {
            if (f.source_line === null || f.source_line === undefined) return null;
            const lineIdx = f.source_line - 1;
            if (lineIdx < 0 || lineIdx >= doc.lineCount) return null;
            const text = doc.lineAt(lineIdx).text;

            // Safety: reject lines that appear to declare more than one field
            // (e.g., `int a, b, c;`). The analyzer's `original_index` would
            // assign each declarator a separate FieldLayout but they share a
            // source_line, which would corrupt the reorder.
            const semis = (text.match(/;/g) ?? []).length;
            const commasOutsideAngles = this.countTopLevelCommas(text);
            if (semis !== 1) return null;
            if (commasOutsideAngles > 0) return null;

            if (nameToLine.has(f.name))
            {
                // Two fields on the same name? Defensive — bail.
                return null;
            }
            nameToLine.set(f.name, { lineIdx, text });

            if (lineIdx < minLine) minLine = lineIdx;
            if (lineIdx > maxLine) maxLine = lineIdx;
        }

        if (!Number.isFinite(minLine) || !Number.isFinite(maxLine)) return null;

        // Contiguity check — every line in [minLine .. maxLine] must be one
        // of the field lines we mapped. If something else sneaks in (a method
        // declaration, a stray line, etc.), bail.
        const allLines = new Set(
            Array.from(nameToLine.values()).map((v) => v.lineIdx)
        );
        for (let i = minLine; i <= maxLine; ++i)
        {
            if (!allLines.has(i)) return null;
        }

        // Build the reordered text.
        const newLines: string[] = [];
        for (const name of s.suggested_order)
        {
            const entry = nameToLine.get(name);
            if (!entry) return null; // suggested order references a name we don't have
            newLines.push(entry.text);
        }
        const replacement = newLines.join('\n');

        // Construct the edit.
        const edit = new vscode.WorkspaceEdit();
        const startPos = new vscode.Position(minLine, 0);
        const endPos = doc.lineAt(maxLine).range.end;
        edit.replace(doc.uri, new vscode.Range(startPos, endPos), replacement);

        const action = new vscode.CodeAction(
            `Reorder fields in struct ${s.name} `
                + `(saves ${s.bytes_saved} bytes: ${s.original.total_size}B → ${s.optimized.total_size}B)`,
            REORDER_KIND
        );
        action.edit = action.edit ?? new vscode.WorkspaceEdit();
        action.edit = edit;
        action.isPreferred = true;
        return action;
    }

    /**
     * Counts commas at the top level of an expression — i.e., commas that
     * are not inside `(...)`, `[...]`, or `<...>`. Used to detect multi-
     * declarator lines like `int a, b, c;`. Returns 0 for `vector<int, A>`
     * because the comma is inside the angle brackets.
     */
    private countTopLevelCommas(line: string): number
    {
        let count = 0;
        let paren = 0;
        let brk = 0;
        let ang = 0;
        let inString = false;
        let stringChar = '';
        for (let i = 0; i < line.length; ++i)
        {
            const c = line[i];
            if (inString)
            {
                if (c === '\\') { i += 1; continue; }
                if (c === stringChar) inString = false;
                continue;
            }
            if (c === '"' || c === '\'') { inString = true; stringChar = c; continue; }
            if (c === '(') paren++;
            else if (c === ')') paren--;
            else if (c === '[') brk++;
            else if (c === ']') brk--;
            else if (c === '<') ang++;
            else if (c === '>') ang--;
            else if (c === ',' && paren === 0 && brk === 0 && ang === 0) count++;
        }
        return count;
    }
}
