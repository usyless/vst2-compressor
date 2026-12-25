file(GLOB test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*_test.cpp")
foreach(src IN LISTS test_sources)
    get_filename_component(name "${src}" NAME_WE)
    add_executable(${name} "${src}")
    set_target_properties(${name} PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    target_link_libraries(${name} PRIVATE vst2comp_common)
    if(name STREQUAL "vst2_host_test")
        add_dependencies(${name} vst2-compressor)
        target_compile_definitions(${name} PRIVATE
            VST2COMP_DLL_PATH="$<TARGET_FILE:vst2-compressor>"
        )
    endif()
    add_test(NAME ${name} COMMAND ${name})
endforeach()
