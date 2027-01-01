#include "config.h"

#include <windows.h>

#include <fstream>
#include <iterator>

namespace aetherium::config {
namespace {

bool IsSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

} // namespace

std::wstring ConfigPath() {
    wchar_t localAppData[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        std::wstring dir(localAppData);
        dir += L"\\Aetherium";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\config.json";
    }
    wchar_t tempPath[MAX_PATH] = {};
    const DWORD tempLength = GetTempPathW(MAX_PATH, tempPath);
    if (tempLength > 0 && tempLength < MAX_PATH) {
        std::wstring path(tempPath);
        return path + L"Aetherium.json";
    }
    return L"Aetherium.json";
}

std::string LoadText() {
    const std::wstring path = ConfigPath();
    std::ifstream file(path.c_str(), std::ios::binary);
    if (!file.is_open()) {
        return {};
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    return text;
}

bool SaveText(const std::string& text) {
    const std::wstring path = ConfigPath();
    std::ofstream file(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return false;
    }
    file << text;
    file.close();
    return true;
}

bool FindJsonValue(const std::string& text, const char* key, std::string& value) {
    if (key == nullptr) {
        return false;
    }
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = text.find(needle);
    while (pos != std::string::npos) {
        pos += needle.size();
        while (pos < text.size() && IsSpace(text[pos])) {
            ++pos;
        }
        if (pos >= text.size() || text[pos] != ':') {
            pos = text.find(needle, pos);
            continue;
        }
        ++pos;
        while (pos < text.size() && IsSpace(text[pos])) {
            ++pos;
        }
        const size_t start = pos;
        while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != '\n' &&
               text[pos] != '\r') {
            ++pos;
        }
        size_t end = pos;
        while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t')) {
            --end;
        }
        if (end > start) {
            value = text.substr(start, end - start);
            // Strip optional surrounding quotes so callers can compare either
            // bare values ("true", "0.45") or quoted strings.
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
                value = value.substr(1, value.size() - 2);
            }
            return true;
        }
        pos = text.find(needle, pos);
    }
    return false;
}

void SetFlatValue(std::string& text, const char* key, const std::string& literal) {
    if (key == nullptr) {
        return;
    }
    if (text.find('{') == std::string::npos || text.rfind('}') == std::string::npos) {
        text = "{\n}\n";
    }

    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = text.find(needle);
    while (pos != std::string::npos) {
        size_t colon = pos + needle.size();
        while (colon < text.size() && IsSpace(text[colon])) {
            ++colon;
        }
        if (colon < text.size() && text[colon] == ':') {
            ++colon;
            while (colon < text.size() && IsSpace(text[colon])) {
                ++colon;
            }
            const size_t start = colon;
            while (colon < text.size() && text[colon] != ',' && text[colon] != '}' && text[colon] != '\n' &&
                   text[colon] != '\r') {
                ++colon;
            }
            size_t end = colon;
            while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t')) {
                --end;
            }
            text.replace(start, end - start, literal);
            return;
        }
        pos = text.find(needle, pos + 1);
    }

    const size_t close = text.rfind('}');
    if (close == std::string::npos) {
        return;
    }
    const size_t open = text.find('{');
    bool hasEntries = false;
    if (open != std::string::npos && open < close) {
        hasEntries = text.find(':', open + 1) < close;
    }
    std::string insertion;
    if (hasEntries) {
        insertion = ",\n  \"";
    } else {
        insertion = "\n  \"";
    }
    insertion += key;
    insertion += "\": ";
    insertion += literal;
    insertion += "\n";
    text.insert(close, insertion);
}

} // namespace aetherium::config
