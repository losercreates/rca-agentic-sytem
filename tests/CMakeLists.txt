add_executable(unit_config_test
    unit_config_test.cpp
)

target_compile_options(unit_config_test
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(unit_config_test
    PRIVATE
        rca_core
        GTest::gtest_main
)

gtest_discover_tests(unit_config_test)

add_executable(unit_drain_test
    unit_drain_test.cpp
)

target_compile_options(unit_drain_test
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(unit_drain_test
    PRIVATE
        rca_core
        GTest::gtest_main
)

gtest_discover_tests(unit_drain_test)

add_executable(smoke_connectivity_test
    smoke_connectivity_test.cpp
)

target_compile_options(smoke_connectivity_test
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(smoke_connectivity_test
    PRIVATE
        rca_core
        GTest::gtest_main
)

gtest_discover_tests(smoke_connectivity_test
    PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_executable(integration_ingest_query_test
    integration_ingest_query_test.cpp
)

target_compile_options(integration_ingest_query_test
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(integration_ingest_query_test
    PRIVATE
        rca_core
        GTest::gtest_main
)

gtest_discover_tests(integration_ingest_query_test
    PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_executable(unit_citation_verifier_test
    unit_citation_verifier_test.cpp
)

target_compile_options(unit_citation_verifier_test
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(unit_citation_verifier_test
    PRIVATE
        rca_core
        GTest::gtest_main
)

gtest_discover_tests(unit_citation_verifier_test)

add_executable(unit_llm_gateway_test
    unit_llm_gateway_test.cpp
)

target_compile_options(unit_llm_gateway_test
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(unit_llm_gateway_test
    PRIVATE
        rca_core
        GTest::gtest_main
)

gtest_discover_tests(unit_llm_gateway_test)

add_executable(integration_investigator_test
    integration_investigator_test.cpp
)

target_compile_options(integration_investigator_test
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(integration_investigator_test
    PRIVATE
        rca_core
        GTest::gtest_main
)

gtest_discover_tests(integration_investigator_test
    PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_executable(unit_replay_api_test
    unit_replay_api_test.cpp
)

target_compile_options(unit_replay_api_test
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

target_link_libraries(unit_replay_api_test
    PRIVATE
        rca_core
        GTest::gtest_main
)

gtest_discover_tests(unit_replay_api_test)
