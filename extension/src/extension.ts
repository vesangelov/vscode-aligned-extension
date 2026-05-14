import * as vscode from 'vscode';

import { Analyzer } from './analyzer';
import { DiagnosticProvider } from './diagnostic-provider';
import { LayoutHoverProvider } from './hover-provider';
import { ReorderCodeActionProvider } from './reorder-action-provider';

const SUPPORTED_LANGS = new Set(['c', 'cpp']);

let analyzer: Analyzer | undefined;
let diagnosticProvider: DiagnosticProvider | undefined;

function isSupported(doc: vscode.TextDocument): boolean
{
    return SUPPORTED_LANGS.has(doc.languageId);
}

export function activate(context: vscode.ExtensionContext): void
{
    // eslint-disable-next-line no-console
    console.log('struct-align: activating');

    analyzer = new Analyzer(context.extensionPath);
    diagnosticProvider = new DiagnosticProvider(analyzer);

    // Quick Fix: reorder struct fields.
    const reorderProvider = new ReorderCodeActionProvider(diagnosticProvider);
    context.subscriptions.push(
        vscode.languages.registerCodeActionsProvider(
            [{ language: 'cpp' }, { language: 'c' }],
            reorderProvider,
            ReorderCodeActionProvider.metadata
        )
    );

    // Hover: byte-map of structs and per-field details.
    const hoverProvider = new LayoutHoverProvider(diagnosticProvider);
    context.subscriptions.push(
        vscode.languages.registerHoverProvider(
            [{ language: 'cpp' }, { language: 'c' }],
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
            if (isSupported(doc)) diagnosticProvider?.scheduleAnalysis(doc);
        })
    );

    // On close: clear diagnostics for the closed document.
    context.subscriptions.push(
        vscode.workspace.onDidCloseTextDocument((doc) => {
            diagnosticProvider?.clear(doc.uri);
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
            if (!isSupported(editor.document))
            {
                void vscode.window.showInformationMessage(
                    'struct-align: not a C/C++ file');
                return;
            }
            void diagnosticProvider?.analyze(editor.document);
        })
    );

    // Analyze already-open documents at activation.
    vscode.workspace.textDocuments.forEach((doc) => {
        if (isSupported(doc)) diagnosticProvider?.scheduleAnalysis(doc);
    });

    context.subscriptions.push({
        dispose: () => diagnosticProvider?.dispose()
    });
}

export function deactivate(): void
{
    diagnosticProvider?.dispose();
    diagnosticProvider = undefined;
    analyzer = undefined;
}
