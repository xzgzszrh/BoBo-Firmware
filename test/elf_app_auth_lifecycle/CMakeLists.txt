cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(elf_app_auth_lifecycle_tests LANGUAGES CXX)
  enable_testing()
endif()

get_filename_component(ELF_AUTH_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
option(ELF_APP_AUTH_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
add_executable(elf_app_auth_lifecycle_test
  test.cpp
  "${ELF_AUTH_ROOT}/src/activities/apps/ElfAppActivity.cpp"
)
target_compile_features(elf_app_auth_lifecycle_test PRIVATE cxx_std_20)
target_include_directories(elf_app_auth_lifecycle_test PRIVATE
  stubs
  "${ELF_AUTH_ROOT}/src"
  "${ELF_AUTH_ROOT}/lib/Memory"
  "${ELF_AUTH_ROOT}/app-sdk/include"
)
target_compile_options(elf_app_auth_lifecycle_test PRIVATE
  -Wall -Wextra -Werror -Wformat=2 -pedantic -fno-exceptions -fno-rtti
)
if(ELF_APP_AUTH_SANITIZE)
  target_compile_options(elf_app_auth_lifecycle_test PRIVATE
    -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
  target_link_options(elf_app_auth_lifecycle_test PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME elf_app_auth_lifecycle COMMAND elf_app_auth_lifecycle_test)
set_tests_properties(elf_app_auth_lifecycle PROPERTIES
  TIMEOUT 30
  ENVIRONMENT "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"
)
# Optional baseline diagnostic, not a passing regression test:
# elf_app_auth_lifecycle_test --probe-held-frame-destruction
# Exit 2 means resource destruction while the fake task is still alive was observed.
# No downloads; test/CMakeLists.txt integration is left to the coordinator.
