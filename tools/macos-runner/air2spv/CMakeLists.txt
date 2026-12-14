# AIR (Apple Metal LLVM bitcode) -> SPIR-V, reusing dxil-spirv's LLVM-subset reader, SPIR-V builder and
# CFG structurizer (https://github.com/HansKristian-Work/dxil-spirv, MIT).
cmake_minimum_required(VERSION 3.16)
project(air2spv CXX)
set(CMAKE_CXX_STANDARD 14)
set(DXIL_SPIRV "" CACHE PATH "dxil-spirv checkout (README.md)")
set(D ${DXIL_SPIRV})
if (MSVC)
  add_compile_options(/D_CRT_SECURE_NO_WARNINGS /wd4996 /wd4244 /wd4267 /wd4309 /wd4005 /DNOMINMAX /EHsc)
else()
  add_compile_options(-Wall -Wno-unused-parameter -Wno-missing-field-initializers -fno-exceptions -fno-rtti)
endif()
add_compile_definitions(HAVE_LLVMBC AMD_EXTENSIONS)
include_directories(${D} ${D}/bc ${D}/util ${D}/debug ${D}/third_party/bc-decoder ${D}/third_party/glslang-spirv
                    ${D}/third_party/spirv-headers/include/spirv/unified1)
set(DX_SRC
  ${D}/util/thread_local_allocator.cpp ${D}/debug/logging.cpp
  ${D}/third_party/bc-decoder/llvm_decoder.cpp ${D}/third_party/glslang-spirv/SpvBuilder.cpp
  ${D}/bc/value.cpp ${D}/bc/instruction.cpp ${D}/bc/function.cpp ${D}/bc/context.cpp ${D}/bc/type.cpp
  ${D}/bc/module.cpp ${D}/bc/metadata.cpp ${D}/bc/disassembler.cpp
  ${D}/spirv_module.cpp ${D}/spirv_module_instrumentation.cpp ${D}/descriptor_qa.cpp
  ${D}/cfg_structurizer.cpp ${D}/cfg_structurizer_debug.cpp ${D}/cfg_structurizer_operations.cpp
  ${D}/cfg_structurizer_passes.cpp ${D}/cfg_structurizer_traversal.cpp ${D}/node.cpp ${D}/node_pool.cpp)
add_library(dxspv STATIC ${DX_SRC})
add_library(air2spv STATIC air_converter.cpp)
target_link_libraries(air2spv PUBLIC dxspv)
