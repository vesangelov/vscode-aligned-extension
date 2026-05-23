import * as vscode from 'vscode';

import { Analyzer } from './analyzer';
import { DeepAnalyzer } from './deep-analyzer';
import { DiagnosticProvider, setOutputChannel } from './diagnostic-provider';
import { LayoutHoverProvider } from './hover-provider';
import { ReorderCodeActionProvider } from './reorder-action-provider';

// Recognize any file type a C/C++ developer is likely to edit.
const SUPPORTED_LANGS = new Set([
    'c', 'cpp', 'cuda-cpp', 'objective-c', 'objective-cpp'
]);

let analyzer: Analyzer | undefined;
let diagnosticProvider: DiagnosticProvider | undefined;
let outputChannel: vscode.OutputChannel | undefined;
let statusBarItem: vscode.StatusBarItem | undefined;

function isSupported(doc: vscode.TextDocument): boolean
{
    return SUPPORTED_LANGS.has(doc.languageId);
}

function log(msg: string): void
{
    const stamp = new Date().toISOString().slice(11, 19);
    outputChannel?.appendLine(`[${stamp}] ${msg}`);
}

function setStatus(text: string, tooltip?: string): void
{
    if (!statusBarItem) return;
    statusBarItem.text = text;
    if (tooltip) statusBarItem.tooltip = tooltip;
    statusBarItem.show();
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
    statusBarItem.command = 'structAlign.showOutput';
    context.subscriptions.push(statusBarItem);
    setStatus('$(zap) struct-align', 'struct-align is active. Click for Output.');

    analyzer = new Analyzer(context.extensionPath, outputChannel);
    const deepAnalyzer = new DeepAnalyzer(outputChannel);
    diagnosticProvider = new DiagnosticProvider(analyzer, deepAnalyzer);
    context.subscriptions.push({ dispose: () => deepAnalyzer.dispose() });

    // Quick Fix: reorder struct fields.
    const reorderProvider = new ReorderCodeActionProvider(diagnosticProvider);
    context.subscriptions.push(
        vscode.languages.registerCodeActionsProvider(
            [{ language: 'cpp' }, { language: 'c' },
             { language: 'cuda-cpp' }, { language: 'objective-c' },
             { language: 'objective-cpp' }],
            reorderProvider,
            ReorderCodeActionProvider.metadata
        )
    );

    // Hover: byte-map of structs and per-field details.
    const hoverProvider = new LayoutHoverProvider(diagnosticProvider);
    context.subscriptions.push(
        vscode.languages.registerHoverProvider(
            [{ language: 'cpp' }, { language: 'c' },
             { language: 'cuda-cpp' }, { language: 'objective-c' },
             { language: 'objective-cpp' }],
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
            if (mode === 'on-save')
            {
                log(`onDidSaveTextDocument: triggering deep analysis for ${doc.fileName}`);
                void diagnosticProvider?.runDeepAnalysis(doc);
            }
        })
    );

    // Manual deep analysis command (works regardless of `deepAnalysis` mode).
    context.subscriptions.push(
        vscode.commands.registerCommand('structAlign.runDeepAnalysis', () => {
            const editor = vscode.window.activeTextEditor;
            if (!editor)
            {
                void vscode.window.showInformationMessage(
                    'struct-align: no active editor');
                return;
            }
            if (!isSupported(editor.document))
            {
                void vscode.window.showInformationMessage(
                    'struct-align: not a C/C++ file');
                return;
            }
            log(`manual deep analysis requested: ${editor.document.fileName}`);
            void diagnosticProvider?.runDeepAnalysis(editor.document);
        })
    );

    // Explicit command (works regardless of `enableRealTime`).
    context.subscriptions.push(
        vscode.commands.registerCommand('structAlign.analyzeFile', () => {
            const editor = vscode.window.activeTextEditor;
            if (!editor)
            {
                void vscode.window.showInformationMessage(
                    'struct-align: no active editor');
                return;
            }
            log(`manual analyze requested: ${editor.document.fileName} ` +
                `(languageId=${editor.document.languageId})`);
            if (!isSupported(editor.document))
            {
                void vscode.window.showInformationMessage(
                    `struct-align: not a C/C++ file (languageId=${editor.document.languageId}). ` +
                    `Set languageId via the language indicator in the status bar.`);
                return;
            }
            void diagnosticProvider?.analyze(editor.document);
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

    // Analyze every already-open editor at activation. `onStartupFinished`
    // means VSCode has fully loaded the workspace, so visibleTextEditors and
    // textDocuments are populated.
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
