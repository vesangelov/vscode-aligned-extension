import * as fs from 'node:fs';
import * as path from 'node:path';

import { Analyzer } from '../src/analyzer';
import type { AnalysisResult, StructAnalysis } from '../src/types';

export const EXTENSION_ROOT = path.resolve(__dirname, '..');
export const HAS_WASM = fs.existsSync(path.join(EXTENSION_ROOT, 'wasm', 'struct_align.js'));

const analyzer = new Analyzer(EXTENSION_ROOT);

export function analyze(source: string, filename = 'test.cpp'): Promise<AnalysisResult>
{
    return analyzer.analyze(source, 'x86_64-linux', 'libstdcxx', filename, 0);
}

export async function analyzeOne(source: string, name: string): Promise<StructAnalysis>
{
    const s = (await analyze(source)).structs.find((x) => x.name === name);
    if (!s) throw new Error(`struct ${name} not found`);
    return s;
}
