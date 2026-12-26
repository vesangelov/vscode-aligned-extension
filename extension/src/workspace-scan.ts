import * as path from 'path';
import * as vscode from 'vscode';

import type { Analyzer } from './analyzer';
import { canReorder, isIgnored } from './reorder';
import type { StructAnalysis } from './types';

const SOURCES = '**/*.{c,cc,cpp,cxx,h,hh,hpp,hxx,ipp,inl,cu,cuh}';
const EXCLUDED =
    '**/{node_modules,build,build-*,cmake-build-*,out,dist,third_party,vendor,external,_deps,.git}/**';
const MAX_FILES = 5000;
const MAX_BYTES = 2 * 1024 * 1024;

interface Finding
{
    uri: vscode.Uri;
    struct: StructAnalysis;
}

/**
 * Analyzes every C/C++ file in the workspace with the lightweight analyzer and
 * lists the structs that would shrink, biggest saving first.
 */
export async function scanWorkspace(
    analyzer: Analyzer,
    log: (msg: string) => void
): Promise<void>
{
    if (!vscode.workspace.workspaceFolders?.length)
    {
        void vscode.window.showInformationMessage('struct-align: open a folder first');
        return;
    }

    const findings: Finding[] = [];
    let files = 0;
    let failed = 0;
    const cancelled = await vscode.window.withProgress({
        location: vscode.ProgressLocation.Notification,
        title: 'struct-align: scanning workspace',
        cancellable: true,
    }, async (progress, token) =>
    {
        const uris = await vscode.workspace.findFiles(SOURCES, EXCLUDED, MAX_FILES, token);
        for (const uri of uris)
        {
            if (token.isCancellationRequested) return true;
            progress.report({
                increment: 100 / uris.length,
                message: `${files}/${uris.length}`,
            });
            try
            {
                if ((await vscode.workspace.fs.stat(uri)).size > MAX_BYTES) continue;
                const bytes = await vscode.workspace.fs.readFile(uri);
                const text = Buffer.from(bytes).toString('utf8');
                const cfg = vscode.workspace.getConfiguration('structAlign', uri);
                const result = await analyzer.analyze(
                    text,
                    cfg.get<string>('platform', 'x86_64-linux'),
                    cfg.get<string>('stdlibImpl', 'libstdcxx'),
                    uri.fsPath,
                    cfg.get<number>('paddingThreshold', 5));
                const lines = text.split(/\r\n|\r|\n/);
                for (const s of result.structs)
                    if (canReorder(s) && !isIgnored(lines, s))
                        findings.push({ uri, struct: s });
                ++files;
            }
            catch (e)
            {
                ++failed;
                log(`scan: ${uri.fsPath}: ${e instanceof Error ? e.message : String(e)}`);
            }
        }
        return token.isCancellationRequested;
    });
    if (cancelled) return;

    const suffix = failed > 0 ? ` (${failed} files could not be read — see Output)` : '';
    if (findings.length === 0)
    {
        void vscode.window.showInformationMessage(
            `struct-align: nothing to gain in ${files} files${suffix}`);
        return;
    }
    findings.sort((a, b) => b.struct.bytes_saved! - a.struct.bytes_saved!);
    await present(findings, files, suffix);
}

async function present(findings: Finding[], files: number, suffix: string): Promise<void>
{
    type Item = vscode.QuickPickItem & { finding?: Finding };
    const items: Item[] = [
        { label: '$(markdown) Open as Markdown report' },
        { label: '', kind: vscode.QuickPickItemKind.Separator },
        ...findings.map((f): Item => ({
            label: f.struct.qualified_name ?? f.struct.name,
            description: `saves ${f.struct.bytes_saved} B `
                + `(${f.struct.original.total_size} → ${f.struct.optimized!.total_size})`,
            detail: `${vscode.workspace.asRelativePath(f.uri)}:${f.struct.source_location.line}`,
            finding: f,
        })),
    ];
    const pick = await vscode.window.showQuickPick(items, {
        title: `struct-align: ${findings.length} structs can shrink in ${files} files${suffix}`,
        matchOnDescription: true,
        matchOnDetail: true,
    });
    if (!pick) return;
    if (!pick.finding)
    {
        const doc = await vscode.workspace.openTextDocument({
            language: 'markdown', content: toMarkdown(findings, files) });
        await vscode.window.showTextDocument(doc);
        return;
    }
    const line = pick.finding.struct.source_location.line - 1;
    await vscode.window.showTextDocument(pick.finding.uri, {
        selection: new vscode.Range(line, 0, line, 0) });
}

function toMarkdown(findings: Finding[], files: number): string
{
    const rows = findings.map(({ uri, struct: s }) =>
        `| \`${s.qualified_name ?? s.name}\` | ${s.original.total_size} | `
        + `${s.optimized!.total_size} | ${s.bytes_saved} | `
        + `${vscode.workspace.asRelativePath(uri).split(path.sep).join('/')}`
        + `:${s.source_location.line} |`);
    return [
        '# struct-align report',
        '',
        `${findings.length} structs in ${files} files get smaller by reordering their members.`,
        '',
        '| Struct | Size (B) | Reordered (B) | Saved (B) | Location |',
        '|---|---:|---:|---:|---|',
        ...rows,
        '',
    ].join('\n');
}
