# PC build: cmake -S firmware/host_test -B /tmp/ht -DLVGL_DIR=/path/to/lvgl && cmake --build /tmp/ht -j
cmake_minimum_required(VERSION 3.16)
project(host_test C)
set(MAIN ${CMAKE_CURRENT_LIST_DIR}/../main)
set(SANITIZE "address,undefined" CACHE STRING "address,undefined or thread")
add_compile_options(-O1 -g -fsanitize=${SANITIZE} -fno-sanitize=alignment)
add_link_options(-fsanitize=${SANITIZE})
add_executable(test_core test_core.c ${MAIN}/fsm.c ${MAIN}/media.c ${MAIN}/turn.c)
target_include_directories(test_core PRIVATE ${MAIN})
target_link_libraries(test_core PRIVATE m)
if(LVGL_DIR)
    file(GLOB_RECURSE LV ${LVGL_DIR}/src/*.c)
    add_library(lv STATIC ${LV})
    target_include_directories(lv PUBLIC ${LVGL_DIR} ${CMAKE_CURRENT_LIST_DIR})
    target_compile_definitions(lv PUBLIC LV_CONF_INCLUDE_SIMPLE)
    target_compile_options(lv PRIVATE -w)
    add_executable(ui_shots ui_shots.c ${MAIN}/ui.c ${MAIN}/assets.c ${MAIN}/media.c)
    target_include_directories(ui_shots PRIVATE ${MAIN})
    target_compile_options(ui_shots PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    target_link_libraries(ui_shots PRIVATE lv m)
endif()

# Whole-device simulation. Needs libjpeg and ESP-IDF's copy of cJSON:  -DCJSON_DIR=$IDF_PATH/components/json/cJSON
# Add -DSANITIZE=thread to hunt for race conditions.
find_package(JPEG)
if(LVGL_DIR AND CJSON_DIR AND JPEG_FOUND)
    set(FORWARD ${CMAKE_BINARY_DIR}/forward)
    foreach(h esp_log esp_timer esp_heap_caps esp_memory_utils esp_camera esp_event esp_http_client esp_wifi esp_jpeg_dec esp_jpeg_enc
              nvs nvs_flash sdkconfig bsp/esp-bsp freertos/FreeRTOS freertos/idf_additions freertos/queue freertos/semphr freertos/task)
        file(WRITE ${FORWARD}/${h}.h "#include \"shim.h\"\n")
    endforeach()
    add_executable(test_flow sim/test_flow.c sim/shim.c ${CJSON_DIR}/cJSON.c
        ${MAIN}/fsm.c ${MAIN}/media.c ${MAIN}/ui.c ${MAIN}/assets.c ${MAIN}/audio.c ${MAIN}/img.c
        ${MAIN}/viewfinder.c ${MAIN}/tiles.c ${MAIN}/net.c ${MAIN}/clip.c
        ${MAIN}/turn.c ${MAIN}/motion.c ${MAIN}/prefs.c ${MAIN}/screen.c)
    target_include_directories(test_flow PRIVATE ${MAIN} sim ${FORWARD} ${CJSON_DIR})
    target_compile_definitions(test_flow PRIVATE SIMULATOR _GNU_SOURCE SD_ROOT="${CMAKE_BINARY_DIR}/sdcard")
    if(SANITIZE STREQUAL "thread")
        target_compile_definitions(test_flow PRIVATE SPEED=3)  # the race detector is slow, so give it time
    endif()
    target_compile_options(test_flow PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-sign-compare)
    target_link_libraries(test_flow PRIVATE lv JPEG::JPEG pthread m)

    # python3 sim/make_test_card.py BUILD/card && BUILD/test_card ../main/assets.bin
    add_executable(test_card sim/test_card.c sim/shim.c ${MAIN}/img.c ${MAIN}/media.c ${MAIN}/assets.c)
    target_include_directories(test_card PRIVATE ${MAIN} sim ${FORWARD})
    target_compile_definitions(test_card PRIVATE SIMULATOR _GNU_SOURCE SD_ROOT="${CMAKE_BINARY_DIR}/card")
    target_link_libraries(test_card PRIVATE lv JPEG::JPEG pthread m)
endif()
