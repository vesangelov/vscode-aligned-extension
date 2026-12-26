import * as vscode from 'vscode';

import { Analyzer } from './analyzer';
import { DeepAnalyzer } from './deep-analyzer';
import { canReorder, isIgnored } from './reorder';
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

// Codes that explain why a number may be missing or wrong. Everything else the
// analyzer reports (METHOD_SKIPPED, IN_FILE_CASCADE_USED, …) is bookkeeping and
// only shown with `structAlign.notes: "all"`.
const IMPORTANT_NOTES = new Set([
    'UNKNOWN_TYPE',
    'ANNOTATION_PARSE_ERROR',
    'INHERITANCE_UNSUPPORTED',
    'INHERITANCE_UNRESOLVABLE',
    'NO_UNIQUE_ADDRESS_DETECTED',
    'COMPILE_DB_MISSING',
    'TIMEOUT',
]);

interface CachedResult
{
    result: AnalysisResult;
    version: number;   // document version the result describes
    deep: boolean;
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
    private readonly latestResults: Map<string, CachedResult> = new Map();

    private readonly updated = new vscode.EventEmitter<void>();
    /** Fires whenever any document's cached result changes. */
    readonly onDidUpdate = this.updated.event;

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
        return this.latestResults.get(uri.toString())?.result;
    }

    /** Like getLatestResult, but only when it describes the text as it is now. */
    getCurrentResult(doc: vscode.TextDocument): AnalysisResult | undefined
    {
        const cached = this.latestResults.get(doc.uri.toString());
        return cached?.version === doc.version ? cached.result : undefined;
    }

    private cancelScheduled(uri: vscode.Uri): void
    {
        const timer = this.debounce.get(uri.toString());
        if (timer) clearTimeout(timer);
        this.debounce.delete(uri.toString());
    }

    scheduleAnalysis(doc: vscode.TextDocument): void
    {
        const key = doc.uri.toString();
        const existing = this.debounce.get(key);
        if (existing) clearTimeout(existing);
        this.debounce.set(key, setTimeout(() => {
            this.debounce.delete(key);
            // A deep result for this exact text is better than ours.
            const cached = this.latestResults.get(key);
            if (cached?.deep && cached.version === doc.version) return;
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
        const cfg = vscode.workspace.getConfiguration('structAlign', doc.uri);
        const version = doc.version;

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
            if (doc.isClosed || doc.version !== version)
            {
                log('  discarded: the document changed meanwhile');
                return;
            }
            // Clang gives up on a missing header but still returns the structs
            // it understood; keep the lightweight result if there are none.
            if (outcome.result.structs.length === 0 && outcome.result.errors.length > 0)
            {
                void vscode.window.showWarningMessage(
                    `struct-align deep analysis: ${outcome.result.errors[0].message}`);
                return;
            }
            this.cancelScheduled(doc.uri);
            this.publish(doc, version, outcome.result, /*deep=*/true);
        }
    }

    async analyze(doc: vscode.TextDocument): Promise<void>
    {
        this.cancelScheduled(doc.uri);
        const version      = doc.version;
        const cfg          = vscode.workspace.getConfiguration('structAlign', doc.uri);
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
            if (doc.isClosed || doc.version !== version) return; // newer run is queued
            this.publish(doc, version, result);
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

    private publish(
        doc: vscode.TextDocument,
        version: number,
        raw: AnalysisResult,
        deep: boolean = false
    ): void
    {
        const uri = doc.uri;
        const cfg = vscode.workspace.getConfiguration('structAlign', uri);
        const sourceLabel = deep ? 'struct-align (libclang)' : 'struct-align';

        const docLines = doc.getText().split(/\r\n|\r|\n/);
        const ignored = new Set(
            raw.structs.filter((s) => isIgnored(docLines, s)).map((s) => s.name));
        const result: AnalysisResult = {
            ...raw,
            structs:  raw.structs.filter((s) => !ignored.has(s.name)),
            warnings: raw.warnings.filter((w) => !w.struct_name || !ignored.has(w.struct_name)),
        };
        this.latestResults.set(uri.toString(), { result, version, deep });

        const lineRange = (line: number): vscode.Range =>
        {
            const l = doc.lineAt(Math.min(Math.max(0, line), doc.lineCount - 1));
            return new vscode.Range(
                l.lineNumber, l.firstNonWhitespaceCharacterIndex,
                l.lineNumber, l.text.trimEnd().length);
        };

        const items: vscode.Diagnostic[] = [];
        const structRanges: vscode.Range[] = [];
        const paddingRanges: vscode.Range[] = [];

        for (const s of result.structs)
        {
            if (!s.source_location) continue;

            const structLine = Math.max(0, s.source_location.line - 1);
            const isOptimizable = canReorder(s);

            if (isOptimizable)
            {
                // ─── Struct-level Warning ─────────────────────────────────
                const range = lineRange(structLine);
                const wastedPct = s.original.padding_percentage.toFixed(1);
                const msg =
                    `💡 ${s.kind} ${s.name}: ${s.bytes_saved} bytes wasted ` +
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
                        const frange = lineRange(f.source_line - 1);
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
        // They describe the analysis, not a problem in the user's code, so they
        // are never shown as warnings; syntax errors are the compiler's job.
        const notes = cfg.get<string>('notes', 'important');
        for (const d of [...result.warnings, ...result.errors])
        {
            if (notes === 'off') break;
            if (notes !== 'all' && !IMPORTANT_NOTES.has(d.code)) continue;
            items.push(this.toVsDiag(d, lineRange((d.location?.line ?? 1) - 1), sourceLabel));
        }

        this.collection.set(uri, items);

        // Save and apply decorations to any visible editors for this URI.
        this.activeDecorations.set(uri.toString(), { structRanges, paddingRanges });
        for (const ed of vscode.window.visibleTextEditors)
        {
            if (ed.document.uri.toString() === uri.toString())
                this.refreshDecorations(ed);
        }
        this.updated.fire();
    }

    private makeStructDecOptions(
        doc: vscode.TextDocument,
        ranges: vscode.Range[]
    ): vscode.DecorationOptions[]
    {
        const result = this.getLatestResult(doc.uri);
        const lens = vscode.workspace.getConfiguration('structAlign', doc.uri)
            .get<boolean>('codeLens', true);
        // The code lens already shows the saving; don't repeat it inline.
        if (!result || lens) return ranges.map((range) => ({ range }));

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

    private toVsDiag(
        d: StructAlignDiagnostic,
        range: vscode.Range,
        source: string
    ): vscode.Diagnostic
    {
        const severity = vscode.DiagnosticSeverity.Information;
        const v = new vscode.Diagnostic(range, `[${d.code}] ${d.message}`, severity);
        v.source = source;
        v.code = d.code;
        return v;
    }

    clear(uri: vscode.Uri): void
    {
        this.cancelScheduled(uri);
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
        this.updated.dispose();
        this.collection.dispose();
        this.structDecoration.dispose();
        this.paddingDecoration.dispose();
    }
}
