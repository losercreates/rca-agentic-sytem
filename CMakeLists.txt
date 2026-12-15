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

add_library(rca_core STATIC
    src/config/config.cpp
    src/db/pg_client.cpp
    src/redis/redis_client.cpp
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
        nlohmann_json::nlohmann_json
        spdlog::spdlog
        ${RCA_PQXX_TARGET}
        ${RCA_HIREDIS_TARGET}
        OpenSSL::SSL
        OpenSSL::Crypto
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
