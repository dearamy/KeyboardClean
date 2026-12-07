cmake_minimum_required(VERSION 3.24)
project(KeyboardCleanWindows VERSION 1.0.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN WINVER=0x0A00 _WIN32_WINNT=0x0A00)
if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
endif()
set(GENERATED_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(GENERATED_SHADER_HEADER "${GENERATED_SHADER_DIR}/liquid_glass_bytecode.hpp")

add_executable(KeyboardCleanShaderCompiler compile_shaders.cpp)
target_link_libraries(KeyboardCleanShaderCompiler PRIVATE d3dcompiler)

add_custom_command(
  OUTPUT "${GENERATED_SHADER_HEADER}"
  COMMAND KeyboardCleanShaderCompiler "${GENERATED_SHADER_HEADER}"
  DEPENDS KeyboardCleanShaderCompiler liquid_glass_shader.hpp
  COMMENT "Precompiling Liquid Glass HLSL 5.0 shaders to bytecode header"
  VERBATIM
)
add_custom_target(KeyboardCleanShaders DEPENDS "${GENERATED_SHADER_HEADER}")

add_executable(KeyboardClean WIN32
  app.cpp
  autostart.cpp
  bluetooth_keyboards.cpp
  settings.cpp
  input_worker.cpp
  cursor_lock.cpp
  diagnostics.cpp
  glass_renderer.cpp
  glass_uia.cpp
  KeyboardClean.rc
)
add_dependencies(KeyboardClean KeyboardCleanShaders)
target_include_directories(KeyboardClean PRIVATE "${GENERATED_SHADER_DIR}")
target_link_libraries(KeyboardClean PRIVATE
  user32 shell32 gdi32 comctl32 wtsapi32 advapi32 ole32 oleaut32 uuid cfgmgr32
  dwmapi d2d1 dwrite d3d11 d3dcompiler dxgi dcomp dxguid runtimeobject coremessaging windowscodecs uiautomationcore
)
include(CTest)
if(BUILD_TESTING)
  add_executable(KeyboardCleanTests session_tests.cpp autostart.cpp bluetooth_keyboards.cpp diagnostics.cpp settings.cpp)
  add_dependencies(KeyboardCleanTests KeyboardCleanShaders)
  target_include_directories(KeyboardCleanTests PRIVATE "${GENERATED_SHADER_DIR}")
  target_link_libraries(KeyboardCleanTests PRIVATE advapi32 shell32 user32 gdi32 ole32 uuid dwrite d3d11 cfgmgr32)
  add_test(NAME CleaningSession COMMAND KeyboardCleanTests)
  add_executable(KeyboardCleanInputWorkerTests input_worker_tests.cpp)
  add_test(NAME InputWorkerTiming COMMAND KeyboardCleanInputWorkerTests)
  add_executable(KeyboardCleanCursorTests cursor_lock_tests.cpp cursor_lock.cpp)
  target_link_libraries(KeyboardCleanCursorTests PRIVATE user32)
  add_test(NAME CursorWatchPreparation COMMAND KeyboardCleanCursorTests)
  add_executable(KeyboardCleanCaptureTests glass_renderer_tests.cpp)
  add_test(NAME BackdropCapture COMMAND KeyboardCleanCaptureTests)
  add_executable(KeyboardCleanDesktopTest desktop_test.cpp)
  target_link_libraries(KeyboardCleanDesktopTest PRIVATE user32 shell32 ole32 oleaut32 uuid uiautomationcore dwmapi)
  add_executable(KeyboardCleanRendererTests gdi_retirement_tests.cpp glass_renderer.cpp KeyboardClean.rc)
  add_dependencies(KeyboardCleanRendererTests KeyboardCleanShaders KeyboardClean)
  target_include_directories(KeyboardCleanRendererTests PRIVATE "${GENERATED_SHADER_DIR}")
  target_link_libraries(KeyboardCleanRendererTests PRIVATE
    user32 gdi32 ole32 oleaut32 uuid dwmapi d2d1 dwrite d3d11 d3dcompiler dxgi dcomp dxguid runtimeobject coremessaging windowscodecs
  )
  add_test(NAME GlassRendererGdiRetirement COMMAND KeyboardCleanRendererTests)
endif()
