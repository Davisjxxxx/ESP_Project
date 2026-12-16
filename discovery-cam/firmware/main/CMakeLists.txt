idf_component_register(
    SRCS main.c fsm.c media.c ui.c assets.c assets.S audio.c img.c viewfinder.c tiles.c net.c clip.c
         turn.c motion.c prefs.c screen.c
    INCLUDE_DIRS .
    PRIV_REQUIRES esp32_s3_touch_lcd_3_5b esp32-camera lvgl esp_new_jpeg
                  esp_http_client esp_wifi esp_event esp_timer nvs_flash json fatfs)
set_source_files_properties(assets.S PROPERTIES
    COMPILE_DEFINITIONS "ASSETS_FILE=\"${CMAKE_CURRENT_LIST_DIR}/assets.bin\""
    OBJECT_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/assets.bin")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
