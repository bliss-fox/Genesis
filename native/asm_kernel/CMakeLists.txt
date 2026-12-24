cmake_minimum_required(VERSION 3.24)
project(asm_kernel VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# LGPL-2.1 Compliance: OpenCASCADE & OndselSolver MUST be linked dynamically (.dll / .so)
# ADR-001: Header-only Eigen3 (MPL-2.0) + ShmWriter compile out-of-the-box with zero external DLLs!
option(ASM_KERNEL_WITH_OCCT "Enable OpenCASCADE 7.9 B-Rep kernel integration" OFF)
option(ASM_KERNEL_WITH_EIGEN "Enable Eigen3 QR/SVD virtual constraint reduction (M2, MPL-2.0 header-only)" ON)
option(ASM_KERNEL_WITH_ONDSEL "Enable in-memory OndselSolver kinematics (M2, LGPL-2.1 DLL)" OFF)
option(ASM_KERNEL_WITH_COAL "Enable Coal (HPP-FCL) BVH broadphase & CCD (M2, BSD)" OFF)
option(ASM_KERNEL_WITH_CHRONO "Enable Project Chrono + Chrono::Cascade L4-A dynamics (M3, BSD-3)" OFF)

find_package(Python 3.12 REQUIRED COMPONENTS Interpreter Development.Module)
find_package(nanobind CONFIG REQUIRED)

set(ASM_KERNEL_SOURCES
    src/shm_writer.cpp
    src/brep_kernel.cpp
    src/l2_svd_reducer.cpp
    src/l3_coal_checker.cpp
    src/l4a_chrono_dynamics.cpp
    src/bindings.cpp
)

nanobind_add_module(asm_kernel STABLE_ABI ${ASM_KERNEL_SOURCES})

target_include_directories(asm_kernel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(ASM_KERNEL_WITH_OCCT)
    find_package(OpenCASCADE REQUIRED)
    target_compile_definitions(asm_kernel PRIVATE ASM_KERNEL_HAS_OCCT=1)
    target_include_directories(asm_kernel PRIVATE ${OpenCASCADE_INCLUDE_DIR})
    target_link_libraries(asm_kernel PRIVATE
        TKernel
        TKMath
        TKG2d
        TKG3d
        TKGeomBase
        TKBRep
        TKGeomAlgo
        TKTopAlgo
        TKPrim
        TKBO
        TKFillet
        TKMesh
        TKShHealing
        TKXSBase
        TKDESTEP
    )
endif()

if(ASM_KERNEL_WITH_EIGEN)
    find_package(Eigen3 QUIET NO_MODULE)
    if(NOT Eigen3_FOUND)
        include(FetchContent)
        set(EIGEN_BUILD_DOC OFF CACHE BOOL "" FORCE)
        set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
        set(EIGEN_BUILD_PKGCONFIG OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            eigen3_headers
            URL https://gitlab.com/libeigen/eigen/-/archive/3.4.0/eigen-3.4.0.tar.gz
            URL_HASH SHA256=8586084f71f9bde545ee7fa6d00288b264a2b7ac3607b974e54d13e7162c1c72
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        FetchContent_GetProperties(eigen3_headers)
        if(NOT eigen3_headers_POPULATED)
            FetchContent_Populate(eigen3_headers)
        endif()
        add_library(asm_eigen_headers INTERFACE)
        target_include_directories(asm_eigen_headers INTERFACE ${eigen3_headers_SOURCE_DIR})
        target_compile_definitions(asm_kernel PRIVATE ASM_KERNEL_HAS_EIGEN=1)
        target_link_libraries(asm_kernel PRIVATE asm_eigen_headers)
    else()
        target_compile_definitions(asm_kernel PRIVATE ASM_KERNEL_HAS_EIGEN=1)
        target_link_libraries(asm_kernel PRIVATE Eigen3::Eigen)
    endif()
endif()

if(ASM_KERNEL_WITH_ONDSEL)
    find_package(OndselSolver REQUIRED)
    target_compile_definitions(asm_kernel PRIVATE ASM_KERNEL_HAS_ONDSEL=1)
    target_link_libraries(asm_kernel PRIVATE OndselSolver::OndselSolver)
endif()

if(ASM_KERNEL_WITH_COAL)
    find_package(coal REQUIRED)
    target_compile_definitions(asm_kernel PRIVATE ASM_KERNEL_HAS_COAL=1)
    target_link_libraries(asm_kernel PRIVATE coal::coal)
endif()

if(ASM_KERNEL_WITH_CHRONO)
    find_package(Chrono CONFIG REQUIRED COMPONENTS Cascade)
    target_compile_definitions(asm_kernel PRIVATE ASM_KERNEL_HAS_CHRONO=1)
    target_link_libraries(asm_kernel PRIVATE ${CHRONO_LIBRARIES})
endif()

if(MSVC)
    target_compile_definitions(asm_kernel PRIVATE NOMINMAX)
    target_compile_options(asm_kernel PRIVATE /W4 /O2 /EHsc /bigobj)
else()
    target_compile_options(asm_kernel PRIVATE -Wall -Wextra -O3)
endif()

install(TARGETS asm_kernel LIBRARY DESTINATION packages/engine/src)
