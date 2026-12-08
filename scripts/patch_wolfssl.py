from pathlib import Path

Import("env")


PROJECT_DIR = Path(env.subst("$PROJECT_DIR"))
MARKER = "/* CrossPoint wolfSSL compatibility overrides */"
OVERRIDES = f"""

{MARKER}
#undef NO_DH
#ifndef HAVE_FFDHE_2048
#define HAVE_FFDHE_2048
#endif
/* MEMFIX-PORT: 8192 handles up to RSA-4096 keys (the public-CA maximum,
   ISRG Root X1 included) with half the per-bignum heap of 16384: with
   WOLFSSL_SMALL_STACK each fast-math temp is FP_MAX_BITS/8 * 2 bytes on the
   heap, and TLS cert verification allocates dozens at once. */
#undef FP_MAX_BITS
#define FP_MAX_BITS 8192
/* upstream a5340ea6 (#4213): Arduino-wolfSSL always defines DEBUG_WOLFSSL, but the
   trace is only ever turned on in FREEINK_WOLFSSL_DEBUG builds. Drop it otherwise
   so the trace code and strings are not linked (about 39 KB of flash). Set the flag
   for all sources (build_flags), not just SecureNet, to keep the trace. */
#ifndef FREEINK_WOLFSSL_DEBUG
#undef DEBUG_WOLFSSL
#endif
"""


def patch_user_settings(path: Path) -> None:
    text = path.read_text()
    if MARKER in text:
        text = text.split(MARKER, 1)[0].rstrip()
    path.write_text(text + OVERRIDES + "\n")
    print(f"Patched wolfSSL settings: {path.relative_to(PROJECT_DIR)}")


for settings in PROJECT_DIR.glob(".pio/libdeps/*/Arduino-wolfSSL/src/user_settings.h"):
    patch_user_settings(settings)


# Keep the pinned SDK's TLS verification fix reproducible without an SDK commit.
def patch_secure_client(path: Path) -> None:
    text = path.read_text()
    text = text.replace(
        "void SecureClient::setCACert(const char* rootCA) { _rootCA = rootCA; }",
        "void SecureClient::setCACert(const char* rootCA) { _rootCA = rootCA; _insecure = false; }",
    )
    old = """    wolfSSL_CTX_load_verify_buffer(ctx, reinterpret_cast<const unsigned char*>(_rootCA),
                                   strlen(_rootCA), WOLFSSL_FILETYPE_PEM);"""
    new = """    // CrossPoint: fail closed on invalid trust anchors and verify the peer.
    if (wolfSSL_CTX_load_verify_buffer(ctx, reinterpret_cast<const unsigned char*>(_rootCA),
                                     strlen(_rootCA), WOLFSSL_FILETYPE_PEM) != WOLFSSL_SUCCESS) {
      stop();
      return 0;
    }
    wolfSSL_CTX_set_verify(ctx, WOLFSSL_VERIFY_PEER, nullptr);"""
    text = text.replace(old, new)
    marker = "  // CrossPoint: SNI selects a host; it does not authenticate its name."
    if marker not in text:
        text = text.replace("  _ssl = ssl;", """  _ssl = ssl;
  // CrossPoint: SNI selects a host; it does not authenticate its name.
  if (!_insecure && _rootCA && wolfSSL_check_domain_name(ssl, host) != WOLFSSL_SUCCESS) {
    stop();
    return 0;
  }""", 1)
    text = text.replace(
        "    if (wolfSSL_CTX_load_verify_buffer(ctx, reinterpret_cast<const unsigned char*>(_rootCA),\n                                     strlen(_rootCA), WOLFSSL_FILETYPE_PEM) != WOLFSSL_SUCCESS) {",
        "    const int caResult = wolfSSL_CTX_load_verify_buffer(ctx, reinterpret_cast<const unsigned char*>(_rootCA), strlen(_rootCA), WOLFSSL_FILETYPE_PEM);\n    if (caResult != WOLFSSL_SUCCESS) {\n      if (Serial) Serial.printf(\"[SecureClient] CA load failed: %d\\n\", caResult);",
    )
    path.write_text(text)


sdk_client = PROJECT_DIR / "freeink-sdk/libs/network/SecureNet/src/SecureClient.cpp"
if sdk_client.exists():
    patch_secure_client(sdk_client)
