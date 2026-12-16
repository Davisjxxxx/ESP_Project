#include "net.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "bsp/esp-bsp.h"
#include "cJSON.h"
#include "viewfinder.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"

static const char *TAG = "net";
#define QUEST_ARENA_BYTES (1536 * 1024)  // one block, reused for every quest: no fragmentation, no leaks
#define JSON_BYTES (16 * 1024)
#define SEND_BYTES (16 * 1024)           // so the deadline is checked often during a big upload
#define STALL_MS 5000                    // give up on a connection that has gone quiet
#define VALIDATE_TOTAL_MS 20000          // whole upload (about 1 MB) and answer; the server itself gives up at 12 s
#define DOWNLOAD_TOTAL_MS 30000          // one file on slow Wi-Fi

typedef struct {
    enum { JOB_QUEST, JOB_VALIDATE } type;
    uint32_t tag;
    int attempt;
} job_t;

static char s_server[96], s_key[72];
static QueueHandle_t s_jobs;
static atomic_bool s_connected, s_abandoned;
static atomic_uint s_locator_reply;
static esp_timer_handle_t s_retry_timer;
static int s_retry_s = 5;
static uint8_t *s_arena;
static size_t s_used;
static char *s_json;
static quest_t s_quest;

// ---------------------------------------------------------------- HTTP

// Set the client's timeout to the time left, at most `cap_ms`. False once the deadline has passed.
static bool time_left(esp_http_client_handle_t http, int64_t deadline_us, int cap_ms)
{
    const int64_t left = (deadline_us - esp_timer_get_time()) / 1000;
    if (left <= 0) return false;
    esp_http_client_set_timeout_ms(http, left < cap_ms ? (int)left : cap_ms);
    return true;
}

static bool send_photo(esp_http_client_handle_t http, const uint8_t *data, size_t size, int64_t deadline)
{
    size_t sent = 0;
    while (sent < size && !atomic_load(&s_abandoned) && time_left(http, deadline, STALL_MS)) {
        const size_t left = size - sent;
        const int n = esp_http_client_write(http, (const char *)data + sent, left < SEND_BYTES ? left : SEND_BYTES);
        if (n <= 0) break;
        sent += n;
    }
    return sent == size;
}

// Returns the body length, or -1 on any failure including a body that does not fit in `cap`.
// `photo` may be NULL. It is released the moment its last byte is sent, or as soon as sending fails.
// esp_http_client's own timeout is per read or write, so a trickling connection could outlive it many
// times over. total_ms is a real limit on the whole exchange.
static int request(const char *path, const photo_t *photo, void *out, size_t cap, int total_ms)
{
    char url[256];
    const bool fits = snprintf(url, sizeof url, "%s%s", s_server, path) < (int)sizeof url;
    const int64_t deadline = esp_timer_get_time() + total_ms * 1000LL;
    const esp_http_client_config_t config = {.url = url, .timeout_ms = total_ms < STALL_MS ? total_ms : STALL_MS,
                                             .buffer_size = 2048};
    esp_http_client_handle_t http = fits ? esp_http_client_init(&config) : NULL;
    if (!http) {
        if (photo) viewfinder_release();
        return -1;
    }
    esp_http_client_set_header(http, "X-Device-Key", s_key);
    if (photo) {
        esp_http_client_set_method(http, HTTP_METHOD_POST);
        esp_http_client_set_header(http, "Content-Type", "image/jpeg");
    }
    int total = -1;
    const bool open = esp_http_client_open(http, photo ? TURN_TAG_BYTES + photo->size - 2 : 0) == ESP_OK;
    bool sent = open;
    if (photo) {
        uint8_t tag[TURN_TAG_BYTES];
        jpeg_turn_tag(photo->turn, tag);
        sent = open && send_photo(http, tag, sizeof tag, deadline) &&
               send_photo(http, photo->jpeg + 2, photo->size - 2, deadline);
        viewfinder_release();  // the camera is free again before the server starts thinking
    }
    if (open) {
        // The server is thinking now, so silence is normal: wait as long as the deadline allows.
        const int64_t length = sent && time_left(http, deadline, total_ms) ? esp_http_client_fetch_headers(http) : -1;
        const int status = esp_http_client_get_status_code(http);
        if (length > 0 && length <= (int64_t)cap && status == 200) {
            total = 0;
            while (total < length && time_left(http, deadline, STALL_MS)) {
                const int n = esp_http_client_read(http, (char *)out + total, length - total);
                if (n <= 0) break;
                total += n;
            }
            if (total != length) total = -1;
        }
        if (total < 0) ESP_LOGW(TAG, "%s failed: status %d, length %d", path, status, (int)length);
    } else {
        ESP_LOGW(TAG, "cannot reach %s", s_server);
    }
    esp_http_client_cleanup(http);
    return total;
}

// ---------------------------------------------------------------- Quest pack

static void *take(size_t size)
{
    size = (size + 15) & ~15u;
    if (size > QUEST_ARENA_BYTES - s_used) return NULL;
    void *p = s_arena + s_used;
    s_used += size;
    return p;
}

static const char *string_of(const cJSON *parent, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(parent, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static size_t load_cues(const cJSON *clip, const char *key, const cue_t **out)
{
    cue_t *cues = take(sizeof(cue_t) * CUE_MAX);
    *out = cues;
    return cues ? cues_parse(string_of(clip, key), cues, CUE_MAX) : 0;
}

static bool load_clip(const cJSON *clips, const char *name, clip_audio_t *out)
{
    const cJSON *clip = cJSON_GetObjectItemCaseSensitive(clips, name);
    const cJSON *bytes = cJSON_GetObjectItemCaseSensitive(clip, "bytes");
    const char *url = string_of(clip, "url");
    if (!cJSON_IsNumber(bytes) || bytes->valuedouble < 44 || bytes->valuedouble > QUEST_ARENA_BYTES || url[0] != '/') return false;
    out->size = (size_t)bytes->valuedouble;
    out->mouth_count = load_cues(clip, "mouth", &out->mouth);
    out->hand_count = load_cues(clip, "hands", &out->hands);
    uint8_t *wav = take(out->size);
    out->wav = wav;
    return wav && request(url, NULL, wav, out->size, DOWNLOAD_TOTAL_MS) == (int)out->size;
}

static bool load_quest(void)
{
    char path[64];
    snprintf(path, sizeof path, "/quest/next?skip=%s", s_quest.id);  // ids are plain a-z and _
    const int n = request(path, NULL, s_json, JSON_BYTES - 1, DOWNLOAD_TOTAL_MS);
    if (n <= 0) return false;
    s_json[n] = 0;
    cJSON *root = cJSON_Parse(s_json);
    if (!root) return false;

    memset(&s_quest, 0, sizeof s_quest);
    s_used = 0;
    snprintf(s_quest.id, sizeof s_quest.id, "%s", string_of(root, "quest_id"));
    snprintf(s_quest.word, sizeof s_quest.word, "%s", string_of(root, "word"));
    snprintf(s_quest.syllables, sizeof s_quest.syllables, "%s", string_of(root, "syllables"));
    const cJSON *clips = cJSON_GetObjectItemCaseSensitive(root, "clips");
    const bool ok = s_quest.id[0] && strspn(s_quest.id, "abcdefghijklmnopqrstuvwxyz_") == strlen(s_quest.id) &&
                    load_clip(clips, "prompt", &s_quest.prompt) && load_clip(clips, "praise", &s_quest.praise) &&
                    load_clip(clips, "retry", &s_quest.retry) && load_clip(clips, "practice", &s_quest.practice) &&
                    load_clip(clips, "lesson", &s_quest.lesson);
    const cJSON *reps = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(clips, "lesson"), "reps");
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 2; j++) {
            const cJSON *v = cJSON_GetArrayItem(cJSON_GetArrayItem(reps, i), j);
            if (cJSON_IsNumber(v) && v->valuedouble >= 0) s_quest.reps[i][j] = (uint32_t)v->valuedouble;
        }
    cJSON_Delete(root);
    ESP_LOGI(TAG, "quest %s: %s, %u KB", s_quest.id, ok ? "ready" : "failed", (unsigned)(s_used / 1024));
    return ok;
}

static event_t validate(int attempt)
{
    photo_t photo;  // sent straight from the camera's buffer: a second megabyte for a copy would not fit
    if (!viewfinder_frozen(&photo)) return EV_RESULT_PRACTICE;

    event_t result = EV_RESULT_PRACTICE;  // if anything fails, the child still gets the lesson
    char path[96];
    snprintf(path, sizeof path, "/quest/validate?quest_id=%s&attempt=%d", s_quest.id, attempt);
    const int n = request(path, &photo, s_json, JSON_BYTES - 1, VALIDATE_TOTAL_MS);
    if (n > 0) {
        s_json[n] = 0;
        cJSON *root = cJSON_Parse(s_json);
        const char *outcome = string_of(root, "outcome");
        if (!strcmp(outcome, "found")) result = EV_RESULT_FOUND;
        else if (!strcmp(outcome, "retry")) result = EV_RESULT_RETRY;
        ESP_LOGI(TAG, "photo of %s: %s (saw \"%s\")", s_quest.id, outcome, string_of(root, "seen"));
        cJSON_Delete(root);
    }
    return result;
}

// Use the existing authenticated client. A poll runs only when the quest queue is empty.
// The low two bits hold the phase so a single atomic read captures a consistent reply.
void net_locator_reply(uint32_t id, unsigned phase)
{
    atomic_store(&s_locator_reply, (id << 2) | phase);
}

static int poll_locator(void)
{
    static uint32_t last;
    static int misses;
    if (!net_connected()) return 3000;
    const unsigned reply = atomic_load(&s_locator_reply);
    char path[72], body[96];
    snprintf(path, sizeof path, "/locator/poll?ack=%u&phase=%u", reply >> 2, reply & 3);
    const int n = request(path, NULL, body, sizeof body - 1, 1000);
    if (n <= 0) {
        // A ring lasts 30 s at most. If the laptop vanished during one, stop checking every second.
        if (++misses >= 30) last = 0;
        return last ? 1000 : 8000;
    }
    misses = 0;
    body[n] = 0;
    cJSON *root = cJSON_Parse(body);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(root, "id");
    const cJSON *ms = cJSON_GetObjectItemCaseSensitive(root, "ms");
    if (cJSON_IsNumber(id) && cJSON_IsNumber(ms) &&
        id->valueint == id->valuedouble && ms->valueint == ms->valuedouble &&
        id->valueint >= 0 && id->valueint <= 0x3fffffff && ms->valueint >= 0 && ms->valueint <= 30000 &&
        (id->valueint == 0) == (ms->valueint == 0)) {
        if (last != (uint32_t)id->valueint) {
            last = (uint32_t)id->valueint;
            app_post(EV_LOCATE, ms->valueint, last);
        }
    }
    cJSON_Delete(root);
    return last || (reply & 3) == LOC_PLAYED ? 1000 : 4000;
}

static void worker(void *arg)
{
    (void)arg;
    int wait_ms = 3000;
    for (job_t job;;) {
        if (xQueueReceive(s_jobs, &job, pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
            wait_ms = poll_locator();
            continue;
        }
        esp_wifi_set_ps(WIFI_PS_NONE);  // radio at full attention only while a request is running
        const event_t result = job.type == JOB_VALIDATE ? validate(job.attempt)
                               : load_quest()           ? EV_QUEST_READY
                                                        : EV_QUEST_FAILED;
        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
        app_post(result, 0, job.tag);
        wait_ms = 500;
    }
}

static void submit(job_t job) { xQueueSend(s_jobs, &job, portMAX_DELAY); }
void net_load_quest(uint32_t tag) { submit((job_t){.type = JOB_QUEST, .tag = tag}); }
void net_validate(uint32_t tag, int attempt)
{
    atomic_store(&s_abandoned, false);
    submit((job_t){.type = JOB_VALIDATE, .tag = tag, .attempt = attempt});
}
void net_abandon_photo(void) { atomic_store(&s_abandoned, true); }
const quest_t *net_quest(void) { return &s_quest; }
bool net_connected(void) { return atomic_load(&s_connected); }

// ---------------------------------------------------------------- Wi-Fi

static void connect_now(void *arg) { (void)arg; esp_wifi_connect(); }

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)data;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        atomic_store(&s_connected, true);
        s_retry_s = 5;
        ESP_LOGI(TAG, "on home Wi-Fi");
    } else if (id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_store(&s_connected, false);
        // Back off to once a minute away from home. Saves battery, and the camera driver notes that its
        // DMA can stall while Wi-Fi is connecting.
        esp_timer_stop(s_retry_timer);
        esp_timer_start_once(s_retry_timer, s_retry_s * 1000000LL);
        s_retry_s = s_retry_s < 30 ? s_retry_s * 2 : 60;
    }
}

static bool read_settings(wifi_config_t *wifi)
{
    nvs_handle_t nvs;
    if (nvs_open("dc", NVS_READONLY, &nvs) != ESP_OK) return false;
    size_t a = sizeof wifi->sta.ssid, b = sizeof wifi->sta.password, c = sizeof s_server, d = sizeof s_key;
    const bool ok = nvs_get_str(nvs, "ssid", (char *)wifi->sta.ssid, &a) == ESP_OK &&
                    nvs_get_str(nvs, "pass", (char *)wifi->sta.password, &b) == ESP_OK &&
                    nvs_get_str(nvs, "server", s_server, &c) == ESP_OK && nvs_get_str(nvs, "key", s_key, &d) == ESP_OK;
    nvs_close(nvs);
    return ok;
}

bool net_start(void)
{
    wifi_config_t wifi = {0};
    if (!read_settings(&wifi)) {
        ESP_LOGW(TAG, "no Wi-Fi details; run flash.sh to add them. Offline features still work.");
        return false;
    }
    s_arena = heap_caps_aligned_alloc(16, QUEST_ARENA_BYTES, MALLOC_CAP_SPIRAM);
    s_json = heap_caps_malloc(JSON_BYTES, MALLOC_CAP_SPIRAM);
    s_jobs = xQueueCreate(4, sizeof(job_t));
    const esp_timer_create_args_t timer = {.callback = connect_now, .name = "wifi_retry"};
    if (!s_arena || !s_json || !s_jobs || esp_timer_create(&timer, &s_retry_timer) != ESP_OK) return false;
    if (bsp_wifi_init() != ESP_OK) return false;
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL);
    if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK || esp_wifi_set_config(WIFI_IF_STA, &wifi) != ESP_OK) return false;
    if (xTaskCreatePinnedToCoreWithCaps(worker, "net", 8192, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) return false;
    return bsp_wifi_start() == ESP_OK;
}
