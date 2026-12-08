// Relocations of this build's CPU: one of the upstream arch sources.
#if CONFIG_IDF_TARGET_ARCH_XTENSA
#include "arch/esp_elf_xtensa.c"
#elif CONFIG_IDF_TARGET_ARCH_RISCV
#include "arch/esp_elf_riscv.c"
#else
#error "unsupported CPU architecture for ELF apps"
#endif
