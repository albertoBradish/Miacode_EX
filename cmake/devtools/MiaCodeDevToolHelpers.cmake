include_guard(GLOBAL)

# Shared executable registration; TEST also adds a CTest entry.
function(miacode_add_dev_tool NAME)
    cmake_parse_arguments(DT "TEST;NATIVE_RENDER" "" "SOURCES;LIBS;INCLUDES" ${ARGN})
    add_executable(${NAME} ${DT_SOURCES})
    # Keep QObject-based specs self-contained even when a source header is
    # also part of the main application target.
    set_target_properties(${NAME} PROPERTIES AUTOMOC ON)
    if (DT_LIBS)
        target_link_libraries(${NAME} PRIVATE ${DT_LIBS})
    endif()
    if (DT_INCLUDES)
        target_include_directories(${NAME} PRIVATE ${DT_INCLUDES})
    endif()
    if (WIN32 AND DT_NATIVE_RENDER)
        target_compile_definitions(${NAME} PRIVATE
            "MIACODE_QT_SPEC_PLUGINS=\"${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}\"")
    endif()
    if (DT_TEST)
        # A direct run from the build directory has no CTest environment.
        # windeployqt stages only qwindows; QML fixtures also use qoffscreen.
        if (WIN32 AND TARGET Qt6::QOffscreenIntegrationPlugin AND TARGET Qt6::QWindowsIntegrationPlugin)
            if (NOT TARGET miacode_spec_platforms)
                add_custom_target(miacode_spec_platforms
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${NAME}>/platforms"
                    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "$<TARGET_FILE:Qt6::QWindowsIntegrationPlugin>"
                        "$<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>"
                        "$<TARGET_FILE_DIR:${NAME}>/platforms"
                    VERBATIM)
            endif()
            add_dependencies(${NAME} miacode_spec_platforms)
        endif()
        # Resolve product assets relative to the source tree.
        add_test(NAME ${NAME} COMMAND ${NAME} WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        # Make Qt's runtime available to specs on Windows, and resolve Qt plugins
        # (the offscreen QPA used by QML specs) from the Qt installation rather
        # than from whatever windeployqt staged beside MiaCode.
        set_tests_properties(${NAME} PROPERTIES
            ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=set:${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}")
        if (WIN32)
            set_property(TEST ${NAME} APPEND PROPERTY ENVIRONMENT_MODIFICATION
                "QT_QPA_PLATFORM_PLUGIN_PATH=set:${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}/platforms")
        endif()
    endif()
endfunction()
