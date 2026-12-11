# bench: Anfragegenerator und Messprogramm
find_package(nlohmann_json 3.9 CONFIG REQUIRED)
add_executable(bench main.cpp)
target_link_libraries(bench PRIVATE sr_core nlohmann_json::nlohmann_json)
