# server: HTTP-Server für das Frontend
find_package(Boost 1.74 CONFIG REQUIRED COMPONENTS headers)
find_package(nlohmann_json 3.9 CONFIG REQUIRED)

add_executable(server main.cpp)
target_link_libraries(server PRIVATE sr_core Boost::headers nlohmann_json::nlohmann_json Threads::Threads)
if(WIN32)
    target_link_libraries(server PRIVATE ws2_32 mswsock)
endif()
