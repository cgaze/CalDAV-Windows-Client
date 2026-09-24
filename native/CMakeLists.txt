cmake_minimum_required(VERSION 3.16)
project(ClienteCalDAV LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(ClienteCalDAV WIN32
  src/main.cpp
  src/ical.cpp
  src/caldav.cpp
  src/demo.cpp
  src/app.rc
)

target_include_directories(ClienteCalDAV PRIVATE src)
target_compile_definitions(ClienteCalDAV PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)

if(MINGW)
  target_link_options(ClienteCalDAV PRIVATE -static -static-libgcc -static-libstdc++)
  target_link_libraries(ClienteCalDAV PRIVATE winhttp comctl32 shell32 gdi32 user32 ole32 uuid)
endif()

if(MSVC)
  target_link_libraries(ClienteCalDAV PRIVATE winhttp comctl32 shell32)
endif()

install(TARGETS ClienteCalDAV RUNTIME DESTINATION bin)
