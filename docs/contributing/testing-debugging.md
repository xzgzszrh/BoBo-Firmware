# Test and debug BoBoOS

A board is not required for a host test or a firmware build. From the repository root, run the relevant suites under `test/`. For the CMake host suite (first configure downloads GoogleTest):

```sh
cmake -S test -B build/test
cmake --build build/test
ctest --test-dir build/test --output-on-failure
```

For compiler and static analysis checks, select your [board environment](getting-started.md). To inspect logs on a board you control, use `pio device monitor -b 115200 -p PORT`, substituting its serial port. Monitoring does not require reflashing or erasing the SD card.

In a bug report, include the board, BoBoOS version/build (or commit), reproduction steps, and expected vs actual results. Redact credentials and device identifiers before sharing logs. For file-transfer issues, see [network troubleshooting](../troubleshooting.md); for a security issue, use the [private reporting procedure](../../SECURITY.md).
