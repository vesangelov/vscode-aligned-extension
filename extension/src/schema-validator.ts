import Ajv2020 from 'ajv/dist/2020';
import addFormats from 'ajv-formats';

import { SCHEMA_JSON } from './schema-data';

// JSON Schema runtime validation of the WASM module's output — ADR-0003
// §"How the VSCode extension obtains the schema". Off by default in
// production; controlled by `structAlign.devSchemaValidation`. The schema
// itself is embedded at build time from docs/schema/struct-align.schema.json.

const ajv = new Ajv2020({
    strict: false,        // accept the few unknown keywords we may add later
    allErrors: true,      // collect every validation error per call
});
addFormats(ajv);

// Compile once at module load — ~1 ms; reused across every analysis.
const compiledValidator = ajv.compile(SCHEMA_JSON);

export interface ValidationResult
{
    valid: boolean;
    errors: string[];
}

/**
 * Validate the parsed AnalysisResult against the embedded schema.
 * Returns the validation outcome; never throws. Suitable for being called
 * on every analysis when devSchemaValidation is enabled.
 */
export function validate(data: unknown): ValidationResult
{
    const ok = compiledValidator(data) as boolean;
    if (ok) return { valid: true, errors: [] };

    const errs = compiledValidator.errors ?? [];
    const messages = errs.map((e) =>
    {
        const where = e.instancePath || '<root>';
        const detail = e.message ?? 'invalid';
        return `${where}: ${detail}`;
    });
    return { valid: false, errors: messages };
}
