cmake_minimum_required(VERSION 3.20)
project(Vyzua LANGUAGES CXX RC)
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Vyzua se compila con Visual C++ para x64.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# CRT estatico: el instalador no necesita redistribuibles.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/utf-8 /W4 /MP /permissive- /EHsc /guard:cf)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)

# --- sombreadores -> cabeceras con el bytecode ---
get_filename_component(SDK_ROOT "[HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots;KitsRoot10]" ABSOLUTE)
file(GLOB FXC_DIRS "${SDK_ROOT}/bin/10.*/x64")
list(SORT FXC_DIRS ORDER DESCENDING)
find_program(FXC fxc HINTS ${FXC_DIRS} REQUIRED)
set(SHADER_DIR ${CMAKE_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_DIR})
set(HLSL ${CMAKE_SOURCE_DIR}/src/render/shaders.hlsl)
foreach(entry vsMain vsBack vsGrid gsWire psMain psWire psBack psGrid)
  string(SUBSTRING ${entry} 0 2 stage)
  add_custom_command(OUTPUT ${SHADER_DIR}/${entry}.h
    COMMAND ${FXC} /nologo /O3 /T ${stage}_5_0 /E ${entry} /Vn g_${entry} /Fh ${SHADER_DIR}/${entry}.h ${HLSL}
    DEPENDS ${HLSL} VERBATIM)
  list(APPEND SHADERS ${SHADER_DIR}/${entry}.h)
endforeach()

add_library(core STATIC
  src/core/model.cpp src/core/inflate.cpp src/core/images.cpp src/core/load_basic.cpp
  src/core/load_gltf.cpp src/core/load_xml.cpp src/core/load_fbx.cpp
  src/render/renderer.cpp src/render/viewer.cpp ${SHADERS})
target_include_directories(core PRIVATE ${SHADER_DIR})
target_link_libraries(core PUBLIC d3d11 dxgi dxguid d2d1 dwrite windowscodecs shlwapi comdlg32 ole32 shell32 user32 gdi32 advapi32)

add_executable(Vyzua WIN32 src/app/main.cpp src/app/tabs.cpp src/app/browser.cpp src/app/splash.cpp res/app.rc res/vyzua.manifest)
target_link_libraries(Vyzua PRIVATE core dwmapi)

add_library(VyzuaShell SHARED src/shell/shell.cpp src/shell/shell.def res/shell.rc)
target_link_libraries(VyzuaShell PRIVATE core)

add_executable(VyzuaSetup WIN32 src/setup/setup.cpp res/setup.rc res/vyzua.manifest)
target_link_libraries(VyzuaSetup PRIVATE comctl32 shlwapi ole32 shell32 advapi32 user32)
add_dependencies(VyzuaSetup Vyzua VyzuaShell)
# El .rc incrusta los binarios recien compilados.
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/payload/$<CONFIG>/payload.h CONTENT
"#define VYZUA_EXE \"$<TARGET_FILE:Vyzua>\"\n#define VYZUA_DLL \"$<TARGET_FILE:VyzuaShell>\"\n")
target_include_directories(VyzuaSetup PRIVATE ${CMAKE_BINARY_DIR}/payload/$<CONFIG>)
set_property(SOURCE res/setup.rc APPEND PROPERTY OBJECT_DEPENDS "$<TARGET_FILE:Vyzua>;$<TARGET_FILE:VyzuaShell>")

add_executable(setuptest EXCLUDE_FROM_ALL tests/setuptest.cpp)
target_link_libraries(setuptest PRIVATE comctl32 shlwapi ole32 shell32 advapi32 user32)
add_executable(shelltest EXCLUDE_FROM_ALL tests/shelltest.cpp)
target_link_libraries(shelltest PRIVATE core)
