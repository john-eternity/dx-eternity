# Headless Clang libFuzzer targets for dx-eternity overlay parsing surfaces.
# Appended to the merged DevilutionX tree during overlay merge; never modifies
# production Source/CMakeLists.txt or release build targets.

set(DX_FUZZ_LINK_FLAGS -fsanitize=fuzzer,address,undefined)

function(dx_add_fuzzer target_name source_file)
  add_executable(${target_name} ${source_file} fuzz_nosound_stubs.cpp)
  target_include_directories(${target_name} PRIVATE
    "${PROJECT_SOURCE_DIR}/Source"
    "${CMAKE_BINARY_DIR}/Source"
  )
  target_compile_definitions(${target_name} PRIVATE
    DX_FUZZ_ASSETS_DIR="${PROJECT_SOURCE_DIR}/Packaging/resources/assets"
  )
  target_link_libraries(${target_name} PRIVATE libdevilutionx)
  target_link_options(${target_name} PRIVATE ${DX_FUZZ_LINK_FLAGS})
  set_target_properties(${target_name} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fuzz"
  )
endfunction()

dx_add_fuzzer(fuzz_realm_protocol fuzz_realm_protocol.cpp)
dx_add_fuzzer(fuzz_pack_and_msg fuzz_pack_and_msg.cpp)
dx_add_fuzzer(fuzz_icons_and_weather fuzz_icons_and_weather.cpp)
