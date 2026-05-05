#pragma once

#include <vector>

#include "core/diagnostic.hpp"

namespace core
{

// Phase 2 will populate StructAnalysis with the JSON-mirroring shape from
// ADR-0003 (name, qualified_name, kind, source_location, original/optimized
// layouts, bytes_saved, ...). For Phase 1 it is an empty placeholder so
// AnalysisResult compiles and downstream code can take it by value.
struct StructAnalysis
{
};

// Universal result type — ADR-0007 "errors are data".
//
// Convention: errors.empty() is the success predicate. Functions returning
// AnalysisResult never throw on user input; all failure modes appear here.
struct AnalysisResult
{
    std::vector<StructAnalysis> structs;
    std::vector<Diagnostic>     warnings;
    std::vector<Diagnostic>     errors;
};

} // namespace core
