configure_file(util/firmware_version.h.in util/firmware_version.h @ONLY)
add_subdirectory(dsp)
add_subdirectory(gui/l10n)
add_subdirectory(gui/menu_item/generate)
add_subdirectory(version)

# Add the sources to the target
file(GLOB_RECURSE deluge_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_LIST_DIR}/*.S
  ${CMAKE_CURRENT_LIST_DIR}/*.c
  ${CMAKE_CURRENT_LIST_DIR}/*.cpp
)

# Preserve GUI compilation-unit paths for the SDRAM linker rule. LTO otherwise
# combines these files with internal code into anonymous temporary objects.
# CONFIGURE_DEPENDS above picks up new GUI sources automatically; include
# generated strings explicitly for clean builds where they do not exist yet.
set(deluge_gui_SOURCES ${deluge_SOURCES} ${deluge_strings_SOURCES})
list(FILTER deluge_gui_SOURCES INCLUDE REGEX "/gui/")
list(REMOVE_DUPLICATES deluge_gui_SOURCES)
set_property(SOURCE ${deluge_gui_SOURCES} TARGET_DIRECTORY deluge
    APPEND PROPERTY COMPILE_OPTIONS -fno-lto)

add_dependencies(deluge deluge_strings deluge_version)

# Filter out DSP sources as those are built as part of the deluge_dsp library
list(FILTER deluge_SOURCES EXCLUDE REGEX .*/dsp/.*)

# Ensure the menu sources are built prior to building the main target
add_dependencies(deluge deluge_menus)

# Every gesture in gui/combos/gesture_list.h must be named by the code that handles it (command search lists them).
# The compiler checks the other direction: gui/combos/input_only.h.
file(GLOB_RECURSE deluge_gesture_check_DEPENDS CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_LIST_DIR}/*.cpp
  ${CMAKE_CURRENT_LIST_DIR}/*.h
)
add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gesture_entries.stamp
  COMMAND ${Python_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check_gesture_entries.py ${CMAKE_CURRENT_LIST_DIR}
          ${CMAKE_CURRENT_BINARY_DIR}/gesture_entries.stamp
  DEPENDS ${PROJECT_SOURCE_DIR}/scripts/check_gesture_entries.py ${deluge_gesture_check_DEPENDS}
  VERBATIM
)
add_custom_target(deluge_gesture_check DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/gesture_entries.stamp)
add_dependencies(deluge deluge_gesture_check)

# Code patterns that caused real bugs (see the script for the rules and how to fix or allow a hit)
file(GLOB_RECURSE deluge_banned_patterns_DEPENDS CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_LIST_DIR}/*.cpp
  ${CMAKE_CURRENT_LIST_DIR}/*.c
  ${CMAKE_CURRENT_LIST_DIR}/*.h
  ${CMAKE_CURRENT_LIST_DIR}/*.hpp
)
add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/banned_patterns.stamp
  COMMAND ${Python_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check_banned_patterns.py ${CMAKE_CURRENT_LIST_DIR}
          ${CMAKE_CURRENT_BINARY_DIR}/banned_patterns.stamp
  DEPENDS ${PROJECT_SOURCE_DIR}/scripts/check_banned_patterns.py ${deluge_banned_patterns_DEPENDS}
          ${PROJECT_SOURCE_DIR}/src/definitions_cxx.hpp
  VERBATIM
)
add_custom_target(deluge_banned_patterns_check DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/banned_patterns.stamp)
add_dependencies(deluge deluge_banned_patterns_check)

# The undo history only through ActionScope / ActionRef (see the script for the rules)
add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/undo_api.stamp
  COMMAND ${Python_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check_undo_api.py ${CMAKE_CURRENT_LIST_DIR}
          ${CMAKE_CURRENT_BINARY_DIR}/undo_api.stamp
  DEPENDS ${PROJECT_SOURCE_DIR}/scripts/check_undo_api.py ${deluge_banned_patterns_DEPENDS}
  VERBATIM
)
add_custom_target(deluge_undo_api_check DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/undo_api.stamp)
add_dependencies(deluge deluge_undo_api_check)

# The current clip only through the nullable / guaranteed accessors, in the code moved onto them (see the script)
add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/current_clip_access.stamp
  COMMAND ${Python_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check_current_clip_access.py ${CMAKE_CURRENT_LIST_DIR}
          ${CMAKE_CURRENT_BINARY_DIR}/current_clip_access.stamp
  DEPENDS ${PROJECT_SOURCE_DIR}/scripts/check_current_clip_access.py ${deluge_banned_patterns_DEPENDS}
  VERBATIM
)
add_custom_target(deluge_current_clip_access_check DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/current_clip_access.stamp)
add_dependencies(deluge deluge_current_clip_access_check)

target_sources(deluge PUBLIC
  ${deluge_SOURCES}
  # Add strings-sources explicitly: since they're build artefacts clean nukes them,
  # and if they're not there in the first place then the source glob won't find them,
  # and they only get generated not built.
  ${deluge_strings_SOURCES}
)

target_include_directories(deluge PUBLIC
    ${deluge_version_INCLUDES}
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_LIST_DIR}
    ${SHARED_INCLUDE}
)

target_link_libraries(deluge PUBLIC
    fatfs
    NE10
    RZA1
    eyalroz_printf
    deluge_dsp
)

target_compile_definitions(deluge PUBLIC
    $<$<CONFIG:DEBUG,RELWITHDEBINFO>:IN_HARDWARE_DEBUG=1>
    $<$<CONFIG:DEBUG,RELWITHDEBINFO>:ENABLE_TEXT_OUTPUT=1>
)

if(ENABLE_RTT)
    message(STATUS "RTT enabled for deluge")
    target_compile_definitions(deluge PUBLIC
        $<$<CONFIG:DEBUG,RELWITHDEBINFO>:HAVE_RTT=1>
    )
    target_link_libraries(deluge PUBLIC
        $<$<CONFIG:DEBUG,RELWITHDEBINFO>:RTT>
    )
endif(ENABLE_RTT)

if(ENABLE_SYSEX_LOAD)
    message(STATUS "Sysex firmware loading enabled for deluge")
    target_compile_definitions(deluge PUBLIC ENABLE_SYSEX_LOAD=1)
endif(ENABLE_SYSEX_LOAD)

if(ENABLE_MATRIX_DEBUG)
    message(STATUS "Extra pad matrix debug enabled for deluge")
    target_compile_definitions(deluge PUBLIC ENABLE_MATRIX_DEBUG=1)
endif(ENABLE_MATRIX_DEBUG)

