#pragma once

// TLS allocations go to PSRAM when internal RAM is short, and mbedTLS
// allocations of 1 KB and up (record buffers, certificates) always do, on
// boards whose prebuilt mbedTLS allocates from internal RAM only (the S3);
// the Plus build already does this through its sdkconfig. Installed at boot
// (main.cpp) and again before opening an mbedTLS connection; installing it
// twice is harmless.
void useExternalTlsMemory();
