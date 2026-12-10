cmake_minimum_required(VERSION 3.15)

project(cbase
    VERSION 1.0.3
    DESCRIPTION "C 基础库：map/queue/mq/array/objpool/thread/log/codetime"
    LANGUAGES C)

option(CBASE_BUILD_TESTS "Build cbase test executables" OFF)

# ------------------------------------------------------------------------------
# 库目标
# ------------------------------------------------------------------------------
add_library(cbase
    src/array.c
    src/codetime.c
    src/log.c
    src/map.c
    src/mq.c
    src/objpool.c
    src/queue.c
)
add_library(cbase::cbase ALIAS cbase)

target_include_directories(cbase
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# 头文件用到 offsetof / 指定初始化器等，统一要求 C11
target_compile_features(cbase PUBLIC c_std_11)

# 可被链接进动态库
set_target_properties(cbase PROPERTIES POSITION_INDEPENDENT_CODE ON)

# 线程：Linux/macOS 链接 pthread，Windows 使用 Win32 API（threads::Threads 自动处理）
find_package(Threads REQUIRED)
target_link_libraries(cbase PUBLIC Threads::Threads)

# MSVC：源码为 UTF-8（含中文字符串字面量），必须显式声明输入/执行字符集
if(MSVC)
    target_compile_options(cbase PRIVATE /utf-8)
endif()

# ------------------------------------------------------------------------------
# 测试（默认关闭，消费方 fetch 时不构建）
# ------------------------------------------------------------------------------
if(CBASE_BUILD_TESTS)
    enable_testing()
    add_executable(cbase_test tests/test_all.c)
    target_link_libraries(cbase_test PRIVATE cbase)
    if(MSVC)
        target_compile_options(cbase_test PRIVATE /utf-8)
    endif()
    add_test(NAME cbase_test COMMAND cbase_test)
    add_executable(mq_conc tests/mq_conc.c)
    target_link_libraries(mq_conc PRIVATE cbase)
    if(MSVC)
        target_compile_options(mq_conc PRIVATE /utf-8)
    endif()
endif()

# ------------------------------------------------------------------------------
# 安装 / 导出（使 install 后可 find_package(cbase CONFIG REQUIRED)）
# ------------------------------------------------------------------------------
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS cbase
    EXPORT cbaseTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

set(CBASE_INSTALL_CMAKEDIR ${CMAKE_INSTALL_LIBDIR}/cmake/cbase)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/cbaseConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/cbaseConfig.cmake
    INSTALL_DESTINATION ${CBASE_INSTALL_CMAKEDIR}
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/cbaseConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(EXPORT cbaseTargets
    FILE cbaseTargets.cmake
    NAMESPACE cbase::
    DESTINATION ${CBASE_INSTALL_CMAKEDIR}
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/cbaseConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/cbaseConfigVersion.cmake
    DESTINATION ${CBASE_INSTALL_CMAKEDIR}
)
