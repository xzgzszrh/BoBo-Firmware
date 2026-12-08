cmake_minimum_required(VERSION 3.16)

# Also usable standalone/offline, without the parent test tree's FetchContent.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(mcp_log_privacy_tests CXX)
  enable_testing()
endif()

get_filename_component(MCP_PRIVACY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_executable(mcp_http_log_privacy_test
  http_log_privacy_test.cpp
  ${MCP_PRIVACY_ROOT}/src/mcp/McpHttp.cpp
  ${MCP_PRIVACY_ROOT}/src/mcp/HttpLogPrivacy.cpp
)
target_compile_features(mcp_http_log_privacy_test PRIVATE cxx_std_20)
target_compile_definitions(mcp_http_log_privacy_test PRIVATE
  CROSSPOINT_VERSION="host-test" PRIVACY_EXPECT_SUPPORTED=1 ESP_PLATFORM=1
  ESP_IDF_VERSION_MAJOR=5 ESP_IDF_VERSION_MINOR=5 ESP_IDF_VERSION_PATCH=5 CONFIG_IDF_TARGET_ESP32S3=1
  CONFIG_LOG_VERSION=1 CONFIG_LOG_DYNAMIC_LEVEL_CONTROL=1 CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_AND_LINKED_LIST=1
  CONFIG_LOG_TAG_LEVEL_CACHE_BINARY_MIN_HEAP=1 CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_SIZE=31
  CONFIG_ESP_TLS_USING_MBEDTLS=1 CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=1
)
target_include_directories(mcp_http_log_privacy_test PRIVATE stubs ${MCP_PRIVACY_ROOT}/src)
target_compile_options(mcp_http_log_privacy_test PRIVATE
  -Wall -Wextra -Werror -Wformat=2 -pedantic -fno-exceptions -fno-rtti
)
add_test(NAME McpHttpLogPrivacy COMMAND mcp_http_log_privacy_test)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME McpLogPrivacySourceContract
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_tests.py --source-only
)
add_test(NAME McpLogPrivacyConfigMatrix
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_tests.py
          --cxx ${CMAKE_CXX_COMPILER} --build-dir ${CMAKE_CURRENT_BINARY_DIR}/matrix
)
# Optional, never downloaded. Compiles the installed IDF log sources unchanged.
set(MCP_PRIVACY_IDF_ROOT "" CACHE PATH "Installed ESP-IDF 6.1 tree for real log regression")
if(MCP_PRIVACY_IDF_ROOT)
  add_test(NAME McpLogPrivacyRealIdf
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_idf_tests.py
            --idf-root ${MCP_PRIVACY_IDF_ROOT} --cxx ${CMAKE_CXX_COMPILER}
  )
endif()
