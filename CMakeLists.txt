cmake_minimum_required(VERSION 3.15)

project(cbase
    VERSION 1.0.6
    DESCRIPTION "C 基础库：map/queue/mq/array/objpool/thread/log/dump/httpserver/codetime"
    LANGUAGES C)

option(CBASE_BUILD_TESTS "Build cbase test executables" OFF)

# ------------------------------------------------------------------------------
# 库目标
# ------------------------------------------------------------------------------
add_library(cbase
    src/array.c
    src/bigint.c
    src/codetime.c
    src/datetime.c
    src/dump.c
    src/httpserver.c
    src/log.c
    src/map.c
    src/mq.c
    src/objpool.c
    src/queue.c
    src/spsc.c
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

# Windows：崩溃转储 DbgHelp（系统库，MiniDumpWriteDump）+ httpserver Winsock
if(WIN32)
    target_link_libraries(cbase PUBLIC dbghelp ws2_32)
endif()

# MSVC：源码为 UTF-8（含中文字符串字面量），必须显式声明输入/执行字符集
if(MSVC)
    target_compile_options(cbase PRIVATE /utf-8)
endif()

# ------------------------------------------------------------------------------
# 测试（默认关闭，消费方 fetch 时不构建）
# ------------------------------------------------------------------------------
if(CBASE_BUILD_TESTS)
    enable_testing()
    # 三件套：冒烟（smoke）+ 白盒（whitebox）+ 集成（cbase_test 单元、mq_conc/mq44 并发、log_conc 日志并发）
    # 时钟行为（clock_test，含 sema_wait_time MONOTONIC/REALTIME 口径）
    add_executable(cbase_test tests/test_all.c) # 单元测试 27 项
    target_link_libraries(cbase_test PRIVATE cbase)
    add_test(NAME cbase_test COMMAND cbase_test)
    foreach(t
        mq_conc         # 4P4C 并发队列契约
        mq44            # mq_pop 宏死锁回归（无花括号消费者）
        smoke           # 冒烟测试
        whitebox        # 白盒测试（内部不变量）
        log_conc        # 日志并发一致性（ERROR 直写契约）
        log_test        # 日志行为（缓冲/ERROR 刷盘/轮转/lock 回调/atexit）
        clock_test      # 时钟 API 行为（超时精度/提前唤醒/跨秒进位）
        bigint_test     # 高精度大整数（uint64 对拍/恒等式/阶乘/错误码）
        spsc_test       # SPSC 无锁环形缓冲（边界/跨界拒绝/双线程 seq 压测）
        sort_test       # 泛型排序（asc/desc 按值 + cmp 强类型，对拍 qsort）
        datetime_test   # UTC 日期时间（timegm 对拍/闰日/外推/format 模板）
        dump_test       # 崩溃转储（快照/子进程崩溃自动转储/轮转/默认关闭/递归建目录）
        httpserver_test # HTTP 接入服务器（绑定/路由/中间件/解析/响应/接管/上限/exitflag）
    )
        add_executable(${t} tests/${t}.c)
        target_link_libraries(${t} PRIVATE cbase)
        add_test(NAME ${t} COMMAND ${t})
    endforeach()
    if(MSVC)
        foreach(t cbase_test mq_conc mq44 smoke whitebox log_conc log_test clock_test bigint_test spsc_test sort_test datetime_test dump_test httpserver_test)
            target_compile_options(${t} PRIVATE /utf-8)
        endforeach()
    endif()

    # 基准测试：手动运行，不进 ctest（数值随负载波动，不判通过/失败）
    add_executable(bench tests/bench.c)
    target_link_libraries(bench PRIVATE cbase)
    add_executable(step_test tests/step_test.c)  # 手动: sudo ./step_test（需 root 做时钟阶跃）
    target_link_libraries(step_test PRIVATE cbase)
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
