# elf_loader (vendored)

Espressif's ELF loader from
[esp-iot-solution `components/elf_loader`](https://github.com/espressif/esp-iot-solution/tree/master/components/elf_loader),
version 1.3.5, commit `4962410c80a51cd5822da1d8d2041eb4285265f1`. Apache-2.0 (`LICENSE`).

Copied unchanged: `include/esp_elf.h`, `include/private/{elf_platform,elf_symbol,elf_types}.h`,
`src/esp_elf.c`, `src/esp_elf_adapter.c`, `src/arch/esp_elf_{xtensa,riscv}.c`.

Not copied: the shared-object support (`dlso/`), the ESP32-S2 MMU port, and
`esp_elf_symbol.c` with its libc/IDF symbol tables. The firmware defines
`elf_find_sym_default` itself and exports only the BoBo host API
(`src/apps/ElfHostApi.cpp`).

BoBo files: `library.json`, `include/elf_loader_config.h` (the Kconfig values),
`src/esp_elf_arch.c` (picks the relocation source for the CPU).
