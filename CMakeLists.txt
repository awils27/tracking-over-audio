cmake_minimum_required(VERSION 3.20)
project(tracking_audio CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
endif()

enable_testing()
add_executable(codec_test tests/codec_test.cpp)
add_test(NAME codec COMMAND codec_test)

set(DECKLINK_SDK_DIR "" CACHE PATH "Folder containing DeckLinkAPI.idl (Win/include in the DeckLink SDK)")
if(NOT EXISTS "${DECKLINK_SDK_DIR}/DeckLinkAPI.idl")
  message(WARNING "DECKLINK_SDK_DIR is not set to a folder with DeckLinkAPI.idl: building only the codec tests")
  return()
endif()

# Needs a Visual Studio generator, which puts midl on the path.
set(GEN "${CMAKE_CURRENT_BINARY_DIR}/decklink")
file(MAKE_DIRECTORY "${GEN}")
add_custom_command(
  OUTPUT "${GEN}/DeckLinkAPI_h.h"
  COMMAND midl /nologo /env x64 /char signed /h DeckLinkAPI_h.h /iid DeckLinkAPI_i.c /notlb /out "${GEN}" "${DECKLINK_SDK_DIR}/DeckLinkAPI.idl"
  WORKING_DIRECTORY "${DECKLINK_SDK_DIR}"
  DEPENDS "${DECKLINK_SDK_DIR}/DeckLinkAPI.idl")
add_library(passthrough STATIC src/passthrough.cpp "${GEN}/DeckLinkAPI_h.h")
target_include_directories(passthrough PUBLIC src)
target_include_directories(passthrough SYSTEM PUBLIC "${GEN}")
target_compile_definitions(passthrough PUBLIC NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(passthrough PUBLIC ws2_32 ole32 oleaut32)
foreach(app tracking_embed tracking_extract)
  add_executable(${app} src/${app}.cpp)
  target_link_libraries(${app} PRIVATE passthrough)
endforeach()
