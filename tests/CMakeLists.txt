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
