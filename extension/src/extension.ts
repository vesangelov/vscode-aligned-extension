import * as vscode from 'vscode';

import { Analyzer } from './analyzer';
import { DeepAnalyzer } from './deep-analyzer';
import { DiagnosticProvider, setOutputChannel } from './diagnostic-provider';
import { LayoutHoverProvider } from './hover-provider';
import { LayoutCodeLensProvider } from './codelens-provider';
import { LayoutPanel } from './layout-panel';
import { canReorder, hasPositionalInit, planReorder } from './reorder';
import {
    ReorderCodeActionProvider, addPlanToEdit, documentLines
} from './reorder-action-provider';
import { scanWorkspace } from './workspace-scan';

// Recognize any file type a C/C++ developer is likely to edit.
const SUPPORTED_LANGS = new Set([
    'c', 'cpp', 'cuda-cpp', 'objective-c', 'objective-cpp'
]);

const SUPPORTED_SCHEMES = new Set(['file', 'untitled', 'vscode-vfs']);
const SELECTOR: vscode.DocumentSelector =
    [...SUPPORTED_LANGS].map((language) => ({ language }));

let analyzer: Analyzer | undefined;
let diagnosticProvider: DiagnosticProvider | undefined;
let outputChannel: vscode.OutputChannel | undefined;
let statusBarItem: vscode.StatusBarItem | undefined;

function isSupported(doc: vscode.TextDocument): boolean
{
    // Skips read-only copies such as the left side of a git diff.
    return SUPPORTED_LANGS.has(doc.languageId) && SUPPORTED_SCHEMES.has(doc.uri.scheme);
}

function log(msg: string): void
{
    const stamp = new Date().toISOString().slice(11, 19);
    outputChannel?.appendLine(`[${stamp}] ${msg}`);
}

/** Shows the total saving available in the active file. */
function updateStatus(): void
{
    if (!statusBarItem) return;
    const editor = vscode.window.activeTextEditor;
    // Keep the last file's numbers while the layout panel has the focus.
    if (!editor && vscode.window.visibleTextEditors.length > 0) return;
    const doc = editor?.document;
    if (!doc || !isSupported(doc))
    {
        statusBarItem.hide();
        return;
    }
    const wins = (diagnosticProvider?.getLatestResult(doc.uri)?.structs ?? []).filter(canReorder);
    const bytes = wins.reduce((sum, s) => sum + (s.bytes_saved ?? 0), 0);
    statusBarItem.text = wins.length > 0 ? `$(zap) ${bytes} B to save` : '$(zap) struct-align';
    statusBarItem.tooltip = wins.length > 0
        ? `struct-align: ${wins.length} struct(s) can shrink: `
            + wins.map((s) => `${s.name} −${s.bytes_saved} B`).join(', ')
        : 'struct-align: nothing to save in this file';
    statusBarItem.show();
}

/** The active editor's document, or undefined after telling the user why. */
function activeSourceDocument(): vscode.TextDocument | undefined
{
    const doc = vscode.window.activeTextEditor?.document;
    if (doc && isSupported(doc)) return doc;
    void vscode.window.showInformationMessage(
        doc ? `struct-align: not a C/C++ file (language: ${doc.languageId})`
            : 'struct-align: no active editor');
    return undefined;
}

/** Applies the suggested order, or explains why it must be done by hand. */
async function applyReorder(uri: vscode.Uri, line: number, name: string): Promise<void>
{
    const doc = await vscode.workspace.openTextDocument(uri);
    if (!diagnosticProvider?.getCurrentResult(doc)) await diagnosticProvider?.analyze(doc);
    const s = diagnosticProvider?.getCurrentResult(doc)?.structs.find(
        (x) => x.name === name && x.source_location.line === line);
    if (!s || !canReorder(s)) return;

    const lines = documentLines(doc);
    const outcome = planReorder(lines, s);
    if (!outcome.ok)
    {
        const order = s.suggested_order!
            .filter((n) => n !== '__vtable_ptr' && n !== '__base').join(', ');
        const pick = await vscode.window.showInformationMessage(
            `${s.name}: can't reorder automatically because ${outcome.reason}. `
                + `Suggested order: ${order}`,
            'Copy order');
        if (pick) await vscode.env.clipboard.writeText(order);
        return;
    }
    if (hasPositionalInit(lines, s.name))
    {
        const pick = await vscode.window.showWarningMessage(
            `${s.name} seems to be initialized by position in this file. After reordering, `
                + 'those values would go to different members.',
            { modal: true }, 'Reorder anyway');
        if (!pick) return;
    }
    const edit = new vscode.WorkspaceEdit();
    addPlanToEdit(edit, doc, outcome.plan);
    await vscode.workspace.applyEdit(edit);
}

/** Reorders every struct in the file that can be rewritten without risk. */
async function reorderAll(doc: vscode.TextDocument): Promise<void>
{
    await diagnosticProvider?.analyze(doc);
    const structs = (diagnosticProvider?.getCurrentResult(doc)?.structs ?? []).filter(canReorder);
    const lines = documentLines(doc);
    const edit = new vscode.WorkspaceEdit();
    const taken: { from: number; to: number }[] = [];
    let saved = 0;
    for (const s of structs)
    {
        const outcome = planReorder(lines, s);
        if (!outcome.ok || hasPositionalInit(lines, s.name)) continue;
        const { startLine: from, endLine: to } = outcome.plan;
        if (taken.some((r) => from <= r.to && to >= r.from)) continue; // nested struct
        taken.push({ from, to });
        addPlanToEdit(edit, doc, outcome.plan);
        saved += s.bytes_saved ?? 0;
    }
    if (taken.length > 0) await vscode.workspace.applyEdit(edit);
    const skipped = structs.length - taken.length;
    void vscode.window.showInformationMessage(
        `struct-align: reordered ${taken.length} struct(s), saving ${saved} bytes`
        + (skipped > 0 ? `; ${skipped} need manual attention` : ''));
}

/** libclang reads the file from disk, so unsaved edits have to be saved first. */
async function deepAnalyze(doc: vscode.TextDocument): Promise<void>
{
    if (doc.uri.scheme !== 'file')
    {
        void vscode.window.showInformationMessage(
            'struct-align: deep analysis needs a file on disk');
        return;
    }
    if (doc.isDirty)
    {
        const pick = await vscode.window.showInformationMessage(
            'struct-align: deep analysis reads the saved file. Save it now?', 'Save and analyze');
        if (!pick || !(await doc.save())) return;
    }
    await diagnosticProvider?.runDeepAnalysis(doc);
}

export function activate(context: vscode.ExtensionContext): void
{
    outputChannel = vscode.window.createOutputChannel('struct-align');
    context.subscriptions.push(outputChannel);
    setOutputChannel(outputChannel);

    log('activating struct-align extension');
    log(`extension path: ${context.extensionPath}`);

    statusBarItem = vscode.window.createStatusBarItem(
        vscode.StatusBarAlignment.Right, 100);
    statusBarItem.name = 'struct-align';
    statusBarItem.command = 'structAlign.showLayout';
    context.subscriptions.push(statusBarItem);

    analyzer = new Analyzer(context.extensionPath, outputChannel);
    const deepAnalyzer = new DeepAnalyzer(outputChannel);
    diagnosticProvider = new DiagnosticProvider(analyzer, deepAnalyzer);
    context.subscriptions.push({ dispose: () => deepAnalyzer.dispose() });
    context.subscriptions.push(diagnosticProvider.onDidUpdate(updateStatus));
    context.subscriptions.push(vscode.window.onDidChangeActiveTextEditor(updateStatus));

    // Code lens: size summary above each struct.
    context.subscriptions.push(
        vscode.languages.registerCodeLensProvider(
            SELECTOR, new LayoutCodeLensProvider(diagnosticProvider)));

    // Memory layout tab.
    const layoutPanel = new LayoutPanel({
        extensionUri: context.extensionUri,
        diagnostics: diagnosticProvider,
        isSupported,
        reorder: applyReorder,
        reorderAll,
    });
    context.subscriptions.push(
        layoutPanel,
        vscode.commands.registerCommand('structAlign.showLayout',
            async (uri?: vscode.Uri, line?: number) => {
                const doc = uri instanceof vscode.Uri
                    ? await vscode.workspace.openTextDocument(uri)
                    : activeSourceDocument();
                if (!doc) return;
                const editor = vscode.window.activeTextEditor;
                const cursor = editor?.document === doc
                    ? editor.selection.active.line + 1 : undefined;
                if (!diagnosticProvider?.getLatestResult(doc.uri))
                    await diagnosticProvider?.analyze(doc);
                layoutPanel.show(doc, typeof line === 'number' ? line : cursor);
            }));

    // Quick Fix: reorder struct fields.
    const reorderProvider = new ReorderCodeActionProvider(diagnosticProvider);
    context.subscriptions.push(
        vscode.languages.registerCodeActionsProvider(
            SELECTOR,
            reorderProvider,
            ReorderCodeActionProvider.metadata
        )
    );

    // Hover: byte-map of structs and per-field details.
    const hoverProvider = new LayoutHoverProvider(diagnosticProvider);
    context.subscriptions.push(
        vscode.languages.registerHoverProvider(
            SELECTOR,
            hoverProvider
        )
    );

    // On-edit (Variant A real-time): debounced re-analysis on every change.
    context.subscriptions.push(
        vscode.workspace.onDidChangeTextDocument((e) => {
            const cfg = vscode.workspace.getConfiguration('structAlign');
            if (!cfg.get<boolean>('enableRealTime', true)) return;
            if (!isSupported(e.document)) return;
            diagnosticProvider?.scheduleAnalysis(e.document);
        })
    );

    // On open: immediate first pass.
    context.subscriptions.push(
        vscode.workspace.onDidOpenTextDocument((doc) => {
            if (isSupported(doc))
            {
                log(`onDidOpenTextDocument: ${doc.fileName} (${doc.languageId})`);
                diagnosticProvider?.scheduleAnalysis(doc);
            }
        })
    );

    // On close: clear diagnostics for the closed document.
    context.subscriptions.push(
        vscode.workspace.onDidCloseTextDocument((doc) => {
            diagnosticProvider?.clear(doc.uri);
        })
    );

    // On save: trigger deep (libclang) analysis if user has opted in.
    context.subscriptions.push(
        vscode.workspace.onDidSaveTextDocument((doc) => {
            if (!isSupported(doc)) return;
            const cfg = vscode.workspace.getConfiguration('structAlign');
            const mode = cfg.get<string>('deepAnalysis', 'off');
            if (!cfg.get<boolean>('enableRealTime', true))
                diagnosticProvider?.scheduleAnalysis(doc);
            if (mode === 'on-save')
            {
                log(`onDidSaveTextDocument: triggering deep analysis for ${doc.fileName}`);
                void diagnosticProvider?.runDeepAnalysis(doc);
            }
        })
    );

    // Settings affect every number we show.
    context.subscriptions.push(
        vscode.workspace.onDidChangeConfiguration((e) => {
            if (!e.affectsConfiguration('structAlign')) return;
            log('settings changed — re-analyzing open documents');
            for (const doc of vscode.workspace.textDocuments)
                if (isSupported(doc)) void diagnosticProvider?.analyze(doc);
        })
    );

    // Manual deep analysis command (works regardless of `deepAnalysis` mode).
    context.subscriptions.push(
        vscode.commands.registerCommand('structAlign.runDeepAnalysis', async () => {
            const doc = activeSourceDocument();
            if (!doc) return;
            log(`manual deep analysis requested: ${doc.fileName}`);
            await deepAnalyze(doc);
        })
    );

    // Explicit command (works regardless of `enableRealTime`).
    context.subscriptions.push(
        vscode.commands.registerCommand('structAlign.analyzeFile', async () => {
            const doc = activeSourceDocument();
            if (!doc) return;
            log(`manual analyze requested: ${doc.fileName}`);
            await diagnosticProvider?.analyze(doc);
        }),
        vscode.commands.registerCommand('structAlign.applyReorder', applyReorder),
        vscode.commands.registerCommand('structAlign.reorderFile', async () => {
            const doc = activeSourceDocument();
            if (doc) await reorderAll(doc);
        }),
        vscode.commands.registerCommand('structAlign.scanWorkspace', async () => {
            if (analyzer) await scanWorkspace(analyzer, log);
        })
    );

    // Reveal the Output panel.
    context.subscriptions.push(
        vscode.commands.registerCommand('structAlign.showOutput', () => {
            outputChannel?.show(true);
        })
    );

    // Re-apply decorations when an editor becomes visible (tab switch, split).
    context.subscriptions.push(
        vscode.window.onDidChangeVisibleTextEditors((editors) => {
            for (const ed of editors)
            {
                if (isSupported(ed.document))
                    diagnosticProvider?.refreshDecorations(ed);
            }
        })
    );

    // Analyze every editor that was already open at activation.
    log(`scanning ${vscode.workspace.textDocuments.length} open documents at startup`);
    vscode.workspace.textDocuments.forEach((doc) => {
        if (isSupported(doc))
        {
            log(`  → scheduling: ${doc.fileName} (${doc.languageId})`);
            diagnosticProvider?.scheduleAnalysis(doc);
        }
    });

    context.subscriptions.push({
        dispose: () => diagnosticProvider?.dispose()
    });

    updateStatus();
    log('activation complete');
}

export function deactivate(): void
{
    diagnosticProvider?.dispose();
    diagnosticProvider = undefined;
    analyzer = undefined;
    outputChannel?.dispose();
    outputChannel = undefined;
    statusBarItem?.dispose();
    statusBarItem = undefined;
}
