import * as vscode from 'vscode';

import { Analyzer } from './analyzer';
import type { AnalysisResult, Diagnostic as StructAlignDiagnostic } from './types';

/**
 * Translates struct-align AnalysisResult into VSCode diagnostics. Two
 * categories are produced:
 *   1. Per-struct Hint diagnostics that summarize potential savings
 *      ("struct Order: 8 bytes wasted, suggest reorder").
 *   2. Per-warning/error diagnostics emitted by the analyzer itself
 *      (ADR-0003 diagnostic codes — BITFIELD_DETECTED, UNKNOWN_TYPE, ...).
 */
export class DiagnosticProvider
{
    private readonly collection: vscode.DiagnosticCollection;
    private debounce: Map<string, NodeJS.Timeout> = new Map();

    // Cache of the most recent AnalysisResult per document URI. The
    // ReorderCodeActionProvider reads this to compute the reorder edit
    // for the struct under the cursor without re-running the analyzer.
    private readonly latestResults: Map<string, AnalysisResult> = new Map();

    constructor(private readonly analyzer: Analyzer)
    {
        this.collection = vscode.languages.createDiagnosticCollection('struct-align');
    }

    /** Returns the most recent AnalysisResult for `uri`, or undefined. */
    getLatestResult(uri: vscode.Uri): AnalysisResult | undefined
    {
        return this.latestResults.get(uri.toString());
    }

    /**
     * Schedule analysis for the document; debounces to avoid running on every
     * keystroke (real-time mode still runs frequently but coalesces bursts).
     */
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

    async analyze(doc: vscode.TextDocument): Promise<void>
    {
        const cfg          = vscode.workspace.getConfiguration('structAlign');
        const platform     = cfg.get<string>('platform',   'x86_64-linux');
        const stdlibImpl   = cfg.get<string>('stdlibImpl', 'libstdcxx');
        const threshold    = cfg.get<number>('paddingThreshold', 5);
        const devValidate  = cfg.get<boolean>('devSchemaValidation', false);

        try
        {
            const result = await this.analyzer.analyze(
                doc.getText(), platform, stdlibImpl, doc.fileName, threshold,
                devValidate);
            this.publish(doc.uri, result);
        }
        catch (e)
        {
            // Fail-soft: log and clear diagnostics rather than crash the host.
            // eslint-disable-next-line no-console
            console.error('struct-align: analysis failed:', e);
        }
    }

    private publish(uri: vscode.Uri, result: AnalysisResult): void
    {
        this.latestResults.set(uri.toString(), result);
        const items: vscode.Diagnostic[] = [];

        // Per-struct hints — surface optimization opportunities inline.
        for (const s of result.structs)
        {
            if (s.bytes_saved && s.bytes_saved > 0 && s.optimized && s.source_location)
            {
                const line = Math.max(0, s.source_location.line - 1);
                const range = new vscode.Range(line, 0, line, Number.MAX_SAFE_INTEGER);
                const msg =
                    `struct ${s.name}: ${s.bytes_saved} bytes saveable ` +
                    `(${s.original.total_size}B → ${s.optimized.total_size}B if reordered)`;
                const d = new vscode.Diagnostic(range, msg, vscode.DiagnosticSeverity.Hint);
                d.source = 'struct-align';
                d.code = 'OPTIMIZATION_AVAILABLE';
                items.push(d);
            }
        }

        // Pass-through warnings + errors from the analyzer.
        for (const d of [...result.warnings, ...result.errors])
        {
            items.push(this.toVsDiag(d));
        }

        this.collection.set(uri, items);
    }

    private toVsDiag(d: StructAlignDiagnostic): vscode.Diagnostic
    {
        const line = Math.max(0, (d.location?.line ?? 1) - 1);
        const range = new vscode.Range(line, 0, line, Number.MAX_SAFE_INTEGER);
        const severity =
            d.severity === 'error'   ? vscode.DiagnosticSeverity.Error
          : d.severity === 'warning' ? vscode.DiagnosticSeverity.Warning
          : vscode.DiagnosticSeverity.Information;
        const v = new vscode.Diagnostic(range, `[${d.code}] ${d.message}`, severity);
        v.source = 'struct-align';
        v.code = d.code;
        return v;
    }

    clear(uri: vscode.Uri): void
    {
        this.collection.delete(uri);
        this.latestResults.delete(uri.toString());
    }

    dispose(): void
    {
        for (const t of this.debounce.values()) clearTimeout(t);
        this.debounce.clear();
        this.latestResults.clear();
        this.collection.dispose();
    }
}
