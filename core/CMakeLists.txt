# core: Datensatz, Anfragen, Suchverfahren

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/src/build_config.hpp.in
               ${CMAKE_CURRENT_BINARY_DIR}/generated/build_config.hpp @ONLY)

add_library(sr_core STATIC
    src/binary_io.cpp
    src/build_info.cpp
    src/ch.cpp
    src/ch_build.cpp
    src/dataset.cpp
    src/layer_search.cpp
    src/query.cpp
    src/route_build.cpp
    src/sequenced_route.cpp
    src/snapping.cpp
    src/sparse_states.cpp
    src/subset_search.cpp
    src/system_info.cpp
    src/tag_filter.cpp
    src/workspace.cpp
)

target_include_directories(sr_core
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

target_link_libraries(sr_core PUBLIC sr_options)

if(WIN32)
    target_link_libraries(sr_core PRIVATE psapi)
endif()
