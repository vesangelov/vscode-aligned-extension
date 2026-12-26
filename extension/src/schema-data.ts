// AUTO-GENERATED — do not edit by hand.
// Source: docs/schema/struct-align.schema.json
// Regenerate: cd extension && npm run embed-schema
//
// This file is committed; CI verifies it stays in sync with the source.

export const SCHEMA_JSON: Record<string, unknown> = {
    "$schema": "https://json-schema.org/draft/2020-12/schema",
    "$id": "https://github.com/struct-align/struct-align/schemas/output.schema.json",
    "title": "struct-align analysis output",
    "description": "Public on-the-wire shape emitted by `struct-align --json`. Versioned with semver per ADR-0003.",
    "type": "object",
    "required": [
        "schema_version",
        "generator",
        "platform",
        "input",
        "structs",
        "warnings",
        "errors"
    ],
    "additionalProperties": false,
    "properties": {
        "schema_version": {
            "description": "Semver version of THIS schema. Major bump = breaking change.",
            "type": "string",
            "pattern": "^\\d+\\.\\d+\\.\\d+$"
        },
        "generator": {
            "type": "object",
            "required": [
                "name",
                "version",
                "variant"
            ],
            "additionalProperties": false,
            "properties": {
                "name": {
                    "type": "string"
                },
                "version": {
                    "type": "string"
                },
                "variant": {
                    "type": "string",
                    "enum": [
                        "lightweight",
                        "libclang"
                    ]
                }
            }
        },
        "platform": {
            "type": "string",
            "enum": [
                "x86_64-linux",
                "x86_64-windows",
                "x86_32"
            ]
        },
        "input": {
            "type": "object",
            "required": [
                "file",
                "analyzed_at"
            ],
            "additionalProperties": false,
            "properties": {
                "file": {
                    "type": "string"
                },
                "analyzed_at": {
                    "type": "string",
                    "format": "date-time"
                }
            }
        },
        "structs": {
            "type": "array",
            "items": {
                "$ref": "#/$defs/StructAnalysis"
            }
        },
        "warnings": {
            "type": "array",
            "items": {
                "$ref": "#/$defs/Diagnostic"
            }
        },
        "errors": {
            "type": "array",
            "items": {
                "$ref": "#/$defs/Diagnostic"
            }
        }
    },
    "$defs": {
        "SourceLocation": {
            "type": "object",
            "required": [
                "file",
                "line",
                "column"
            ],
            "additionalProperties": false,
            "properties": {
                "file": {
                    "type": "string"
                },
                "line": {
                    "type": "integer",
                    "minimum": 0
                },
                "column": {
                    "type": "integer",
                    "minimum": 0
                }
            }
        },
        "FieldLayout": {
            "type": "object",
            "required": [
                "name",
                "type",
                "kind",
                "size",
                "alignment",
                "offset",
                "padding_before",
                "original_index"
            ],
            "additionalProperties": false,
            "properties": {
                "name": {
                    "type": "string"
                },
                "type": {
                    "type": "string"
                },
                "kind": {
                    "type": "string",
                    "enum": [
                        "primitive",
                        "pointer",
                        "array",
                        "bitfield",
                        "custom-annotated",
                        "custom-stdlib",
                        "custom-cascade",
                        "custom-registry",
                        "vtable",
                        "base"
                    ]
                },
                "size": {
                    "type": "integer",
                    "minimum": 0
                },
                "alignment": {
                    "type": "integer",
                    "minimum": 1
                },
                "offset": {
                    "type": "integer",
                    "minimum": 0
                },
                "padding_before": {
                    "type": "integer",
                    "minimum": 0
                },
                "original_index": {
                    "type": "integer",
                    "minimum": 0
                },
                "source_line": {
                    "type": [
                        "integer",
                        "null"
                    ],
                    "minimum": 0
                },
                "source_end_line": {
                    "description": "Line of the member's terminating `;` (added in 1.1.0).",
                    "type": [
                        "integer",
                        "null"
                    ],
                    "minimum": 0
                }
            }
        },
        "Layout": {
            "type": "object",
            "required": [
                "total_size",
                "total_alignment",
                "total_padding",
                "useful_data_size",
                "padding_percentage",
                "trailing_padding",
                "fields"
            ],
            "additionalProperties": false,
            "properties": {
                "total_size": {
                    "type": "integer",
                    "minimum": 0
                },
                "total_alignment": {
                    "type": "integer",
                    "minimum": 1
                },
                "total_padding": {
                    "type": "integer",
                    "minimum": 0
                },
                "useful_data_size": {
                    "type": "integer",
                    "minimum": 0
                },
                "padding_percentage": {
                    "type": "number",
                    "minimum": 0,
                    "maximum": 100
                },
                "trailing_padding": {
                    "type": "integer",
                    "minimum": 0
                },
                "fields": {
                    "type": "array",
                    "items": {
                        "$ref": "#/$defs/FieldLayout"
                    }
                }
            }
        },
        "StructAnalysis": {
            "type": "object",
            "required": [
                "name",
                "kind",
                "source_location",
                "original",
                "is_already_optimal"
            ],
            "additionalProperties": false,
            "properties": {
                "name": {
                    "type": "string"
                },
                "qualified_name": {
                    "type": [
                        "string",
                        "null"
                    ]
                },
                "kind": {
                    "type": "string",
                    "enum": [
                        "struct",
                        "class",
                        "union"
                    ]
                },
                "source_location": {
                    "$ref": "#/$defs/SourceLocation"
                },
                "original": {
                    "$ref": "#/$defs/Layout"
                },
                "optimized": {
                    "anyOf": [
                        {
                            "$ref": "#/$defs/Layout"
                        },
                        {
                            "type": "null"
                        }
                    ]
                },
                "bytes_saved": {
                    "type": [
                        "integer",
                        "null"
                    ],
                    "minimum": 0
                },
                "is_already_optimal": {
                    "type": "boolean"
                },
                "is_partial": {
                    "description": "The size is incomplete: a member or base could not be modeled (added in 1.1.0).",
                    "type": "boolean"
                },
                "source_end_line": {
                    "description": "Line of the closing brace (added in 1.1.0).",
                    "type": [
                        "integer",
                        "null"
                    ],
                    "minimum": 0
                },
                "suggested_order": {
                    "type": [
                        "array",
                        "null"
                    ],
                    "items": {
                        "type": "string"
                    }
                }
            }
        },
        "Diagnostic": {
            "type": "object",
            "required": [
                "code",
                "severity",
                "message",
                "location"
            ],
            "additionalProperties": false,
            "properties": {
                "code": {
                    "description": "Stable, machine-readable. New codes are additive (ADR-0003).",
                    "type": "string",
                    "enum": [
                        "PARSE_ERROR",
                        "IO_ERROR",
                        "INTERNAL_ERROR",
                        "LIBCLANG_NOT_FOUND",
                        "TIMEOUT",
                        "UNKNOWN_TYPE",
                        "UNSUPPORTED_FEATURE",
                        "BITFIELD_DETECTED",
                        "INHERITANCE_IGNORED",
                        "INHERITANCE_UNRESOLVABLE",
                        "INHERITANCE_UNSUPPORTED",
                        "VIRTUAL_METHOD_DETECTED",
                        "STRUCT_PACKING_ENFORCED",
                        "PRAGMA_PACK_DETECTED",
                        "PACKED_ATTRIBUTE_DETECTED",
                        "TEMPLATE_INSTANCE_REQUIRED",
                        "STDLIB_HEURISTIC",
                        "EMPTY_STRUCT",
                        "ANONYMOUS_STRUCT",
                        "MULTIPLE_DECL_ON_LINE",
                        "COMPILE_DB_MISSING",
                        "ANNOTATION_PARSE_ERROR",
                        "NO_UNIQUE_ADDRESS_DETECTED",
                        "ANNOTATION_OVERRIDE_USED",
                        "REGISTRY_OVERRIDE_USED",
                        "IN_FILE_CASCADE_USED",
                        "STATIC_FIELD_SKIPPED",
                        "METHOD_SKIPPED"
                    ]
                },
                "severity": {
                    "type": "string",
                    "enum": [
                        "info",
                        "warning",
                        "error"
                    ]
                },
                "message": {
                    "type": "string"
                },
                "location": {
                    "$ref": "#/$defs/SourceLocation"
                },
                "struct_name": {
                    "type": [
                        "string",
                        "null"
                    ]
                },
                "field_name": {
                    "type": [
                        "string",
                        "null"
                    ]
                }
            }
        }
    }
};
