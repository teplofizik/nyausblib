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

add_executable(nyausb_cdc_acm_tests test_cdc_acm.c)
target_link_libraries(nyausb_cdc_acm_tests PRIVATE
    nyausb::test_support
    nyausb::cdc_acm
    nyausb::core
)
set_target_properties(nyausb_cdc_acm_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_cdc_acm_tests)

add_test(NAME nyausb.cdc_acm COMMAND nyausb_cdc_acm_tests)

add_executable(nyausb_conformance_tests test_conformance.c)
target_link_libraries(nyausb_conformance_tests PRIVATE
    nyausb::test_support
    nyausb::conformance_device
    nyausb::core
)
set_target_properties(nyausb_conformance_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_conformance_tests)

add_test(NAME nyausb.conformance COMMAND nyausb_conformance_tests)

add_executable(nyausb_hid_tests test_hid.c)
target_link_libraries(nyausb_hid_tests PRIVATE
    nyausb::test_support
    nyausb::hid
    nyausb::core
)
set_target_properties(nyausb_hid_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_hid_tests)

add_test(NAME nyausb.hid COMMAND nyausb_hid_tests)

add_executable(nyausb_msc_tests test_msc.c)
target_link_libraries(nyausb_msc_tests PRIVATE
    nyausb::test_support
    nyausb::msc
    nyausb::core
)
set_target_properties(nyausb_msc_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_msc_tests)

add_test(NAME nyausb.msc COMMAND nyausb_msc_tests)

add_executable(nyausb_midi_tests test_midi.c)
target_link_libraries(nyausb_midi_tests PRIVATE nyausb::test_support nyausb::midi nyausb::core)
set_target_properties(nyausb_midi_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_midi_tests)
add_test(NAME nyausb.midi COMMAND nyausb_midi_tests)

add_executable(nyausb_avrisp_tests test_avrisp.c)
target_link_libraries(nyausb_avrisp_tests PRIVATE nyausb::test_support nyausb::avrisp nyausb::core)
set_target_properties(nyausb_avrisp_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_avrisp_tests)
add_test(NAME nyausb.avrisp COMMAND nyausb_avrisp_tests)

add_executable(nyausb_usbasp_tests test_usbasp.c)
target_link_libraries(nyausb_usbasp_tests PRIVATE nyausb::test_support nyausb::usbasp nyausb::core)
set_target_properties(nyausb_usbasp_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_usbasp_tests)
add_test(NAME nyausb.usbasp COMMAND nyausb_usbasp_tests)

add_executable(nyausb_audio_tests test_audio.c)
target_link_libraries(nyausb_audio_tests PRIVATE nyausb::test_support nyausb::audio nyausb::core)
set_target_properties(nyausb_audio_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_audio_tests)
add_test(NAME nyausb.audio COMMAND nyausb_audio_tests)

add_executable(nyausb_rndis_tests test_rndis.c)
target_link_libraries(nyausb_rndis_tests PRIVATE nyausb::test_support nyausb::rndis nyausb::core)
set_target_properties(nyausb_rndis_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_rndis_tests)
add_test(NAME nyausb.rndis COMMAND nyausb_rndis_tests)

add_executable(nyausb_ncm_tests test_ncm.c)
target_link_libraries(nyausb_ncm_tests PRIVATE nyausb::test_support nyausb::ncm nyausb::core)
set_target_properties(nyausb_ncm_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_ncm_tests)
add_test(NAME nyausb.ncm COMMAND nyausb_ncm_tests)

add_executable(nyausb_ecm_tests test_ecm.c)
target_link_libraries(nyausb_ecm_tests PRIVATE nyausb::test_support nyausb::ecm nyausb::core)
set_target_properties(nyausb_ecm_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_ecm_tests)
add_test(NAME nyausb.ecm COMMAND nyausb_ecm_tests)

add_executable(nyausb_cmsis_dap_tests test_cmsis_dap.c)
target_link_libraries(nyausb_cmsis_dap_tests PRIVATE
    nyausb::test_support
    nyausb::cmsis_dap
    nyausb::core
)
set_target_properties(nyausb_cmsis_dap_tests PROPERTIES C_EXTENSIONS OFF)
nyausb_enable_warnings(nyausb_cmsis_dap_tests)
add_test(NAME nyausb.cmsis_dap COMMAND nyausb_cmsis_dap_tests)
