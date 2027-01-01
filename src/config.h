#pragma once

#include <string>

namespace aetherium::config {

// Shared path for Aetherium's flat JSON config:
//   %LOCALAPPDATA%\Aetherium\config.json
std::wstring ConfigPath();

// Reads the whole config file (empty when it does not exist yet).
std::string LoadText();

// Writes the whole config file, creating the parent directory when needed.
bool SaveText(const std::string& text);

// Extracts a flat top-level key value (string/number/bool literal text).
bool FindJsonValue(const std::string& text, const char* key, std::string& value);

// Inserts or replaces a flat top-level key while preserving every other key
// already present in the file. `literal` must already be valid JSON.
void SetFlatValue(std::string& text, const char* key, const std::string& literal);

} // namespace aetherium::config
