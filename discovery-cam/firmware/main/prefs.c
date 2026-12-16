#include "prefs.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "prefs";
#define VERSION 1
// Both camera axes are reversed compared with the first firmware, whose picture came out upside down.
#define DEFAULTS {.version = VERSION, .rotate = 1, .mirror = 1, .flip = 0, .focus = FOCUS_NONE}
prefs_t g_prefs = DEFAULTS;
static const char *s_partition = "prefs";

void prefs_load(void)
{
    esp_err_t err = nvs_flash_init_partition(s_partition);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase_partition(s_partition);  // holds nothing but these choices
        err = nvs_flash_init_partition(s_partition);
    }
    if (err != ESP_OK) {  // the new partition table was not flashed: share the Wi-Fi partition
        ESP_LOGW(TAG, "no prefs partition (%s); setup will be asked for again after ./flash.sh --wifi", esp_err_to_name(err));
        s_partition = "nvs";
    }
    nvs_handle_t nvs;
    prefs_t saved;
    size_t size = sizeof saved;
    if (nvs_open_from_partition(s_partition, "prefs", NVS_READONLY, &nvs) != ESP_OK) return;
    if (nvs_get_blob(nvs, "v", &saved, &size) == ESP_OK && size == sizeof saved && saved.version == VERSION) g_prefs = saved;
    nvs_close(nvs);
}

bool prefs_save(void)
{
    nvs_handle_t nvs;
    if (nvs_open_from_partition(s_partition, "prefs", NVS_READWRITE, &nvs) != ESP_OK) return false;
    const bool ok = nvs_set_blob(nvs, "v", &g_prefs, sizeof g_prefs) == ESP_OK && nvs_commit(nvs) == ESP_OK;
    nvs_close(nvs);
    if (!ok) ESP_LOGW(TAG, "could not save");
    return ok;
}
