#include "shim.h"
#include <arpa/inet.h>
#include <errno.h>
#include <jpeglib.h>
#include <setjmp.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

// ---------------------------------------------------------------- Time, log, heap

static int64_t real_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
int64_t esp_timer_get_time(void) { static int64_t start; if (!start) start = real_us(); return (real_us() - start) * SPEED; }
static uint32_t tick_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static struct timespec deadline(uint32_t sim_ms)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    const int64_t ns = t.tv_nsec + (int64_t)sim_ms * 1000000 / SPEED;
    t.tv_sec += ns / 1000000000;
    t.tv_nsec = ns % 1000000000;
    return t;
}
void sim_log(const char *level, const char *tag, const char *format, ...)
{
    char line[512];
    va_list a;
    va_start(a, format);
    vsnprintf(line, sizeof line, format, a);
    va_end(a);
    fprintf(stderr, "%s %7u %s: %s\n", level, tick_ms(), tag, line);
}
const char *esp_err_to_name(esp_err_t e) { return e ? "ESP_FAIL" : "ESP_OK"; }
void *heap_caps_aligned_calloc(size_t align, size_t n, size_t size, int caps)
{
    (void)caps;
    const size_t bytes = (n * size + align - 1) / align * align;
    void *p = aligned_alloc(align, bytes);
    if (p) memset(p, 0, bytes);
    return p;
}
uint8_t *sim_assets;
size_t sim_assets_size;
bool esp_ptr_external_ram(const void *p) { return (const uint8_t *)p < sim_assets || (const uint8_t *)p >= sim_assets + sim_assets_size; }

// ---------------------------------------------------------------- FreeRTOS on pthreads

struct sim_queue { pthread_mutex_t m; pthread_cond_t c; size_t size; int length, count, head; uint8_t *data; };
struct sim_task { pthread_t thread; QueueHandle_t notify; void (*f)(void *); void *arg; };
static _Thread_local TaskHandle_t t_self;

QueueHandle_t xQueueCreate(int length, size_t size)
{
    QueueHandle_t q = calloc(1, sizeof *q);
    pthread_mutex_init(&q->m, NULL);
    pthread_cond_init(&q->c, NULL);
    q->size = size;
    q->length = length;
    q->data = malloc(length * size + 1);
    return q;
}
static bool wait_for(QueueHandle_t q, bool space, TickType_t wait)
{
    const struct timespec until = deadline(wait == portMAX_DELAY ? 0 : wait);
    while (space ? q->count == q->length : q->count == 0) {
        if (wait == 0) return false;
        if (wait == portMAX_DELAY) pthread_cond_wait(&q->c, &q->m);
        else if (pthread_cond_timedwait(&q->c, &q->m, &until) == ETIMEDOUT) return space ? q->count < q->length : q->count > 0;
    }
    return true;
}
int xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    pthread_mutex_lock(&q->m);
    const bool ok = wait_for(q, true, wait);
    if (ok) {
        if (q->size) memcpy(q->data + (q->head + q->count) % q->length * q->size, item, q->size);
        q->count++;
        pthread_cond_broadcast(&q->c);
    }
    pthread_mutex_unlock(&q->m);
    return ok;
}
int xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    pthread_mutex_lock(&q->m);
    const bool ok = wait_for(q, false, wait);
    if (ok) {
        if (q->size) memcpy(item, q->data + q->head * q->size, q->size);
        q->head = (q->head + 1) % q->length;
        q->count--;
        pthread_cond_broadcast(&q->c);
    }
    pthread_mutex_unlock(&q->m);
    return ok;
}
static void *task_main(void *p) { t_self = p; t_self->f(t_self->arg); return NULL; }
int xTaskCreatePinnedToCore(void (*f)(void *), const char *name, int stack, void *arg, int priority, TaskHandle_t *out, int core)
{
    (void)name; (void)stack; (void)priority; (void)core;
    TaskHandle_t t = calloc(1, sizeof *t);
    t->notify = xQueueCreate(1, 0);
    t->f = f;
    t->arg = arg;
    if (out) *out = t;
    return pthread_create(&t->thread, NULL, task_main, t) == 0;
}
TaskHandle_t xTaskGetHandle(const char *name) { (void)name; return NULL; }
uint32_t ulTaskNotifyTake(int clear, TickType_t wait) { (void)clear; return xQueueReceive(t_self->notify, NULL, wait); }
void xTaskNotifyGive(TaskHandle_t t) { xQueueSend(t->notify, NULL, 0); }
void vTaskDelay(TickType_t ms) { usleep(ms * 1000 / SPEED + 1); }
void vTaskDelete(TaskHandle_t t) { (void)t; pthread_detach(pthread_self()); pthread_exit(NULL); }

struct sim_timer { void (*f)(void *); pthread_mutex_t m; uint32_t generation; };
struct shot { struct sim_timer *t; uint32_t generation; uint64_t us; };
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out)
{
    *out = calloc(1, sizeof **out);
    (*out)->f = a->callback;
    pthread_mutex_init(&(*out)->m, NULL);
    return ESP_OK;
}
static void *shot_main(void *p)
{
    struct shot *s = p;
    usleep(s->us / SPEED);
    pthread_mutex_lock(&s->t->m);
    const bool live = s->generation == s->t->generation;
    pthread_mutex_unlock(&s->t->m);
    if (live) s->t->f(NULL);
    free(s);
    return NULL;
}
esp_err_t esp_timer_stop(esp_timer_handle_t t)
{
    pthread_mutex_lock(&t->m);
    t->generation++;
    pthread_mutex_unlock(&t->m);
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us)
{
    struct shot *s = malloc(sizeof *s);
    pthread_mutex_lock(&t->m);
    *s = (struct shot){t, ++t->generation, us};
    pthread_mutex_unlock(&t->m);
    pthread_t thread;
    pthread_create(&thread, NULL, shot_main, s);
    pthread_detach(thread);
    return ESP_OK;
}

// ---------------------------------------------------------------- Settings and Wi-Fi

const char WIFI_EVENT[] = "wifi", IP_EVENT[] = "ip";
static void (*s_on_event)(void *, esp_event_base_t, int32_t, void *);
static atomic_bool s_in_range, s_linked;
static pthread_mutex_t s_event_task = PTHREAD_MUTEX_INITIALIZER;

// ESP-IDF delivers every event from one task, so handlers never overlap.
static void deliver(esp_event_base_t base, int32_t id)
{
    pthread_mutex_lock(&s_event_task);
    s_on_event(NULL, base, id, NULL);
    pthread_mutex_unlock(&s_event_task);
}

esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t nvs_open(const char *s, int m, nvs_handle_t *out) { (void)s; (void)m; *out = 1; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *size)
{
    (void)h;
    const char *v = !strcmp(key, "server") ? getenv("SIM_SERVER") : !strcmp(key, "key") ? "secret" : "home";
    return v && snprintf(out, *size, "%s", v) < (int)*size ? ESP_OK : ESP_FAIL;
}
esp_err_t esp_event_handler_register(esp_event_base_t b, int32_t id, void (*f)(void *, esp_event_base_t, int32_t, void *), void *arg)
{
    (void)b; (void)id; (void)arg;
    s_on_event = f;
    return ESP_OK;
}
static void *connect_main(void *p)
{
    (void)p;
    usleep(300000 / SPEED);
    if (atomic_load(&s_in_range)) {
        atomic_store(&s_linked, true);
        deliver(IP_EVENT, IP_EVENT_STA_GOT_IP);
    } else {
        deliver(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED);
    }
    return NULL;
}
esp_err_t esp_wifi_connect(void)
{
    pthread_t t;
    pthread_create(&t, NULL, connect_main, NULL);
    pthread_detach(t);
    return ESP_OK;
}
void sim_wifi(bool in_range)
{
    atomic_store(&s_in_range, in_range);
    if (!in_range && atomic_exchange(&s_linked, false)) deliver(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED);
}
esp_err_t bsp_wifi_init(void) { return ESP_OK; }
esp_err_t bsp_wifi_start(void) { deliver(WIFI_EVENT, WIFI_EVENT_STA_START); return ESP_OK; }

// ---------------------------------------------------------------- HTTP over plain sockets

struct sim_http { char host[64], path[256], headers[512]; int port, fd, method, status, timeout_ms; int64_t left; };
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *c)
{
    struct sim_http *h = calloc(1, sizeof *h);
    h->fd = -1;
    h->timeout_ms = c->timeout_ms;
    if (sscanf(c->url, "http://%63[^:]:%d%255s", h->host, &h->port, h->path) != 3) { free(h); return NULL; }
    return h;
}
void esp_http_client_set_header(esp_http_client_handle_t h, const char *k, const char *v)
{
    const size_t n = strlen(h->headers);
    snprintf(h->headers + n, sizeof h->headers - n, "%s: %s\r\n", k, v);
}
void esp_http_client_set_method(esp_http_client_handle_t h, int m) { h->method = m; }
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t h, int ms)
{
    h->timeout_ms = ms;
    const struct timeval tv = {ms / 1000, ms % 1000 * 1000};
    if (h->fd >= 0) setsockopt(h->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    return ESP_OK;
}
int esp_http_client_write(esp_http_client_handle_t h, const char *d, int n)
{
    return atomic_load(&s_linked) ? (int)send(h->fd, d, n, MSG_NOSIGNAL) : -1;
}
esp_err_t esp_http_client_open(esp_http_client_handle_t h, int length)
{
    if (!atomic_load(&s_linked)) return ESP_FAIL;
    h->fd = socket(AF_INET, SOCK_STREAM, 0);
    const struct timeval tv = {h->timeout_ms / 1000, 0};
    setsockopt(h->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(h->port)};
    inet_pton(AF_INET, h->host, &a.sin_addr);
    if (connect(h->fd, (struct sockaddr *)&a, sizeof a)) return ESP_FAIL;
    char head[1024];
    const int n = snprintf(head, sizeof head, "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nContent-Length: %d\r\n%s\r\n",
                           h->method == HTTP_METHOD_POST ? "POST" : "GET", h->path, h->host, length, h->headers);
    return esp_http_client_write(h, head, n) == n ? ESP_OK : ESP_FAIL;
}
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t h)
{
    char line[4096];
    size_t n = 0;
    while (n < sizeof line - 1 && recv(h->fd, line + n, 1, 0) == 1) {
        line[++n] = 0;
        if (n >= 4 && !strcmp(line + n - 4, "\r\n\r\n")) {
            sscanf(line, "HTTP/%*s %d", &h->status);
            const char *c = strcasestr(line, "content-length:");
            return h->left = c ? atoll(c + 15) : -1;
        }
    }
    return -1;
}
int esp_http_client_get_status_code(esp_http_client_handle_t h) { return h->status; }
int esp_http_client_read(esp_http_client_handle_t h, char *out, int n)
{
    if (!atomic_load(&s_linked)) return -1;
    return (int)recv(h->fd, out, n, 0);
}
void esp_http_client_cleanup(esp_http_client_handle_t h) { if (h->fd >= 0) close(h->fd); free(h); }

// ---------------------------------------------------------------- Camera: one buffer, like the real driver

static uint8_t *s_photo;
static size_t s_photo_size;
static camera_fb_t s_fb;
static atomic_int s_out;
static atomic_uint s_taken;
uint32_t sim_frames_taken(void) { return atomic_load(&s_taken); }
static sensor_t s_sensor;

void sim_load_photo(const char *path)
{
    FILE *f = fopen(path, "rb");
    fseek(f, 0, SEEK_END);
    s_photo_size = ftell(f);
    rewind(f);
    s_photo = malloc(s_photo_size);
    s_photo_size = fread(s_photo, 1, s_photo_size, f);
    fclose(f);
    s_fb.buf = malloc(s_photo_size);
}
static atomic_int s_xclk;
esp_err_t esp_camera_init(const camera_config_t *c) { atomic_store(&s_xclk, c->xclk_freq_hz); return c->fb_count == 1 ? ESP_OK : ESP_FAIL; }
esp_err_t esp_camera_deinit(void)
{
    if (atomic_load(&s_out)) { fprintf(stderr, "camera shut down while a frame is held\n"); abort(); }
    atomic_store(&s_xclk, 0);
    return ESP_OK;
}
sensor_t *esp_camera_sensor_get(void) { return &s_sensor; }
camera_fb_t *esp_camera_fb_get(void)
{
    if (getenv("SIM_SLOW_CAMERA") && atomic_load(&s_xclk) > 10000000) { usleep(8000000 / SPEED); return NULL; }
    for (int i = 0; atomic_load(&s_out) && i < 400; i++) usleep(10000 / SPEED);
    if (atomic_load(&s_out)) return NULL;  // what the driver does when the app never gave the buffer back
    usleep(66000 / SPEED);
    memcpy(s_fb.buf, s_photo, s_photo_size);  // the sanitizers flag this if anyone still reads the old frame
    s_fb.len = s_photo_size;
    atomic_fetch_add(&s_out, 1);
    atomic_fetch_add(&s_taken, 1);
    return &s_fb;
}
void esp_camera_fb_return(camera_fb_t *f)
{
    if (f != &s_fb || atomic_fetch_sub(&s_out, 1) != 1) { fprintf(stderr, "frame returned twice\n"); abort(); }
}
int sim_frames_out(void) { return atomic_load(&s_out); }

// ---------------------------------------------------------------- JPEG through libjpeg

struct sim_jpeg { jpeg_dec_config_t c; int w, h; };
struct trap { struct jpeg_error_mgr base; jmp_buf jump; };
static void on_error(j_common_ptr c) { longjmp(((struct trap *)c->err)->jump, 1); }
static void on_message(j_common_ptr c) { (void)c; }
static bool decode(const uint8_t *in, int len, int *w, int *h, uint8_t *volatile *rgb)
{
    struct jpeg_decompress_struct d;
    struct trap t;
    d.err = jpeg_std_error(&t.base);
    t.base.error_exit = on_error;
    t.base.output_message = on_message;
    if (setjmp(t.jump)) { jpeg_destroy_decompress(&d); return false; }
    jpeg_create_decompress(&d);
    jpeg_mem_src(&d, in, len);
    jpeg_read_header(&d, TRUE);
    *w = d.image_width;
    *h = d.image_height;
    if (rgb) {
        d.out_color_space = JCS_RGB;
        jpeg_start_decompress(&d);
        *rgb = malloc((size_t)*w * *h * 3);
        while (d.output_scanline < d.output_height) {
            JSAMPROW row = *rgb + (size_t)d.output_scanline * *w * 3;
            jpeg_read_scanlines(&d, &row, 1);
        }
        jpeg_finish_decompress(&d);
    }
    jpeg_destroy_decompress(&d);
    return true;
}
jpeg_error_t jpeg_dec_open(jpeg_dec_config_t *c, jpeg_dec_handle_t *out)
{
    if (c->scale.width % 8 || c->scale.height % 8) return JPEG_ERR_INVALID_PARAM;  // the real library's rule
    *out = calloc(1, sizeof **out);
    (*out)->c = *c;
    return JPEG_ERR_OK;
}
jpeg_error_t jpeg_dec_parse_header(jpeg_dec_handle_t d, jpeg_dec_io_t *io, jpeg_dec_header_info_t *info)
{
    if (!decode(io->inbuf, io->inbuf_len, &d->w, &d->h, NULL)) return JPEG_ERR_FAIL;
    info->width = d->w;
    info->height = d->h;
    const int sw = d->c.scale.width, sh = d->c.scale.height;
    if (sw && (sw > d->w || sh > d->h || sw * 8 < d->w || sh * 8 < d->h)) return JPEG_ERR_INVALID_PARAM;
    return JPEG_ERR_OK;
}
jpeg_error_t jpeg_dec_get_outbuf_len(jpeg_dec_handle_t d, int *len)
{
    *len = (d->c.scale.width ? d->c.scale.width * d->c.scale.height : d->w * d->h) * 2;
    return JPEG_ERR_OK;
}
jpeg_error_t jpeg_dec_process(jpeg_dec_handle_t d, jpeg_dec_io_t *io)
{
    uint8_t *volatile rgb = NULL;
    int w, h;
    if ((uintptr_t)io->outbuf % 16) return JPEG_ERR_INVALID_PARAM;
    if (!decode(io->inbuf, io->inbuf_len, &w, &h, &rgb)) { free(rgb); return JPEG_ERR_FAIL; }
    const int ow = d->c.scale.width ? d->c.scale.width : w, oh = d->c.scale.height ? d->c.scale.height : h;
    uint16_t *out = (uint16_t *)io->outbuf;
    for (int y = 0; y < oh; y++)
        for (int x = 0; x < ow; x++) {
            const uint8_t *p = rgb + ((size_t)(y * h / oh) * w + x * w / ow) * 3;
            out[y * ow + x] = (p[0] >> 3) << 11 | (p[1] >> 2) << 5 | p[2] >> 3;
        }
    free(rgb);
    return JPEG_ERR_OK;
}
jpeg_error_t jpeg_dec_close(jpeg_dec_handle_t d) { free(d); return JPEG_ERR_OK; }

// ---------------------------------------------------------------- Board: screen, touch, button, speaker

#define W 320
#define H 480
static uint8_t s_screen[W * H * 2];
static pthread_mutex_t s_lvgl, s_touch_lock = PTHREAD_MUTEX_INITIALIZER;
static lv_point_t s_point;
static bool s_down;
static atomic_uint s_presses;
static atomic_ullong s_audio_bytes;
static uint32_t s_rate, s_channels;

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) { (void)a; (void)p; usleep(30000 / SPEED); lv_display_flush_ready(d); }
static void read_touch(lv_indev_t *i, lv_indev_data_t *d)
{
    (void)i;
    pthread_mutex_lock(&s_touch_lock);
    d->point = s_point;
    d->state = s_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    pthread_mutex_unlock(&s_touch_lock);
}
static void *lvgl_main(void *p)
{
    (void)p;
    while (true) {
        bsp_display_lock(0);
        lv_timer_handler();
        bsp_display_unlock();
        usleep(5000 / SPEED);
    }
    return NULL;
}
lv_display_t *bsp_display_start(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s_lvgl, &a);
    lv_init();
    lv_tick_set_cb(tick_ms);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_buffers(d, s_screen, NULL, sizeof s_screen, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(d, flush);
    lv_indev_t *t = lv_indev_create();
    lv_indev_set_type(t, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(t, read_touch);
    pthread_t thread;
    pthread_create(&thread, NULL, lvgl_main, NULL);
    return d;
}
bool bsp_display_lock(uint32_t ms) { (void)ms; return pthread_mutex_lock(&s_lvgl) == 0; }
void bsp_display_unlock(void) { pthread_mutex_unlock(&s_lvgl); }
esp_err_t bsp_display_show(void) { return ESP_OK; }
esp_err_t bsp_display_brightness_set(int p) { (void)p; return ESP_OK; }
esp_err_t bsp_sdcard_mount(void) { return ESP_OK; }
esp_err_t bsp_user_button_init(void) { return ESP_OK; }
uint32_t bsp_user_button_get_press_count(void) { return atomic_load(&s_presses); }
void sim_press_button(void) { atomic_fetch_add(&s_presses, 1); }
void sim_touch(int x, int y, bool down)
{
    pthread_mutex_lock(&s_touch_lock);
    s_point = (lv_point_t){x, y};
    s_down = down;
    pthread_mutex_unlock(&s_touch_lock);
}
void sim_screenshot(const char *path)
{
    bsp_display_lock(0);
    lv_refr_now(NULL);
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
        const uint16_t c = s_screen[i * 2] | s_screen[i * 2 + 1] << 8;
        fputc((c >> 11) * 255 / 31, f); fputc((c >> 5 & 63) * 255 / 63, f); fputc((c & 31) * 255 / 31, f);
    }
    fclose(f);
    bsp_display_unlock();
}
esp_err_t bsp_audio_init(void) { return ESP_OK; }
bool bsp_audio_acquire(uint32_t ms)
{
    if (!getenv("SIM_NO_SPEAKER")) return true;
    usleep(ms * 1000 / SPEED);
    return false;
}
esp_err_t bsp_audio_open(uint32_t rate, uint8_t channels) { s_rate = rate; s_channels = channels; return ESP_OK; }
esp_err_t bsp_audio_write(const void *data, size_t size)
{
    static atomic_uchar sink;  // read every byte, so a freed or short buffer is caught
    uint8_t sum = 0;
    for (size_t i = 0; i < size; i++) sum ^= ((const uint8_t *)data)[i];
    atomic_store(&sink, sum);
    atomic_fetch_add(&s_audio_bytes, size);
    usleep(size * 1000000ull / (2 * s_channels * s_rate) / SPEED);
    return ESP_OK;
}
esp_err_t bsp_audio_drain(void) { usleep(60000 / SPEED); return ESP_OK; }
uint64_t sim_audio_bytes(void) { return atomic_load(&s_audio_bytes); }
