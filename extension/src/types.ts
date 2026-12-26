// On-the-wire types matching docs/schema/struct-align.schema.json (ADR-0003).
// These are the shapes returned by the WASM module's analyzeSource() after
// JSON.parse. Keep in lockstep with the schema.

export interface SourceLocation
{
    file: string;
    line: number;
    column: number;
}

export type Severity = 'info' | 'warning' | 'error';

export interface Diagnostic
{
    code: string;
    severity: Severity;
    message: string;
    location: SourceLocation;
    struct_name?: string | null;
    field_name?: string | null;
}

export interface FieldLayout
{
    name: string;
    type: string;
    kind: string;
    size: number;
    alignment: number;
    offset: number;
    padding_before: number;
    original_index: number;
    source_line: number | null;
    /** Line of the terminating `;` (schema 1.1.0). */
    source_end_line?: number | null;
}

export interface Layout
{
    total_size: number;
    total_alignment: number;
    total_padding: number;
    useful_data_size: number;
    padding_percentage: number;
    trailing_padding: number;
    fields: FieldLayout[];
}

export interface StructAnalysis
{
    name: string;
    qualified_name: string | null;
    kind: 'struct' | 'class' | 'union';
    source_location: SourceLocation;
    original: Layout;
    optimized: Layout | null;
    bytes_saved: number | null;
    is_already_optimal: boolean;
    /** Some member or base could not be sized; numbers are incomplete (1.1.0). */
    is_partial?: boolean;
    /** Line of the closing brace (1.1.0). */
    source_end_line?: number | null;
    suggested_order: string[] | null;
}

export interface AnalysisResult
{
    schema_version: string;
    generator: {
        name: string;
        version: string;
        variant: 'lightweight' | 'libclang';
    };
    platform: 'x86_64-linux' | 'x86_64-windows' | 'x86_32';
    input: {
        file: string;
        analyzed_at: string;
    };
    structs: StructAnalysis[];
    warnings: Diagnostic[];
    errors: Diagnostic[];
}
