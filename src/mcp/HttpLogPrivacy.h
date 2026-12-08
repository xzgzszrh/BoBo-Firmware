#pragma once

namespace mcp {

// Task context, after Arduino/IDF startup. Installs and verifies a persistent,
// tag-scoped policy for bobo_http and declarative MCP's HTTP/TLS stack.
// False means unsupported build or policy failure: do not advertise either
// HTTP_LOG_PRIVACY/MCP_LOG_PRIVACY capability or start a request.
// No cached success: httpStream checks again before passing input to IDF.
// Firmware must not re-enable these tags (or reset "*") during requests.
// This does not sanitize app-authored logs, AI text, crash dumps or packet traces.
bool ensureHttpLogPrivacy();

}  // namespace mcp
