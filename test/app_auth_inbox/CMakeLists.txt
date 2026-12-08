cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(app_auth_inbox_tests LANGUAGES CXX)
  enable_testing()
endif()

get_filename_component(AUTH_INBOX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
option(AUTH_INBOX_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
set(AUTH_INBOX_PURE_SOURCES
  "${AUTH_INBOX_ROOT}/src/apps/AuthCallbackParser.cpp"
  "${AUTH_INBOX_ROOT}/src/apps/AuthCallbackSession.cpp"
  "${AUTH_INBOX_ROOT}/src/apps/AuthCallbackMdns.cpp"
)

function(auth_inbox_test target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_include_directories(${target} PRIVATE "${AUTH_INBOX_ROOT}/src")
  target_compile_options(${target} PRIVATE
    -Wall -Wextra -Werror -fno-exceptions -fno-rtti
  )
  if(AUTH_INBOX_SANITIZE)
    target_compile_options(${target} PRIVATE
      -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
    target_link_options(${target} PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME ${target} COMMAND ${target})
  set_tests_properties(${target} PROPERTIES
    TIMEOUT 30
    ENVIRONMENT "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"
  )
endfunction()

add_executable(app_auth_inbox_test test_main.cpp ${AUTH_INBOX_PURE_SOURCES})
auth_inbox_test(app_auth_inbox_test)

# POSIX headers provide only socket types/constants. All lwIP socket calls in
# these executables are mocked; neither variant contacts the host network.
if(UNIX)
  foreach(linger IN ITEMS 0 1)
    set(target "app_auth_inbox_platform_${linger}_test")
    add_executable(${target}
      test_platform.cpp
      ${AUTH_INBOX_PURE_SOURCES}
      "${AUTH_INBOX_ROOT}/src/apps/AppAuthInbox.cpp"
      "${AUTH_INBOX_ROOT}/src/network/LocalMdns.cpp"
    )
    target_include_directories(${target} PRIVATE stubs)
    target_compile_definitions(${target} PRIVATE LWIP_SO_LINGER=${linger})
    auth_inbox_test(${target})
  endforeach()
endif()
