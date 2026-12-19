add_library(nyausb_test_support STATIC
    support/mock_backend.c
    support/test_function.c
    support/vhost.c
)
add_library(nyausb::test_support ALIAS nyausb_test_support)

target_include_directories(nyausb_test_support PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/support
)
target_link_libraries(nyausb_test_support PUBLIC nyausb::core)
target_compile_features(nyausb_test_support PUBLIC c_std_11)
set_target_properties(nyausb_test_support PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_test_support)

add_executable(nyausb_host_tests test_main.c)
target_link_libraries(nyausb_host_tests PRIVATE nyausb::test_support nyausb::core)
set_target_properties(nyausb_host_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_host_tests)

add_test(NAME nyausb.host COMMAND nyausb_host_tests)
