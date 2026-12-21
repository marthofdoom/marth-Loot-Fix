cmake_minimum_required(VERSION 3.24)
project(StarfieldWornLoot LANGUAGES CXX ASM_MASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

add_library(StarfieldWornLoot SHARED
	src/AddressLibrary.cpp
	src/Log.cpp
	src/Main.cpp
	src/PatchBytes.cpp
	src/PatchMemory.cpp
	src/Probes.cpp
	src/Report.cpp
	src/Seats.cpp
	src/Stubs.asm
)
target_include_directories(StarfieldWornLoot PRIVATE src)
target_include_directories(StarfieldWornLoot SYSTEM PRIVATE third_party/sfse)
target_compile_definitions(StarfieldWornLoot PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_compile_options(StarfieldWornLoot PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/wd4324;/permissive-;/utf-8;/EHsc>")
target_link_libraries(StarfieldWornLoot PRIVATE shell32 ole32)

# Runs the real stubs against a dummy function outside the game.
add_executable(StubTest tests/StubTest.cpp tests/StubTestAsm.asm src/PatchBytes.cpp src/PatchMemory.cpp src/Stubs.asm)
target_include_directories(StubTest PRIVATE src)
target_compile_definitions(StubTest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(StubTest PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/wd4324;/permissive-;/EHsc>")

# Loads the finished DLL into a stand-in for the game. Linked away from the game's preferred address.
add_executable(LoadTest tests/LoadTest.cpp)
target_include_directories(LoadTest SYSTEM PRIVATE third_party/sfse)
target_compile_definitions(LoadTest PRIVATE UNICODE _UNICODE)
target_compile_options(LoadTest PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/permissive-;/EHsc>")
target_link_options(LoadTest PRIVATE /BASE:0x7F0000000 /DYNAMICBASE:NO)
target_link_libraries(LoadTest PRIVATE shell32 ole32)

# Plays the other plugin that wants the mask vtable slot.
add_library(FakeEngineFixes SHARED tests/FakeEngineFixes.cpp)
