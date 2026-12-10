cmake_minimum_required(VERSION 3.20)
project(order_mesh CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
# -fno-omit-frame-pointer so perf call graphs are readable
add_compile_options(-Wall -Wextra -Wno-format-security -fno-omit-frame-pointer)

option(SANITIZE "Build with ASan+UBSan" OFF)
if(SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
endif()

find_path(BOOST_INCLUDE boost/asio.hpp REQUIRED)   # header-only Boost.Asio
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++ protobuf)
find_program(PROTOC protoc REQUIRED)
find_program(GRPC_CPP_PLUGIN grpc_cpp_plugin REQUIRED)

# ---- generated gRPC code + the gRPC link implementation ----
set(GEN ${CMAKE_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${GEN})
set(PROTO ${CMAKE_SOURCE_DIR}/src/proto/mesh.proto)
add_custom_command(
  OUTPUT ${GEN}/mesh.pb.cc ${GEN}/mesh.pb.h ${GEN}/mesh.grpc.pb.cc ${GEN}/mesh.grpc.pb.h
  COMMAND ${PROTOC} -I ${CMAKE_SOURCE_DIR}/src/proto --cpp_out=${GEN} --grpc_out=${GEN}
          --plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN} ${PROTO}
  DEPENDS ${PROTO})
add_library(meshlink STATIC src/common/grpc_link.cpp ${GEN}/mesh.pb.cc ${GEN}/mesh.grpc.pb.cc)
target_include_directories(meshlink PUBLIC ${GEN})
target_include_directories(meshlink SYSTEM PUBLIC ${BOOST_INCLUDE})
target_link_libraries(meshlink PUBLIC PkgConfig::GRPC Threads::Threads)
set_source_files_properties(${GEN}/mesh.pb.cc ${GEN}/mesh.grpc.pb.cc PROPERTIES COMPILE_OPTIONS "-w")

# ---- services ----
add_executable(gw src/gw/gw.cpp)
add_executable(risk src/risk/risk.cpp)
add_executable(matcher src/matcher/matcher.cpp)
foreach(t gw risk matcher)
  target_link_libraries(${t} PRIVATE meshlink)
endforeach()

add_executable(mdpub src/mdpub/mdpub.cpp)
target_include_directories(mdpub SYSTEM PRIVATE ${BOOST_INCLUDE})
target_link_libraries(mdpub PRIVATE Threads::Threads)

add_executable(loadgen src/loadgen/loadgen.cpp)
target_link_libraries(loadgen PRIVATE Threads::Threads)

add_executable(unit_tests tests/unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE Threads::Threads)

enable_testing()
add_test(NAME unit_tests COMMAND unit_tests)
