cmake_minimum_required(VERSION 3.20)
project(snxtl C)

# snxtl: the build-time translator. It feeds a guest AArch64 library to the ScarletNX
# recompiler the same way the Windows runtime does, and reports what came out. Phase 1's
# first question is whether the real game code translates at all, and how long it takes;
# emitting a linkable image is the step after.
find_package(ScarletNXRecompiler REQUIRED)

add_executable(snxtl main.c)
target_link_libraries(snxtl PRIVATE ScarletNX::recompiler)
if (MSVC)
    target_compile_options(snxtl PRIVATE /W3)
else()
    target_compile_options(snxtl PRIVATE -Wall -Wextra -O2)
endif()
