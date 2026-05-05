#pragma once

// Phase 2 deliverable: text + JSON serialization of AnalysisResult.
// See ADR-0003 for the JSON contract and ADR-0010 §"Test fixture format" for
// fixture conventions.
//
// Public entry points (planned):
//   std::string toJson(const core::AnalysisResult& r);
//   std::string toText(const core::AnalysisResult& r);
