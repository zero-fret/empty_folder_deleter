cmake_minimum_required(VERSION 3.16)

# Use the static MSVC runtime so the resulting executable does not require
# the Visual C++ runtime DLLs on the target machine.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

project(empty_folder_deleter
    VERSION 1.0.0
    DESCRIPTION "Safely remove empty directories from selected Windows drives"
    LANGUAGES CXX)

add_executable(empty_folder_deleter
    src/empty_folder_deleter.cpp)

target_compile_features(empty_folder_deleter PRIVATE cxx_std_17)

if(MSVC)
    target_compile_options(empty_folder_deleter PRIVATE /W4 /permissive-)
else()
    target_compile_options(
        empty_folder_deleter PRIVATE
        -Wall
        -Wextra
        -Wpedantic)
endif()

if(MINGW)
    target_link_options(
        empty_folder_deleter PRIVATE
        -static
        -static-libgcc
        -static-libstdc++)
endif()

target_link_libraries(empty_folder_deleter PRIVATE shell32)

install(TARGETS empty_folder_deleter
    RUNTIME DESTINATION bin)
