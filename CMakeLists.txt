cmake_minimum_required(VERSION 3.16)
project(nanozip_reconstruction LANGUAGES CXX)

# Without this a plain `cmake -B build` emits NO optimisation flag at all, and
# the binary comes out four to five times slower than the released one (measured:
# 27.1 s against 5.7 s decoding the same 29 MB `-cO` archive, where the original
# takes 5.7 s). Reported from the field by someone who built the 32-bit target
# himself and found it 4x slower than the published .exe. An explicit
# -DCMAKE_BUILD_TYPE=... on the command line still wins.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(RECON_SOURCES
    src/main.cpp
    src/sfx_cli.cpp
    src/nz_xp_compat.cpp
    src/nz_threads.cpp
    src/sfx_archive.cpp
    src/linux32_cm_map.cpp
    src/lzpf_arith.cpp
    src/nz_lzpf_encoder.cpp
    src/nz_lzpf_audio_enc.cpp
    src/nz_lzpf_image_enc.cpp
    src/nz_lzhd_encoder.cpp
    src/nz_lzhd_text.cpp
    src/nz_optimum_text.cpp
    src/nz_optimum_seg.cpp
    src/nz_optimum_param1.cpp
    src/nz_lzhds_encoder.cpp
    src/nz_lzhd_parallel.cpp
    src/nz_cm.cpp
    src/nz_cd_tokens.cpp
    src/nz_cd_texttransform_dict.cpp
    src/nz_lzhds.cpp
    src/nz_text_transform.cpp
    src/nz_tt_chess.cpp
    src/nz_postfilter.cpp
    src/nz_bwt.cpp
    src/nz_pool_shadow.cpp
    src/nz_audio.cpp
    src/nz_exefilter.cpp
    src/nz_texttransform_num.cpp
    src/nz_optimum_lz.cpp
    src/nz_optimum_lz_parser.cpp
    src/nz_optimum2_lz_parser.cpp
    src/nz_optimum_lz_tables.cpp
    src/nz_optimum2_lz.cpp
    src/nz_optimum2_lz_tables.cpp
    src/nz_selfcheck_crc.cpp
)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/bin)

add_executable(nz-re ${RECON_SOURCES})

target_include_directories(nz-re PRIVATE include)

if(MSVC)
    target_compile_options(nz-re PRIVATE /W4)
else()
    # Large-file support: without it a 32-bit build's off_t is 32 bits, so
    # fstat/mmap cannot describe an archive over 2 GB and the windowed reader
    # never opens one. Harmless on 64-bit, where off_t is already 64 bits.
    add_compile_definitions(_FILE_OFFSET_BITS=64)
    target_compile_options(nz-re PRIVATE -Wall -Wextra -Wpedantic)
endif()

# A 32-bit Windows build is marked large-address-aware, as the original's 32-bit
# nz.exe is: on 64-bit Windows it then has 4 GB of address space instead of 2,
# which large -m settings (e.g. `a -cc -m1500m`) need.
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    if(MSVC)
        target_link_options(nz-re PRIVATE /LARGEADDRESSAWARE)
    else()
        target_link_options(nz-re PRIVATE -Wl,--large-address-aware)
    endif()
endif()

# Optional unit-test binary for the lzpf arith primitives.
add_executable(test_lzpf_arith
    tests/test_lzpf_arith.cpp
    src/lzpf_arith.cpp
    src/nz_cd_tokens.cpp
    src/nz_cd_texttransform_dict.cpp
    src/nz_lzhds.cpp
    # nz_cd_tokens' text pipeline calls the shared tt 0x40 transform, which
    # lives in its own dependency-free unit for exactly this reason
    src/nz_tt_chess.cpp
    # ... and the tt 0x04 html transform, which the -cd pipeline dispatches too
    src/nz_text_transform.cpp
    # nz_cd_tokens' 0xf sub-chunk runs the image model (nz_audio.cpp), whose
    # bit-count model is seeded from nz_cm's shared LUT
    src/nz_audio.cpp
    src/nz_cm.cpp
)
target_include_directories(test_lzpf_arith PRIVATE include)
if(NOT MSVC)
    target_compile_options(test_lzpf_arith PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Standalone isolation test for the -co (nz_optimum1) LZ/CM engine port,
# validated against captured golden vectors before being wired into the live
# dispatcher.
add_executable(test_optimum_lz
    tests/test_optimum_lz.cpp
    src/nz_optimum_lz.cpp
    src/nz_optimum_lz_parser.cpp
    src/nz_optimum_lz_tables.cpp
    src/nz_optimum_seg.cpp
    src/nz_cm.cpp
)
target_include_directories(test_optimum_lz PRIVATE include)
if(NOT MSVC)
    target_compile_options(test_optimum_lz PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Standalone isolation test for the -cO (nz_optimum2) LZ/CM engine port,
# validated against captured golden vectors before being wired into the live
# dispatcher (mirrors test_optimum_lz's own convention).
add_executable(test_optimum2_lz
    tests/test_optimum2_lz.cpp
    src/nz_optimum2_lz.cpp
    src/nz_optimum2_lz_parser.cpp
    src/nz_optimum2_lz_tables.cpp
    src/nz_selfcheck_crc.cpp
    src/nz_optimum_lz.cpp
    src/nz_optimum_lz_parser.cpp
    src/nz_optimum_lz_tables.cpp
    src/nz_optimum_seg.cpp
    src/nz_cm.cpp
)
target_include_directories(test_optimum2_lz PRIVATE include)
if(NOT MSVC)
    target_compile_options(test_optimum2_lz PRIVATE -Wall -Wextra -Wpedantic)
endif()

# The -co text detector against golden values read out of the original binary.
# The fixtures are generated by the test itself (`--dump <dir>` writes them out,
# which is how the goldens were captured), so it needs no data files.
# The detector reaches the -cd text tables, which sit in the decoder's own
# translation units, so the whole tree links in -- minus main.cpp, whose place
# the test itself takes.
set(RECON_SOURCES_NO_MAIN ${RECON_SOURCES})
list(REMOVE_ITEM RECON_SOURCES_NO_MAIN src/main.cpp)
add_executable(test_co_textdetect
    tests/test_co_textdetect.cpp
    ${RECON_SOURCES_NO_MAIN}
)
target_include_directories(test_co_textdetect PRIVATE include)
find_package(Threads REQUIRED)
target_link_libraries(test_co_textdetect PRIVATE Threads::Threads)

# The -co text transforms' forward passes against the original's side streams
# and per-step output, on the same generated fixtures.
add_executable(test_co_texttransform
    tests/test_co_texttransform.cpp
    ${RECON_SOURCES_NO_MAIN}
)
target_include_directories(test_co_texttransform PRIVATE include)
target_link_libraries(test_co_texttransform PRIVATE Threads::Threads)

# param1 (the -co AddBytes delta filter): encoder <-> decoder round trip.
add_executable(test_co_param1
    tests/test_co_param1.cpp
    ${RECON_SOURCES_NO_MAIN}
)
target_include_directories(test_co_param1 PRIVATE include)
target_link_libraries(test_co_param1 PRIVATE Threads::Threads)

# the forward BWT: the rotation sort against its own definition, both routes.
add_executable(test_bwt_transform
    tests/test_bwt_transform.cpp
    ${RECON_SOURCES_NO_MAIN}
)
target_include_directories(test_bwt_transform PRIVATE include)
target_link_libraries(test_bwt_transform PRIVATE Threads::Threads)

# dece (the -co exe filter): encoder <-> decoder round trip.
add_executable(test_co_dece
    tests/test_co_dece.cpp
    ${RECON_SOURCES_NO_MAIN}
)
target_include_directories(test_co_dece PRIVATE include)
target_link_libraries(test_co_dece PRIVATE Threads::Threads)
