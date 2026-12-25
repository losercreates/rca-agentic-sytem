cmake_minimum_required(VERSION 3.22)
project(rca_engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RCA_BUILD_TESTS "Build unit and integration smoke tests" ON)

find_package(PkgConfig REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(CURL REQUIRED)

find_package(libpqxx CONFIG QUIET)
if(TARGET libpqxx::pqxx)
    set(RCA_PQXX_TARGET libpqxx::pqxx)
else()
    pkg_check_modules(PQXX REQUIRED IMPORTED_TARGET libpqxx)
    set(RCA_PQXX_TARGET PkgConfig::PQXX)
endif()

find_package(hiredis CONFIG QUIET)
if(TARGET hiredis::hiredis)
    set(RCA_HIREDIS_TARGET hiredis::hiredis)
else()
    pkg_check_modules(HIREDIS REQUIRED IMPORTED_TARGET hiredis)
    set(RCA_HIREDIS_TARGET PkgConfig::HIREDIS)
endif()

# Ubuntu 24.04's packaged libpqxx (7.8.x) is built with C++17 (without std::source_location).
# Compile the libpqxx wrapper target as C++17 so Debug (-O0) builds match libpqxx.so's ABI.
add_library(rca_db STATIC
    src/config/config.cpp
    src/db/pg_client.cpp
    src/db/telemetry_repo.cpp
    src/db/rca_repo.cpp
)

set_target_properties(rca_db PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_include_directories(rca_db
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(rca_db
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(rca_db
    PUBLIC
        ${RCA_PQXX_TARGET}
)

add_library(rca_core STATIC
    src/redis/redis_client.cpp
    src/ingest/drain_clusterer.cpp
    src/ingest/bundle_loader.cpp
    src/ingest/stream_ingestor.cpp
    src/llm/http_client.cpp
    src/llm/llm_gateway.cpp
    src/agent/tool_router.cpp
    src/agent/investigator.cpp
    src/verify/citation_verifier.cpp
    src/api/replay_server.cpp
)

target_include_directories(rca_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(rca_core
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(rca_core
    PUBLIC
        rca_db
        nlohmann_json::nlohmann_json
        spdlog::spdlog
        ${RCA_HIREDIS_TARGET}
        OpenSSL::SSL
        OpenSSL::Crypto
        CURL::libcurl
)

add_executable(rca_engine
    src/main.cpp
)

target_compile_options(rca_engine
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(rca_engine
    PRIVATE
        rca_core
)

if(RCA_BUILD_TESTS)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)
    include(GoogleTest)
    add_subdirectory(tests)
endif()
