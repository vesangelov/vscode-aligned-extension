import { spawn, ChildProcess } from 'child_process';
import * as fs from 'fs';
import * as path from 'path';
import type * as vscode from 'vscode';

import type { AnalysisResult } from './types';

// Deep analysis via libclang — spawns `struct-align-cli --variant=libclang
// --json <file>`. Cancels any in-flight invocation when a new request arrives,
// so the user always sees results from the latest save.
//
// Per-document serialisation: only one libclang subprocess per file at a time
// (a second save while one is running cancels the first).

export interface DeepAnalysisRequest
{
    filePath:              string;
    platform:              string;
    stdlibImpl:            string;
    threshold:             number;
    cliPath:               string;     // empty → auto-detect
    compileCommandsPath:   string;     // empty → libclang walks up
    timeoutSec:            number;
}

export interface DeepAnalysisOutcome
{
    /** Parsed AnalysisResult on success, undefined on failure. */
    result?:    AnalysisResult;
    /** Set when the run was cancelled by a newer request. Not an error. */
    cancelled?: boolean;
    /** Set on any other failure mode (spawn fail, timeout, JSON parse). */
    error?:     string;
    /** Resolved CLI path (useful for diagnostics). */
    cliPathUsed?: string;
}

export class DeepAnalyzer
{
    private inflight = new Map<string, ChildProcess>();

    constructor(private readonly channel?: vscode.OutputChannel) {}

    private log(msg: string): void
    {
        const stamp = new Date().toISOString().slice(11, 19);
        this.channel?.appendLine(`[${stamp}] [deep] ${msg}`);
    }

    /**
     * Try common locations for `struct-align-cli` when the user has not set
     * `structAlign.cliPath`. Returns an absolute path if found, else the bare
     * binary name (relying on PATH resolution by the OS).
     */
    private resolveCli(explicit: string): string
    {
        if (explicit) return explicit;
        const candidates = [
            'struct-align-cli',
            '/usr/local/bin/struct-align-cli',
            '/usr/bin/struct-align-cli',
            path.join(process.env.HOME ?? '', '.local', 'bin', 'struct-align-cli'),
        ];
        for (const c of candidates)
        {
            try
            {
                if (path.isAbsolute(c) && fs.statSync(c).isFile()) return c;
            }
            catch { /* not found, try next */ }
        }
        return 'struct-align-cli';
    }

    async analyze(req: DeepAnalysisRequest): Promise<DeepAnalysisOutcome>
    {
        // Cancel any in-flight run for the same file.
        const prev = this.inflight.get(req.filePath);
        if (prev)
        {
            this.log(`cancelling previous run for ${req.filePath}`);
            prev.kill('SIGTERM');
        }

        const cli = this.resolveCli(req.cliPath);

        const args = [
            '--variant=libclang',
            '--json',
            '--no-config',                      // determinism — config flows from extension
            `--platform=${req.platform}`,
            `--stdlib-impl=${req.stdlibImpl}`,
            `--threshold=${req.threshold}`,
            `--timeout=${req.timeoutSec}`,
        ];
        if (req.compileCommandsPath)
            args.push(`--compile-commands=${req.compileCommandsPath}`);
        args.push(req.filePath);

        this.log(`spawning: ${cli} ${args.join(' ')}`);

        return new Promise<DeepAnalysisOutcome>((resolve) =>
        {
            let proc: ChildProcess;
            try
            {
                proc = spawn(cli, args, { stdio: ['ignore', 'pipe', 'pipe'] });
            }
            catch (e)
            {
                const msg = e instanceof Error ? e.message : String(e);
                this.log(`spawn FAILED: ${msg}`);
                resolve({ error: `spawn failed: ${msg}`, cliPathUsed: cli });
                return;
            }

            this.inflight.set(req.filePath, proc);

            let stdout      = '';
            let stderr      = '';
            let killedByMe  = false;

            // Hard timeout on top of the CLI's own --timeout (in case the
            // subprocess itself wedges or the CLI ignores its own clock).
            const timer = setTimeout(() => {
                if (!proc.killed)
                {
                    killedByMe = true;
                    this.log(`timeout (${req.timeoutSec + 2}s) — killing`);
                    proc.kill('SIGTERM');
                }
            }, (req.timeoutSec + 2) * 1000);

            proc.stdout?.on('data', (d) => { stdout += d.toString(); });
            proc.stderr?.on('data', (d) => { stderr += d.toString(); });

            proc.on('error', (e) => {
                clearTimeout(timer);
                this.inflight.delete(req.filePath);
                this.log(`process error: ${e.message}`);
                resolve({
                    error:       `process error: ${e.message}`,
                    cliPathUsed: cli,
                });
            });

            proc.on('close', (code, signal) => {
                clearTimeout(timer);
                // Only clear the inflight slot if THIS process is still the
                // registered one (otherwise a newer request already replaced it).
                if (this.inflight.get(req.filePath) === proc)
                    this.inflight.delete(req.filePath);

                // SIGTERM by us = cancelled (by newer request) OR timed out.
                if (signal === 'SIGTERM')
                {
                    if (killedByMe)
                    {
                        resolve({
                            error:       `subprocess timed out after ${req.timeoutSec + 2}s`,
                            cliPathUsed: cli,
                        });
                    }
                    else
                    {
                        resolve({ cancelled: true, cliPathUsed: cli });
                    }
                    return;
                }

                // The CLI emits JSON even on exit 1 (errors-as-data, ADR-0007).
                if (!stdout)
                {
                    resolve({
                        error:       `empty stdout (exit ${code})\nstderr: ${stderr}`,
                        cliPathUsed: cli,
                    });
                    return;
                }

                try
                {
                    const parsed = JSON.parse(stdout) as AnalysisResult;
                    this.log(`done (exit ${code}): ${parsed.structs.length} structs, `
                        + `${parsed.warnings.length} warnings, ${parsed.errors.length} errors`);
                    resolve({ result: parsed, cliPathUsed: cli });
                }
                catch (e)
                {
                    const msg = e instanceof Error ? e.message : String(e);
                    resolve({
                        error:       `JSON parse failed: ${msg}\nstdout: ${stdout.slice(0, 200)}`,
                        cliPathUsed: cli,
                    });
                }
            });
        });
    }

    dispose(): void
    {
        for (const [, proc] of this.inflight)
        {
            try { proc.kill('SIGTERM'); } catch { /* already gone */ }
        }
        this.inflight.clear();
    }
}
