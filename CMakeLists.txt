cmake_minimum_required(VERSION 3.20)
project(SongBar CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
# Keeps the build folder's path out of the exe.
add_compile_definitions(WINRT_NO_SOURCE_LOCATION)
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/permissive->)

add_executable(SongBar WIN32 src/main.cpp src/media.cpp src/obstacles.cpp src/launcher.cpp src/settings.cpp src/app.rc src/app.manifest)
target_link_libraries(SongBar user32 gdi32 shell32 shlwapi advapi32 imm32 windowscodecs shcore windowsapp delayimp)
# The shell library is only needed for the tray icon, so load it on first use.
target_link_options(SongBar PRIVATE /DELAYLOAD:shell32.dll)

add_executable(taskbar_test tests/taskbar_test.cpp src/app.manifest)
target_link_libraries(taskbar_test user32 gdi32 dwmapi)

add_executable(media_test tests/media_test.cpp)
target_link_libraries(media_test windowsapp)

add_executable(placement_test tests/placement_test.cpp)
