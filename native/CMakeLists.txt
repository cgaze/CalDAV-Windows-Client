cmake_minimum_required(VERSION 3.16)
project(ClienteCalDAV LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(ClienteCalDAV WIN32
  src/main.cpp
  src/ical.cpp
  src/caldav.cpp
  src/demo.cpp
  src/credentials.cpp
  src/notifications.cpp
  src/app.rc
)

target_include_directories(ClienteCalDAV PRIVATE src)
target_compile_definitions(ClienteCalDAV PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

if(MINGW)
  target_link_options(ClienteCalDAV PRIVATE -static -static-libgcc -static-libstdc++)
  target_link_libraries(ClienteCalDAV PRIVATE winhttp comctl32 shell32 gdi32 user32 ole32 uuid advapi32)
endif()

if(MSVC)
  # Source files are UTF-8 (Spanish UI strings). Without /utf-8, MSVC reads them as
  # the system ANSI code page and L"…" literals become mojibake (ó → Ã³).
  target_compile_options(ClienteCalDAV PRIVATE /utf-8)
  # Manifest is already embedded via app.rc (RT_MANIFEST); avoid linker duplicate.
  target_link_options(ClienteCalDAV PRIVATE "/MANIFEST:NO")
  target_link_libraries(ClienteCalDAV PRIVATE winhttp comctl32 shell32 advapi32)
endif()

install(TARGETS ClienteCalDAV RUNTIME DESTINATION bin)
