# AI-assisted (Claude, Anthropic).

file(GLOB SOURCES "src/*.h" "src/*.cpp" "res/*.rc")
set(TARGET Threema)
include(${CMAKE_SOURCE_DIR}/cmake/plugin.cmake)

# Build the Rust bridge (libthreema) with cargo
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
	set(RUST_TARGET x86_64-pc-windows-msvc)
else()
	set(RUST_TARGET i686-pc-windows-msvc)
endif()
set(RUST_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/bridge/target/${RUST_TARGET}/release)

# Locate cargo even if the IDE was started before Rust was installed (PATH not yet updated)
find_program(CARGO_EXE cargo HINTS "$ENV{CARGO_HOME}/bin" "$ENV{USERPROFILE}/.cargo/bin")
if(NOT CARGO_EXE)
	message(FATAL_ERROR "Rust (cargo) was not found. Install Rust with the MSVC toolchain from https://rustup.rs and restart the IDE.")
endif()
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libthreema/lib/Cargo.toml")
	message(FATAL_ERROR "libthreema is missing. Run protocols/Threema/fetch_libthreema.cmd once.")
endif()

add_custom_target(threema_bridge
	COMMAND "${CARGO_EXE}" build --release --target ${RUST_TARGET}
	WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bridge
	COMMENT "Building Rust bridge (libthreema)")
add_dependencies(${TARGET} threema_bridge)

target_link_directories(${TARGET} PRIVATE ${RUST_LIB_DIR})
target_link_libraries(${TARGET} libjson libqrencode)
set_target_properties(${TARGET} PROPERTIES COMPILE_FLAGS "/std:c++17")

# Status icon pack (Icons\proto_Threema.dll)
add_subdirectory(proto_threema)
