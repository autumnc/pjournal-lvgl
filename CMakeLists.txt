cmake_minimum_required(VERSION 3.20)
project(pjournal_lvgl VERSION 1.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)

option(PJOURNAL_STATIC "Build a static executable" ON)
option(PJOURNAL_TARGET_ARM "Tune for target ARMv7 device" OFF)
if(PJOURNAL_TARGET_ARM)
    add_compile_options(-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard)
endif()
option(PJOURNAL_FCITX5 "Enable the fcitx5+rime input method backend" ON)
option(PJOURNAL_YONG "Enable the yong input method backend" ON)
option(PJOURNAL_RIME "Enable the direct librime input method backend" ON)
# yong 的源码树直接引用本地一份,不做 submodule、不 vendor。引擎(mb/*.c + llib/*.c)
# 静态链进主程序,不走 dlopen 设备上那个 libmb.so。
set(PJOURNAL_YONG_DIR "/home/ywz/yong" CACHE PATH "yong source tree")
# 设备上的 yong 数据目录(词库/表);x86 本机试的时候用同名环境变量顶掉。
set(PJOURNAL_YONG_DATA "/root/yong" CACHE STRING "yong data dir on the target")

# 目标 rootfs:交叉编译时 glib/gio 和 librime 的动态库都从这里取。
if(CMAKE_CROSSCOMPILING)
    set(PJOURNAL_SYSROOT "/home/ywz/void/rootfs" CACHE PATH
        "Target rootfs providing dynamic libraries")
    set(_PJOURNAL_RIME_INCLUDE_DEFAULT "/home/ywz/rime-build/librime-1.17.0/src")
    set(_PJOURNAL_RIME_LIB_DEFAULT "${PJOURNAL_SYSROOT}/usr/lib/librime.so.1.17.0")
else()
    set(_PJOURNAL_RIME_INCLUDE_DEFAULT "/usr/include")
    set(_PJOURNAL_RIME_LIB_DEFAULT "/usr/lib/librime.so")
endif()
set(PJOURNAL_RIME_INCLUDE_DIR "${_PJOURNAL_RIME_INCLUDE_DEFAULT}" CACHE PATH
    "librime public headers (rime_api.h)")
set(PJOURNAL_RIME_LIBRARY "${_PJOURNAL_RIME_LIB_DEFAULT}" CACHE FILEPATH
    "librime shared library")
if(PJOURNAL_RIME)
    if(NOT EXISTS "${PJOURNAL_RIME_INCLUDE_DIR}/rime_api.h")
        message(STATUS "rime 直连后端关闭(${PJOURNAL_RIME_INCLUDE_DIR}/rime_api.h 不存在)")
        set(PJOURNAL_RIME OFF)
    elseif(NOT EXISTS "${PJOURNAL_RIME_LIBRARY}")
        message(STATUS "rime 直连后端关闭(${PJOURNAL_RIME_LIBRARY} 不存在)")
        set(PJOURNAL_RIME OFF)
    endif()
endif()
# 动态链接 librime 后,主程序和 glibc/libstdc++ 也变成运行时解析。主机自带交叉
# 工具链的 glibc(2.43)比设备(2.41)新,直接链会生成设备跑不起来的二进制。
# 要求交叉构建显式给 -DCMAKE_SYSROOT=<目标 rootfs>,否则宁可不启用 rime,
# 让老的纯静态 build-arm 流程保持原样。
if(CMAKE_CROSSCOMPILING AND PJOURNAL_RIME AND NOT CMAKE_SYSROOT)
    message(STATUS "rime 直连后端关闭(交叉编译需 -DCMAKE_SYSROOT=${PJOURNAL_SYSROOT})")
    set(PJOURNAL_RIME OFF)
endif()
# 设备上只有动态 librime,要链它就不能再 -static。
if(PJOURNAL_RIME AND PJOURNAL_STATIC)
    message(STATUS "rime 直连后端使用动态 librime:本次构建关闭 PJOURNAL_STATIC")
    set(PJOURNAL_STATIC OFF)
endif()

# 交叉编译时 glib/gio 用目标 rootfs 里那套(包含 .a),不能用主机的 pkg-config。
# rootfs 里的 usr/lib32 就是 usr/lib,所以 pc 文件里的 -L/usr/lib32 也指得对。
if(PJOURNAL_FCITX5)
    find_package(PkgConfig REQUIRED)
    if(CMAKE_CROSSCOMPILING)
        if(NOT EXISTS "${PJOURNAL_SYSROOT}/usr/lib/pkgconfig/gio-2.0.pc")
            message(FATAL_ERROR "PJOURNAL_SYSROOT=${PJOURNAL_SYSROOT} 里没有 gio-2.0.pc")
        endif()
        set(ENV{PKG_CONFIG_SYSROOT_DIR} "${PJOURNAL_SYSROOT}")
        set(ENV{PKG_CONFIG_LIBDIR}
            "${PJOURNAL_SYSROOT}/usr/lib/pkgconfig:${PJOURNAL_SYSROOT}/usr/share/pkgconfig")
    endif()
    pkg_check_modules(GIO2 REQUIRED IMPORTED_TARGET gio-2.0)
endif()

function(pjournal_embed_binary src name)
    set(sfile "${CMAKE_CURRENT_BINARY_DIR}/${name}.S")
    file(WRITE "${sfile}"
        "    .section .rodata\n"
        "    .global _binary_${name}_start\n"
        "    .global _binary_${name}_end\n"
        "    .balign 16\n"
        "_binary_${name}_start:\n"
        "    .incbin \"${src}\"\n"
        "_binary_${name}_end:\n"
        "    .balign 1\n"
        "    .section .note.GNU-stack,\"\",%progbits\n")
    add_custom_command(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${name}.o"
        COMMAND ${CMAKE_C_COMPILER} -c "${sfile}" -o "${CMAKE_CURRENT_BINARY_DIR}/${name}.o"
        DEPENDS "${src}" "${sfile}"
        VERBATIM
    )
    set(PJOURNAL_EMBED_OBJS ${PJOURNAL_EMBED_OBJS} "${CMAKE_CURRENT_BINARY_DIR}/${name}.o" PARENT_SCOPE)
endfunction()

set(PJOURNAL_EMBED_OBJS)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/port/esp32_main/ime/ime_table_pinyin.bin ime_table_pinyin_bin)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/port/esp32_main/ime/liangfen.bin liangfen_bin)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/port/esp32_main/ime/english_words.txt english_words_txt)
# 内置默认模板:首次启动 ~/Templates 不存在时播种(journal_template.cpp 引用)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/Templates/子弹笔记日记.md pj_tpl0)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/Templates/晨间日记.md pj_tpl1)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/Templates/极简日记模板.md pj_tpl2)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/Templates/项目学习日记.md pj_tpl3)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/Templates/马伯庸日记模板.md pj_tpl4)
pjournal_embed_binary(${CMAKE_CURRENT_SOURCE_DIR}/Templates/马伯庸日记模板-紧凑.md pj_tpl5)

add_compile_definitions(LV_CONF_INCLUDE_SIMPLE)
include_directories(${CMAKE_CURRENT_SOURCE_DIR})

set(FT_DISABLE_ZLIB TRUE CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 TRUE CACHE BOOL "" FORCE)
# CBDT/CBLC 彩色 emoji(NotoColorEmoji)的位图是 PNG 压缩的,关掉 PNG 就解不出来。
set(FT_DISABLE_PNG FALSE CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ TRUE CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI TRUE CACHE BOOL "" FORCE)
add_subdirectory(third_party/freetype EXCLUDE_FROM_ALL)

add_subdirectory(third_party/lvgl EXCLUDE_FROM_ALL)
target_include_directories(lvgl PUBLIC third_party/freetype/include)

# yong 引擎 + 桥接层。单独一个静态库,是因为那 42 个老 C 文件要一整套自己的编译选项和
# include 路径(-fms-extensions / -include stdint.h / 一堆 yong 目录),蹭到主程序上会
# 污染其它文件。库不存在时 linux_ime.cpp 走「没有 yong 后端」那条分支。
if(PJOURNAL_YONG AND EXISTS "${PJOURNAL_YONG_DIR}/include/yong.h")
    file(GLOB PJOURNAL_YONG_LLIB "${PJOURNAL_YONG_DIR}/llib/*.c")
    set(PJOURNAL_YONG_MB
        mb/mb.c mb/face.c mb/learn.c mb/assoc.c mb/pyzip.c mb/fuzzy.c
        mb/cset.c mb/sentence.c mb/tools.c mb/correct.c
        common/pinyin.c common/trie.c
        # 拆字(笔画)辅助引擎。它 include 了 common/common.h,靠下面的 CFG_NO_GLIB 绕开 glib
        common/bihua.c)
    foreach(f ${PJOURNAL_YONG_MB})
        list(APPEND PJOURNAL_YONG_ENGINE "${PJOURNAL_YONG_DIR}/${f}")
    endforeach()
    add_library(pjournal_yong STATIC
        ${PJOURNAL_YONG_LLIB}
        ${PJOURNAL_YONG_ENGINE}
        src/yong_bridge.c
        src/yong_bihua_compat.c
        src/yong_s2t.c
        src/yong_ime.cpp)
    # 这两个文件 include 的是 yong 的 common/common.h(glib 只在没定义 CFG_NO_GLIB 时拉进来),
    # 顺带它们要的 y_im_* / YongGetPunc 就是 yong_bihua_compat.c 里那份
    set_source_files_properties(
        "${PJOURNAL_YONG_DIR}/common/bihua.c" src/yong_bihua_compat.c
        PROPERTIES COMPILE_OPTIONS "-DCFG_NO_GLIB")
    target_include_directories(pjournal_yong PUBLIC include)
    target_include_directories(pjournal_yong PRIVATE
        "${PJOURNAL_YONG_DIR}"
        "${PJOURNAL_YONG_DIR}/include"
        "${PJOURNAL_YONG_DIR}/common"
        "${PJOURNAL_YONG_DIR}/llib"
        "${PJOURNAL_YONG_DIR}/mb"
        # src/yong_ime.cpp 的英文代理要调内置输入法(IME.h)
        "${CMAKE_CURRENT_SOURCE_DIR}/port/esp32_main"
        "${CMAKE_CURRENT_SOURCE_DIR}/port/esp32_main/ime")
    target_compile_options(pjournal_yong PRIVATE
        -fms-extensions -fno-strict-aliasing -D_GNU_SOURCE -w
        # 一个 SHELL: 元素,不然 CMake 会把两个 -include 去重拼成 "-include a b"
        "SHELL:-include stdint.h -include stdbool.h")
    target_compile_definitions(pjournal_yong PUBLIC
        PJOURNAL_HAS_YONG PJOURNAL_YONG_DATA="${PJOURNAL_YONG_DATA}")
    set_target_properties(pjournal_yong PROPERTIES C_STANDARD 11)
else()
    message(STATUS "yong 后端关闭(${PJOURNAL_YONG_DIR}/include/yong.h 不存在)")
endif()

add_executable(pjournal-lvgl
    src/main.cpp
    src/safe_file.cpp
    src/process_utils.cpp
    src/hash_utils.cpp
    src/esp32_compat.cpp
    src/settings.cpp
    src/backlight.cpp
    src/journal_storage.cpp
    src/journal_template.cpp
    src/weather_client.cpp
    src/markdown.cpp
    src/vertical_layout.cpp
    src/outline_model.cpp
    src/font_manager.cpp
    src/wifi_manager.cpp
    src/webdav_sync.cpp
    src/file_manager_server.cpp
    src/app_ui.cpp
    src/clip_history.cpp
    src/clip_web.cpp
    src/text_utils.cpp
    src/flomo_http.cpp
    src/flomo_api.cpp
    src/flomo_db.cpp
    src/flomo_sync.cpp
    src/flomo_screen.cpp
    src/term_vt.cpp
    src/term_sixel.cpp
    src/term_theme.cpp
    src/term_settings.cpp
    src/term_settings_ui.cpp
    src/term_ui.cpp
    src/term_pty.cpp
    src/term_keys.cpp
    src/terminal_screen.cpp
    src/linux_ime.cpp
    src/linux_input.cpp
    src/linux_console.cpp
    src/fcitx5_ime.cpp
    port/esp32_main/json_utils.cpp
    port/esp32_main/json_parser.cpp
    port/esp32_main/ime/IME.cpp
    port/esp32_main/ime/yong_pinyin.cpp
    port/esp32_main/ime/yong_dict.cpp
    ${PJOURNAL_EMBED_OBJS}
)

target_include_directories(pjournal-lvgl PRIVATE include third_party/freetype/include port/esp32_main port/esp32_main/ime)
target_link_libraries(pjournal-lvgl PRIVATE lvgl freetype m pthread)

# 直连 librime:走设备上那份动态库(静态 .a 缺一堆依赖)。动态链接后主程序
# 也不再能 -static,上面已经强制关掉 PJOURNAL_STATIC。
if(PJOURNAL_RIME)
    target_sources(pjournal-lvgl PRIVATE src/rime_ime.cpp)
    target_compile_definitions(pjournal-lvgl PRIVATE PJOURNAL_HAS_RIME)
    target_include_directories(pjournal-lvgl PRIVATE ${PJOURNAL_RIME_INCLUDE_DIR})
    target_link_libraries(pjournal-lvgl PRIVATE ${PJOURNAL_RIME_LIBRARY})
    if(CMAKE_CROSSCOMPILING)
        # librime 自己还带 yaml-cpp/leveldb/marisa/opencc/glog 等依赖,链接器和
        # 运行时都得从目标 rootfs 里找,别落到主机的同名库上。
        target_link_directories(pjournal-lvgl PRIVATE
            ${PJOURNAL_SYSROOT}/usr/lib ${PJOURNAL_SYSROOT}/lib)
        target_link_options(pjournal-lvgl PRIVATE
            "-Wl,-rpath-link,${PJOURNAL_SYSROOT}/usr/lib"
            "-Wl,-rpath-link,${PJOURNAL_SYSROOT}/lib")
    endif()
endif()

if(TARGET pjournal_yong)
    target_link_libraries(pjournal-lvgl PRIVATE pjournal_yong)
endif()

if(PJOURNAL_FCITX5)
    target_include_directories(pjournal-lvgl PRIVATE ${GIO2_INCLUDE_DIRS})
    if(PJOURNAL_STATIC)
        # glib/gobject/gio/gmodule 互相有循环依赖,静态链必须套 start-group
        target_link_libraries(pjournal-lvgl PRIVATE
            -Wl,--start-group ${GIO2_STATIC_LDFLAGS} -Wl,--end-group)
    else()
        target_link_libraries(pjournal-lvgl PRIVATE PkgConfig::GIO2)
    endif()
endif()

target_compile_options(pjournal-lvgl PRIVATE -Wall -Wextra -Wno-unused-parameter)
# lv_blend_neon.S 没写 .note.GNU-stack,显式标记非可执行栈避免链接器告警
target_link_options(pjournal-lvgl PRIVATE -Wl,-z,noexecstack)

if(PJOURNAL_STATIC)
    target_link_options(pjournal-lvgl PRIVATE -static -static-libgcc -static-libstdc++)
endif()

install(TARGETS pjournal-lvgl RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    add_executable(pjournal-tests
        tests/test_utils.cpp
        src/clip_history.cpp
        src/hash_utils.cpp
        src/journal_storage.cpp
        src/journal_template.cpp
        src/weather_client.cpp
        src/outline_model.cpp
        src/process_utils.cpp
        src/safe_file.cpp
        src/esp32_compat.cpp
        src/settings.cpp
        src/text_utils.cpp
        src/flomo_http.cpp
        src/flomo_api.cpp
        src/flomo_db.cpp
        src/term_vt.cpp
        src/term_sixel.cpp
        src/term_theme.cpp
        src/term_settings.cpp
        src/term_keys.cpp
        port/esp32_main/json_utils.cpp
        port/esp32_main/json_parser.cpp
        ${PJOURNAL_EMBED_OBJS}
    )
    target_include_directories(pjournal-tests PRIVATE include port/esp32_main)
    target_compile_options(pjournal-tests PRIVATE -Wall -Wextra -Wno-unused-parameter)
    add_test(NAME pjournal-tests COMMAND pjournal-tests)
endif()
