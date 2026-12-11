# preprocess: PBF -> Datensatzdatei (Stufen als Bibliothek für Tests)
add_library(sr_prep STATIC
    compress.cpp
    exclusion.cpp
    osm_model.cpp
    output.cpp
    protocol.cpp
    read_osm.cpp
    scc.cpp
    snap.cpp
    string_dict.cpp
)
target_include_directories(sr_prep PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sr_prep PUBLIC sr_core sr_osmium)

add_executable(preprocess main.cpp)
target_link_libraries(preprocess PRIVATE sr_prep)
