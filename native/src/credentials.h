#pragma once

#include <string>

// Persist CalDAV password in the Windows Credential Manager (per-user, encrypted by OS).
// Never writes the password to settings.ini.

std::wstring CredentialTarget(const std::wstring& serverUrl, const std::wstring& username);

bool SaveStoredPassword(const std::wstring& serverUrl, const std::wstring& username,
                        const std::wstring& password);
bool LoadStoredPassword(const std::wstring& serverUrl, const std::wstring& username,
                        std::wstring& passwordOut);
void DeleteStoredPassword(const std::wstring& serverUrl, const std::wstring& username);
