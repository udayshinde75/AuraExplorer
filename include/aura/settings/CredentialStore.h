#pragma once

#include <optional>
#include <string>

namespace aura::credentials {

/// The operating system's credential store: Keychain on macOS, the Secret Service on Linux.
/// The value is only ever handed to the backend process. It is not logged, shown or written elsewhere.
bool available();
std::optional<std::string> load(const std::string& account);
bool save(const std::string& account, const std::string& secret);
bool remove(const std::string& account);

inline constexpr const char* kOpenAiAccount = "openai-api-key";

}  // namespace aura::credentials
