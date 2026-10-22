#include "credentials.h"

#include <windows.h>
#include <wincred.h>
#include <vector>

#pragma comment(lib, "advapi32.lib")

namespace {

constexpr wchar_t kPrefix[] = L"ClienteCalDAV/";

}  // namespace

std::wstring CredentialTarget(const std::wstring& serverUrl, const std::wstring& username) {
  // TargetName identifies the vault entry. Keep it stable and reasonably short.
  std::wstring target = kPrefix;
  target += username.empty() ? L"_" : username;
  target += L"@";
  if (!serverUrl.empty()) {
    target += serverUrl;
  } else {
    target += L"_";
  }
  // CRED_MAX_DOMAIN_TARGET_NAME_LENGTH is 337; stay under that for safety.
  if (target.size() > 320) target.resize(320);
  return target;
}

bool SaveStoredPassword(const std::wstring& serverUrl, const std::wstring& username,
                        const std::wstring& password) {
  if (username.empty()) return false;
  if (password.empty()) {
    DeleteStoredPassword(serverUrl, username);
    return true;
  }

  const std::wstring target = CredentialTarget(serverUrl, username);
  std::vector<wchar_t> blob(password.begin(), password.end());

  CREDENTIALW cred{};
  cred.Type = CRED_TYPE_GENERIC;
  cred.TargetName = const_cast<LPWSTR>(target.c_str());
  cred.UserName = const_cast<LPWSTR>(username.c_str());
  cred.CredentialBlobSize = static_cast<DWORD>(blob.size() * sizeof(wchar_t));
  cred.CredentialBlob = reinterpret_cast<LPBYTE>(blob.data());
  cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
  cred.Comment = const_cast<LPWSTR>(L"Contraseña CalDAV (Cliente CalDAV)");

  const BOOL ok = CredWriteW(&cred, 0);
  SecureZeroMemory(blob.data(), blob.size() * sizeof(wchar_t));
  return ok != FALSE;
}

bool LoadStoredPassword(const std::wstring& serverUrl, const std::wstring& username,
                        std::wstring& passwordOut) {
  passwordOut.clear();
  if (username.empty()) return false;

  const std::wstring target = CredentialTarget(serverUrl, username);
  PCREDENTIALW cred = nullptr;
  if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred) || !cred) {
    return false;
  }

  if (cred->CredentialBlob && cred->CredentialBlobSize > 0) {
    const size_t nchars = cred->CredentialBlobSize / sizeof(wchar_t);
    passwordOut.assign(reinterpret_cast<wchar_t*>(cred->CredentialBlob), nchars);
  }
  CredFree(cred);
  return !passwordOut.empty();
}

void DeleteStoredPassword(const std::wstring& serverUrl, const std::wstring& username) {
  if (username.empty()) return;
  const std::wstring target = CredentialTarget(serverUrl, username);
  CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0);
}
