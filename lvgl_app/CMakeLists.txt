cmake_minimum_required(VERSION 3.8)
project(my_lvgl_app C)

# 1. 强制指定交叉编译器（一定要看准这个路径）
set(CMAKE_C_COMPILER /opt/arm-buildroot-linux-gnueabihf_sdk-buildroot/bin/arm-buildroot-linux-gnueabihf-gcc)
set(CMAKE_CXX_COMPILER /opt/arm-buildroot-linux-gnueabihf_sdk-buildroot/bin/arm-buildroot-linux-gnueabihf-g++)

# 2. 指定 sysroot
set(CMAKE_SYSROOT /opt/arm-buildroot-linux-gnueabihf_sdk-buildroot/arm-buildroot-linux-gnueabihf/sysroot)

# 3. 添加头文件路径
include_directories(
    ${CMAKE_SYSROOT}/usr/include
    ${CMAKE_SYSROOT}/usr/include/lvgl
    ${CMAKE_SYSROOT}/usr/include/libevdev-1.0  # <--- 专门给 evdev.h 指路
    ${PROJECT_SOURCE_DIR}                       # <--- 让 evdev.c 能找到 main.h
)

# 与 SDK demo 一致（demo 的 CMakeCache 显示 LV_DRV_USE_RKADK=1）：
# 开 RKADK 显示后端时会同时打开 USE_EVDEV，触摸输入才会被创建
add_definitions(-DUSE_RKADK=1)
add_definitions(-DUSE_EVDEV=1)

# 4. 添加源码（加入 evdev.c）
add_executable(my_lvgl_app main.c lv_port_disp.c lv_port_indev.c evdev.c my_pwm.c setting.c my_serial.c plc_ui.c plc_io_ui.c plc/plc_il.c plc/plc_vm.c plc/plc_runtime.c plc/plc_json.c plc/plc_program.c plc/plc_compile.c plc/plc_layout.c plc/plc_store.c plc/plc_io_map.c plc/plc_io_hw.c plc/plc_io_gpiod.c plc/plc_io_rmio.c duel/duel_engine.c duel/duel_ui.c)

# 5. 链接 LVGL 库
# 设置 SDK target 目录下所有的库路径
link_directories(
    /home/jt/rk3506_sdk/rk3506_sdk_source/rk3506_linux6.1_sdk_v1.2.0_evb/buildroot/output/rockchip_hd_rk3506g_evb_nand/target/usr/lib
)

# 链接 lvgl，并强制把原厂所有的底层库全加上（解决符号找不到的问题）
target_link_libraries(my_lvgl_app
    lvgl
    rkadk
    rockit
    rga
    drm
    evdev
    pthread
    m
    freetype
    dl
    gpiod
)