cmake_minimum_required(VERSION 3.16)
project(pbdump LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(pb_miniz STATIC
    third_party/miniz/miniz.c
    third_party/miniz/miniz_tdef.c
    third_party/miniz/miniz_tinfl.c
    third_party/miniz/miniz_zip.c
)
target_include_directories(pb_miniz PUBLIC third_party/miniz)

add_library(pb_core STATIC
    src/core/bytes.cpp
    src/core/cgbi.cpp
    src/core/cci_parser.cpp
    src/core/names.cpp
    src/core/package.cpp
)
target_include_directories(pb_core PUBLIC src third_party/miniz)
target_link_libraries(pb_core PUBLIC pb_miniz)
if(UNIX)
    target_compile_options(pb_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(pbdump src/pbdump.cpp)
target_link_libraries(pbdump PRIVATE pb_core pb_miniz)
if(UNIX)
    target_compile_options(pbdump PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(pbdump_smoke_test tests/smoke_test.cpp)
    target_link_libraries(pbdump_smoke_test PRIVATE pb_core pb_miniz)
    target_compile_definitions(pbdump_smoke_test PRIVATE PBDUMP_BIN="$<TARGET_FILE:pbdump>")
    add_test(NAME pbdump_smoke COMMAND pbdump_smoke_test)
endif()
