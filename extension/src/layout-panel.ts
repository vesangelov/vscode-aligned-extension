import { randomBytes } from 'node:crypto';
import * as path from 'node:path';
import * as vscode from 'vscode';

import type { DiagnosticProvider } from './diagnostic-provider';
import type { StructView, ViewMessage, ViewState } from './layout-view';
import { canReorder, straddlingFields } from './reorder';

export interface LayoutPanelHost
{
    extensionUri: vscode.Uri;
    diagnostics: DiagnosticProvider;
    isSupported(doc: vscode.TextDocument): boolean;
    reorder(uri: vscode.Uri, line: number, name: string): Promise<void>;
    reorderAll(doc: vscode.TextDocument): Promise<void>;
}

/** The "Memory layout" tab. It follows the active C/C++ editor and its cursor. */
export class LayoutPanel implements vscode.Disposable
{
    private panel: vscode.WebviewPanel | undefined;
    private uri: vscode.Uri | undefined;
    private ready = false;
    private wantedLine: number | undefined;
    private readonly subscriptions: vscode.Disposable[] = [];

    constructor(private readonly host: LayoutPanelHost)
    {
        this.subscriptions.push(
            host.diagnostics.onDidUpdate(() => this.post()),
            vscode.window.onDidChangeActiveTextEditor((ed) => this.follow(ed)),
            vscode.window.onDidChangeTextEditorSelection((e) =>
            {
                if (e.textEditor !== vscode.window.activeTextEditor) return;
                // Moves caused by clicks in the panel itself arrive as commands.
                if (e.kind === undefined
                    || e.kind === vscode.TextEditorSelectionChangeKind.Command) return;
                this.follow(e.textEditor);
            }));
    }

    show(doc: vscode.TextDocument, line?: number): void
    {
        this.uri = doc.uri;
        this.wantedLine = line;
        if (this.panel)
        {
            this.panel.reveal(undefined, true);
            this.post();
            return;
        }
        const root = vscode.Uri.joinPath(this.host.extensionUri, 'dist', 'webview');
        const panel = vscode.window.createWebviewPanel(
            'structAlign.layout', 'Memory layout',
            { viewColumn: vscode.ViewColumn.Beside, preserveFocus: true },
            { enableScripts: true, localResourceRoots: [root] });
        panel.iconPath = vscode.Uri.joinPath(this.host.extensionUri, 'icon.png');
        this.panel = panel;
        this.ready = false;
        panel.webview.onDidReceiveMessage((m: ViewMessage) => void this.receive(m));
        panel.onDidDispose(() =>
        {
            this.panel = undefined;
            this.ready = false;
        });
        panel.webview.html = html(panel.webview, root);
    }

    dispose(): void
    {
        this.panel?.dispose();
        for (const s of this.subscriptions) s.dispose();
    }

    private follow(editor: vscode.TextEditor | undefined): void
    {
        // No editor is active while the panel has focus: keep what is shown.
        if (!this.panel || !editor || !this.host.isSupported(editor.document)) return;
        this.uri = editor.document.uri;
        this.wantedLine = editor.selection.active.line + 1;
        this.post();
    }

    private async receive(m: ViewMessage): Promise<void>
    {
        if (m.type === 'ready')
        {
            this.ready = true;
            this.post();
            return;
        }
        const uri = this.uri;
        if (!uri) return;
        if (m.type === 'reorder') return this.host.reorder(uri, m.line, m.name);
        const doc = await vscode.workspace.openTextDocument(uri);
        if (m.type === 'reorderAll') return this.host.reorderAll(doc);

        const line = Math.min(Math.max(m.line - 1, 0), doc.lineCount - 1);
        const open = vscode.window.visibleTextEditors.find(
            (e) => e.document.uri.toString() === uri.toString());
        await vscode.window.showTextDocument(doc, {
            viewColumn: open?.viewColumn ?? vscode.ViewColumn.One,
            selection: new vscode.Range(line, 0, line, 0),
        });
    }

    private post(): void
    {
        if (!this.panel || !this.ready) return;
        const result = this.uri && this.host.diagnostics.getLatestResult(this.uri);
        const cacheLine = vscode.workspace.getConfiguration('structAlign', this.uri)
            .get<number>('cacheLineSize', 64);
        const structs: StructView[] = (result?.structs ?? []).map((analysis) => ({
            analysis,
            canReorder: canReorder(analysis),
            hasBitfields: result!.warnings.some((w) =>
                w.code === 'BITFIELD_DETECTED' && w.struct_name === analysis.name),
            split: cacheLine > 0 ? straddlingFields(analysis, cacheLine) : [],
        }));
        const line = this.wantedLine;
        let selected = -1;
        if (line !== undefined)
        {
            // Innermost wins: nested structs start later than their parent.
            structs.forEach(({ analysis: a }, i) =>
            {
                const from = a.source_location.line;
                if (line < from || line > (a.source_end_line ?? from)) return;
                if (selected < 0
                    || from >= structs[selected].analysis.source_location.line) selected = i;
            });
            if (result) this.wantedLine = undefined;
        }
        const state: ViewState = {
            type: 'state',
            file: result && this.uri ? path.posix.basename(this.uri.path) : null,
            platform: result?.platform ?? '',
            cacheLine,
            structs,
            selected,
        };
        void this.panel.webview.postMessage(state);
    }
}

function html(webview: vscode.Webview, root: vscode.Uri): string
{
    const nonce = randomBytes(16).toString('base64');
    const asset = (name: string): vscode.Uri =>
        webview.asWebviewUri(vscode.Uri.joinPath(root, name));
    return `<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta http-equiv="Content-Security-Policy"
  content="default-src 'none'; style-src ${webview.cspSource}; script-src 'nonce-${nonce}'">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<link rel="stylesheet" href="${asset('main.css')}">
<title>Memory layout</title>
</head>
<body>
<div id="app"></div>
<script nonce="${nonce}" src="${asset('main.js')}"></script>
</body>
</html>`;
}
