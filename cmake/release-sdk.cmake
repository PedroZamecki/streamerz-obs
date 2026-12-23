# Release builds only. OBS supplies the API at load time. No OBS installation,
# compiler or network access is needed on the streamer's computer.
set(libobs_VERSION 32.0.0)
set(sdk "${CMAKE_CURRENT_BINARY_DIR}/sdk")
file(MAKE_DIRECTORY "${sdk}")
file(DOWNLOAD "https://codeload.github.com/obsproject/obs-studio/tar.gz/refs/tags/${libobs_VERSION}"
  "${sdk}/obs.tar.gz" TLS_VERIFY ON
  EXPECTED_HASH SHA256=6c73099d53aee7b57faa624431891901d9c84b2d93e284d27799fdc33868d113)
file(DOWNLOAD "https://raw.githubusercontent.com/obsproject/obs-websocket/5.7.6/lib/obs-websocket-api.h"
  "${sdk}/obs-websocket-api.h" TLS_VERIFY ON
  EXPECTED_HASH SHA256=c29e8e38ee66c36db79cae86217ab0f270aad39f97e82090809d087c281b7948)
file(ARCHIVE_EXTRACT INPUT "${sdk}/obs.tar.gz" DESTINATION "${sdk}"
  PATTERNS "obs-studio-${libobs_VERSION}/libobs/*" "obs-studio-${libobs_VERSION}/frontend/api/*")
set(headers "${sdk}/obs-studio-${libobs_VERSION}/libobs")
set(OBS_RELEASE_CANDIDATE 0)
set(OBS_BETA 0)
configure_file("${headers}/obsconfig.h.in" "${sdk}/obsconfig.h")
# SYSTEM: warnings are for our code, not for OBS's headers.
target_include_directories(streamerz-obs SYSTEM PRIVATE "${headers}" "${headers}/../frontend/api" "${sdk}")
# libobs's vector header asks for SIMDe outside MSVC. The system's, or this one.
if(NOT MSVC)
  find_path(simde simde/x86/sse2.h)
  if(NOT simde)
    file(DOWNLOAD "https://github.com/simd-everywhere/simde/releases/download/v0.8.2/simde-amalgamated-0.8.2.tar.xz"
      "${sdk}/simde.tar.xz" TLS_VERIFY ON
      EXPECTED_HASH SHA256=59068edc3420e75c5ff85ecfd80a77196fb3a151227a666cc20abb313a5360bf)
    if(NOT EXISTS "${sdk}/simde")
      file(ARCHIVE_EXTRACT INPUT "${sdk}/simde.tar.xz" DESTINATION "${sdk}")
      file(RENAME "${sdk}/simde-amalgamated-0.8.2" "${sdk}/simde")
    endif()
    target_include_directories(streamerz-obs SYSTEM PRIVATE "${sdk}")
  endif()
endif()
# Qt is OBS's own, loaded with it: only its headers and import libraries are used here.
if(MSVC)
  file(DOWNLOAD "https://github.com/obsproject/obs-deps/releases/download/2025-08-23/windows-deps-qt6-2025-08-23-x64.zip"
    "${sdk}/qt6.zip" TLS_VERIFY ON
    EXPECTED_HASH SHA256=c62e82483bc7c0bf199e8ac3220c66a85a6e8a0cd69a05b6d44f873b830e415f)
  file(ARCHIVE_EXTRACT INPUT "${sdk}/qt6.zip" DESTINATION "${sdk}/qt6")
  list(PREPEND CMAKE_PREFIX_PATH "${sdk}/qt6")
  # Import only the OBS functions used by the module. Never ship a copy of OBS's libraries.
  foreach(library obs obs-frontend-api)
    execute_process(COMMAND "${CMAKE_AR}" /NOLOGO /MACHINE:X64
      "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/src/${library}.def" "/OUT:${sdk}/${library}.lib"
      COMMAND_ERROR_IS_FATAL ANY)
    target_link_libraries(streamerz-obs PRIVATE "${sdk}/${library}.lib")
  endforeach()
  target_compile_definitions(streamerz-obs PRIVATE NOMINMAX)
endif()
find_package(Qt6 REQUIRED COMPONENTS Widgets)
target_link_libraries(streamerz-obs PRIVATE Qt6::Widgets)
