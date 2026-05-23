import * as vscode from 'vscode';

import { Analyzer } from './analyzer';
import { DeepAnalyzer } from './deep-analyzer';
import type { AnalysisResult, Diagnostic as StructAlignDiagnostic } from './types';

let outputChannel: vscode.OutputChannel | undefined;

/** Wire the shared Output channel; called by extension.ts at activation. */
export function setOutputChannel(channel: vscode.OutputChannel): void
{
    outputChannel = channel;
}

function log(msg: string): void
{
    const stamp = new Date().toISOString().slice(11, 19);
    outputChannel?.appendLine(`[${stamp}] [diag] ${msg}`);
}

/**
 * Translates struct-align AnalysisResult into VSCode diagnostics +
 * editor decorations.
 *
 * Three visual signals are produced:
 *   1. **Yellow squiggly** under the `struct Foo {` line summarizing savings
 *      (Warning severity → catches attention without being an error).
 *   2. **Per-field Information diagnostics** on every field that has padding
 *      before it ("4 bytes wasted before this field").
 *   3. **Yellow background decoration** on the struct line for at-a-glance
 *      scanning even when Problems panel is closed.
 */
export class DiagnosticProvider
{
    private readonly collection: vscode.DiagnosticCollection;
    private debounce: Map<string, NodeJS.Timeout> = new Map();

    // Per-URI cache of the latest AnalysisResult. ReorderCodeActionProvider
    // and LayoutHoverProvider read this without re-running the analyzer.
    private readonly latestResults: Map<string, AnalysisResult> = new Map();

    // Decoration types (created once, reused across all documents).
    private readonly structDecoration: vscode.TextEditorDecorationType;
    private readonly paddingDecoration: vscode.TextEditorDecorationType;

    // Per-URI active decoration ranges (so we can re-apply on editor changes).
    private readonly activeDecorations: Map<string, {
        structRanges: vscode.Range[];
        paddingRanges: vscode.Range[];
    }> = new Map();

    constructor(
        private readonly analyzer: Analyzer,
        private readonly deepAnalyzer?: DeepAnalyzer
    )
    {
        this.collection = vscode.languages.createDiagnosticCollection('struct-align');

        // Struct-level marker — yellow gutter icon + faint highlight on the
        // declaration line. Theme-aware via colour IDs.
        this.structDecoration = vscode.window.createTextEditorDecorationType({
            backgroundColor: new vscode.ThemeColor('editorWarning.background'),
            isWholeLine: true,
            overviewRulerColor: new vscode.ThemeColor('editorWarning.foreground'),
            overviewRulerLane: vscode.OverviewRulerLane.Right,
            after: {
                color: new vscode.ThemeColor('editorWarning.foreground'),
                margin: '0 0 0 2em',
            },
        });

        // Field-level marker — dotted underline for fields that have padding
        // before them; emphasizes WHERE the waste is.
        this.paddingDecoration = vscode.window.createTextEditorDecorationType({
            textDecoration: 'underline wavy var(--vscode-editorWarning-foreground) 1px',
            overviewRulerColor: new vscode.ThemeColor('editorWarning.foreground'),
            overviewRulerLane: vscode.OverviewRulerLane.Left,
        });
    }

    getLatestResult(uri: vscode.Uri): AnalysisResult | undefined
    {
        return this.latestResults.get(uri.toString());
    }

    scheduleAnalysis(doc: vscode.TextDocument): void
    {
        const key = doc.uri.toString();
        const existing = this.debounce.get(key);
        if (existing) clearTimeout(existing);
        this.debounce.set(key, setTimeout(() => {
            this.debounce.delete(key);
            void this.analyze(doc);
        }, 150));
    }

    /**
     * Trigger Variant B (libclang) analysis via subprocess. When successful,
     * the result REPLACES Variant A diagnostics for this document (libclang
     * is authoritative — no STDLIB_HEURISTIC noise, no UNKNOWN_TYPE for
     * in-workspace types). On failure, Variant A's prior results stand and
     * a notification is shown.
     */
    async runDeepAnalysis(doc: vscode.TextDocument): Promise<void>
    {
        if (!this.deepAnalyzer)
        {
            log('deep analysis requested but no DeepAnalyzer instance');
            return;
        }
        const cfg = vscode.workspace.getConfiguration('structAlign');

        log(`runDeepAnalysis: ${doc.fileName}`);
        const outcome = await this.deepAnalyzer.analyze({
            filePath:            doc.fileName,
            platform:            cfg.get<string>('platform',   'x86_64-linux'),
            stdlibImpl:          cfg.get<string>('stdlibImpl', 'libstdcxx'),
            threshold:           cfg.get<number>('paddingThreshold', 5),
            cliPath:             cfg.get<string>('cliPath', '') ?? '',
            compileCommandsPath: cfg.get<string>('compileCommandsPath', '') ?? '',
            timeoutSec:          cfg.get<number>('deepAnalysisTimeoutSec', 5),
        });

        if (outcome.cancelled)
        {
            log('  cancelled by newer request');
            return;
        }
        if (outcome.error)
        {
            log(`  ERROR: ${outcome.error}`);
            void vscode.window.showWarningMessage(
                `struct-align deep analysis failed: ${outcome.error.split('\n')[0]}`);
            return;
        }
        if (outcome.result)
        {
            log(`  OK: ${outcome.result.structs.length} structs from libclang`);
            this.publish(doc.uri, outcome.result, /*deep=*/true);
        }
    }

    async analyze(doc: vscode.TextDocument): Promise<void>
    {
        const cfg          = vscode.workspace.getConfiguration('structAlign');
        const platform     = cfg.get<string>('platform',   'x86_64-linux');
        const stdlibImpl   = cfg.get<string>('stdlibImpl', 'libstdcxx');
        const threshold    = cfg.get<number>('paddingThreshold', 5);
        const devValidate  = cfg.get<boolean>('devSchemaValidation', false);

        try
        {
            log(`analyze: ${doc.fileName} (platform=${platform}, stdlib=${stdlibImpl})`);
            const result = await this.analyzer.analyze(
                doc.getText(), platform, stdlibImpl, doc.fileName, threshold,
                devValidate);
            log(`  → ${result.structs.length} structs, ` +
                `${result.warnings.length} warnings, ${result.errors.length} errors`);
            this.publish(doc.uri, result);
        }
        catch (e)
        {
            log(`analyze FAILED: ${e instanceof Error ? e.message : String(e)}`);
            // eslint-disable-next-line no-console
            console.error('struct-align: analysis failed:', e);
        }
    }

    /** Re-apply decorations when an editor for this URI becomes visible. */
    refreshDecorations(editor: vscode.TextEditor): void
    {
        const dec = this.activeDecorations.get(editor.document.uri.toString());
        if (!dec)
        {
            editor.setDecorations(this.structDecoration, []);
            editor.setDecorations(this.paddingDecoration, []);
            return;
        }
        editor.setDecorations(this.structDecoration, this.makeStructDecOptions(
            editor.document, dec.structRanges));
        editor.setDecorations(this.paddingDecoration, dec.paddingRanges);
    }

    private publish(uri: vscode.Uri, result: AnalysisResult, deep: boolean = false): void
    {
        const sourceLabel = deep ? 'struct-align (libclang)' : 'struct-align';
        this.latestResults.set(uri.toString(), result);

        const items: vscode.Diagnostic[] = [];
        const structRanges: vscode.Range[] = [];
        const paddingRanges: vscode.Range[] = [];

        for (const s of result.structs)
        {
            if (!s.source_location) continue;

            const structLine = Math.max(0, s.source_location.line - 1);
            const isOptimizable =
                s.bytes_saved !== null
                && s.bytes_saved !== undefined
                && s.bytes_saved > 0
                && s.optimized !== null;

            if (isOptimizable)
            {
                // ─── Struct-level Warning ─────────────────────────────────
                const range = new vscode.Range(structLine, 0, structLine, Number.MAX_SAFE_INTEGER);
                const wastedPct = s.original.padding_percentage.toFixed(1);
                const msg =
                    `💡 struct ${s.name}: ${s.bytes_saved} bytes wasted ` +
                    `(${s.original.total_padding}B padding, ${wastedPct}%). ` +
                    `Reorder → ${s.optimized!.total_size}B. Press Ctrl+. to apply.`;
                const diag = new vscode.Diagnostic(
                    range, msg, vscode.DiagnosticSeverity.Warning);
                diag.source = sourceLabel;
                diag.code = 'OPTIMIZATION_AVAILABLE';
                items.push(diag);

                structRanges.push(range);

                // ─── Per-field Information for wasted padding ─────────────
                for (const f of s.original.fields)
                {
                    if (f.padding_before > 0 && f.source_line)
                    {
                        const fline = Math.max(0, f.source_line - 1);
                        const frange = new vscode.Range(fline, 0, fline, Number.MAX_SAFE_INTEGER);
                        const fmsg =
                            `⚠ ${f.padding_before} byte${f.padding_before === 1 ? '' : 's'} ` +
                            `wasted before \`${f.name}\` ` +
                            `(align to ${f.alignment}-byte boundary)`;
                        const fdiag = new vscode.Diagnostic(
                            frange, fmsg, vscode.DiagnosticSeverity.Information);
                        fdiag.source = sourceLabel;
                        fdiag.code = 'PADDING_BEFORE_FIELD';
                        items.push(fdiag);

                        paddingRanges.push(frange);
                    }
                }
            }
        }

        // Pass-through warnings + errors from the analyzer (BITFIELD_DETECTED etc.).
        for (const d of [...result.warnings, ...result.errors])
        {
            items.push(this.toVsDiag(d, sourceLabel));
        }

        this.collection.set(uri, items);

        // Save and apply decorations to any visible editors for this URI.
        this.activeDecorations.set(uri.toString(), { structRanges, paddingRanges });
        for (const ed of vscode.window.visibleTextEditors)
        {
            if (ed.document.uri.toString() === uri.toString())
                this.refreshDecorations(ed);
        }
    }

    private makeStructDecOptions(
        doc: vscode.TextDocument,
        ranges: vscode.Range[]
    ): vscode.DecorationOptions[]
    {
        const result = this.latestResults.get(doc.uri.toString());
        if (!result) return ranges.map((range) => ({ range }));

        return ranges.map((range) =>
        {
            const struct = result.structs.find((s) =>
                s.source_location.line - 1 === range.start.line
                && s.bytes_saved !== null
                && s.bytes_saved !== undefined
                && s.bytes_saved > 0);
            const contentText = struct
                ? `   ⚡ saves ${struct.bytes_saved}B → ${struct.optimized?.total_size}B`
                : '';
            return {
                range,
                renderOptions: contentText
                    ? { after: { contentText } }
                    : undefined,
            };
        });
    }

    private toVsDiag(d: StructAlignDiagnostic, source: string = 'struct-align'): vscode.Diagnostic
    {
        const line = Math.max(0, (d.location?.line ?? 1) - 1);
        const range = new vscode.Range(line, 0, line, Number.MAX_SAFE_INTEGER);
        const severity =
            d.severity === 'error'   ? vscode.DiagnosticSeverity.Error
          : d.severity === 'warning' ? vscode.DiagnosticSeverity.Warning
          : vscode.DiagnosticSeverity.Information;
        const v = new vscode.Diagnostic(range, `[${d.code}] ${d.message}`, severity);
        v.source = source;
        v.code = d.code;
        return v;
    }

    clear(uri: vscode.Uri): void
    {
        this.collection.delete(uri);
        this.latestResults.delete(uri.toString());
        this.activeDecorations.delete(uri.toString());
        for (const ed of vscode.window.visibleTextEditors)
        {
            if (ed.document.uri.toString() === uri.toString())
            {
                ed.setDecorations(this.structDecoration, []);
                ed.setDecorations(this.paddingDecoration, []);
            }
        }
    }

    dispose(): void
    {
        for (const t of this.debounce.values()) clearTimeout(t);
        this.debounce.clear();
        this.latestResults.clear();
        this.activeDecorations.clear();
        this.collection.dispose();
        this.structDecoration.dispose();
        this.paddingDecoration.dispose();
    }
}
