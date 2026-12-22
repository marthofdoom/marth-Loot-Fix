cmake_minimum_required(VERSION 3.24)
project(marthLootFix LANGUAGES CXX)

# The probe build of the first stage (watches and logs only). Off in the release build.
option(LOOTFIX_PROBE "Also build the log-only probe DLL and its stub test" OFF)
# The dev-build self-test (Docs/PLAN-SELFTEST.md). Off in the release build; never shipped.
option(LOOTFIX_DEV_SELFTEST "Build the dev DLL with the self-test compiled in" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

set(LOOTFIX_WARNINGS "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/wd4324;/permissive-;/utf-8;/EHsc>")

add_library(marthLootFix SHARED
	src/AddressLibrary.cpp
	src/Clothes.cpp
	src/Eligible.cpp
	src/Engine.cpp
	src/Events.cpp
	src/Log.cpp
	src/Loot.cpp
	src/LootSearch.cpp
	src/Main.cpp
	src/MaskFix.cpp
	src/PatchBytes.cpp
	src/PatchMemory.cpp
	src/SeatCheck.cpp
	src/Seats.cpp
	src/SellPerk.cpp
	src/Settings.cpp
	src/Strip.cpp
	src/SuitFamily.cpp
)
target_include_directories(marthLootFix PRIVATE src)
target_include_directories(marthLootFix SYSTEM PRIVATE third_party/sfse)
target_compile_definitions(marthLootFix PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_compile_options(marthLootFix PRIVATE ${LOOTFIX_WARNINGS})
target_link_libraries(marthLootFix PRIVATE shell32 ole32)
# Reproducible DLL: the same sources give the same bytes. Without /Brepro the linker writes the link time into the PE
# header and the debug directory (the only bytes that differed between two links of the same objects).
target_compile_options(marthLootFix PRIVATE /Brepro)
target_link_options(marthLootFix PRIVATE /Brepro)
if(LOOTFIX_DEV_SELFTEST)
	target_sources(marthLootFix PRIVATE
		selftest/EngineCalls.cpp
		selftest/Fixtures.cpp
		selftest/Record.cpp
		selftest/Runner.cpp
		selftest/Seats.cpp
		selftest/Tests.cpp
	)
	target_include_directories(marthLootFix PRIVATE selftest)
	target_compile_definitions(marthLootFix PRIVATE LOOTFIX_DEV_SELFTEST=1)
endif()

# Loads the finished DLL into a stand-in for the game. Linked away from the game's preferred address.
add_executable(LoadTest tests/LoadTest.cpp)
target_include_directories(LoadTest SYSTEM PRIVATE third_party/sfse)
target_compile_definitions(LoadTest PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(LoadTest PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/permissive-;/EHsc>")
target_link_options(LoadTest PRIVATE /BASE:0x7F0000000 /DYNAMICBASE:NO)
target_link_libraries(LoadTest PRIVATE shell32 ole32)

# Plays the other plugin that wants the mask vtable slot.
add_library(FakeEngineFixes SHARED tests/FakeEngineFixes.cpp)

if(LOOTFIX_PROBE)
	enable_language(ASM_MASM)
	add_library(marthLootFixProbe SHARED
		src/AddressLibrary.cpp
		src/Log.cpp
		src/PatchBytes.cpp
		src/PatchMemory.cpp
		src/probe/ProbeMain.cpp
		src/probe/Probes.cpp
		src/probe/ProbeSeats.cpp
		src/probe/Report.cpp
		src/probe/Stubs.asm
	)
	target_include_directories(marthLootFixProbe PRIVATE src src/probe)
	target_include_directories(marthLootFixProbe SYSTEM PRIVATE third_party/sfse)
	target_compile_definitions(marthLootFixProbe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
	target_compile_options(marthLootFixProbe PRIVATE ${LOOTFIX_WARNINGS})
	target_link_libraries(marthLootFixProbe PRIVATE shell32 ole32)

	# Runs the probe's stubs against a dummy function outside the game.
	add_executable(StubTest tests/probe/StubTest.cpp tests/probe/StubTestAsm.asm src/PatchBytes.cpp src/PatchMemory.cpp src/probe/Stubs.asm)
	target_include_directories(StubTest PRIVATE src src/probe)
	target_compile_definitions(StubTest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
	target_compile_options(StubTest PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/wd4324;/permissive-;/EHsc>")
endif()
