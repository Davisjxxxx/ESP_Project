#include "tiles.h"
#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app.h"
#include "assets.h"
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "img.h"
#include "media.h"

static const char *TAG = "tiles";
#define ROOT SD_ROOT "/tiles"
#define PHOTO_FOLDER "9_My photos"
#define PHOTOS ROOT "/" PHOTO_FOLDER
#define ORIGINALS SD_ROOT "/photos"  // full size, for looking at on a computer
#define TILE_W 152
#define TILE_H 104
#define MAX_IMAGE_BYTES (4 * 1024 * 1024)  // a full phone photo
#define MAX_SOUND_BYTES (512 * 1024)       // about 10 s
#define MAX_NAMES 24                       // looked at per folder; the first six in name order are used

static book_t *s_book;              // on screen; main task only
static _Atomic(book_t *) s_fresh;   // finished by the loader, not yet on screen
static TaskHandle_t s_loader;
static atomic_bool s_reload;
typedef struct {
    size_t size;
    int turn;
    uint8_t jpeg[];
} save_t;
static _Atomic(save_t *) s_save;    // a photo on its way to the card
static uint8_t *s_sound;  // the tile sound now playing

static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

static bool is_picture(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".png") || !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg"));
}

typedef char name_t[48];

// Names only, no per-file stat. Skips hidden files, including the "._" ones macOS leaves behind.
static int list(const char *path, bool folders, name_t *out)
{
    DIR *dir = opendir(path);
    if (!dir) return 0;
    int n = 0;
    for (struct dirent *e; n < MAX_NAMES && (e = readdir(dir));) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(name_t)) continue;
        if (folders ? e->d_type != DT_DIR : !is_picture(e->d_name)) continue;
        strcpy(out[n++], e->d_name);
    }
    closedir(dir);
    qsort(out, n, sizeof(name_t), by_name);
    return n;
}

static bool load_tile(const char *folder, const char *name, tile_t *tile)
{
    char path[128];
    snprintf(path, sizeof path, ROOT "/%s/%s", folder, name);
    size_t size;
    uint8_t *file = file_load(path, MAX_IMAGE_BYTES, &size);
    uint16_t *pixels = file ? img_cover(file, size, TILE_W, TILE_H, 0) : NULL;
    free(file);
    if (!pixels) {
        ESP_LOGW(TAG, "skipped %s", path);
        return false;
    }
    tile->image = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = TILE_W, .h = TILE_H, .stride = TILE_W * 2},
        .data_size = TILE_W * TILE_H * 2, .data = (const uint8_t *)pixels};
    label_from_filename(name, tile->label, sizeof tile->label);
    strcpy(strrchr(path, '.'), ".wav");
    struct stat st;
    const bool has_sound = strlen(path) < sizeof tile->sound && stat(path, &st) == 0;
    strcpy(tile->sound, has_sound ? path : "i_want_this");  // a tile is never silent
    return true;
}

static void load_built_in(book_t *book)
{
    const char *label;
    const lv_image_dsc_t *image;
    for (int p = 0; p < MAX_PAGES && asset_tile(p, 0, &label, &image); p++, book->pages++) {
        for (int i = 0; i < TILES_PER_PAGE && asset_tile(p, i, &label, &image); i++, book->counts[p]++) {
            tile_t *tile = &book->tiles[p][i];
            snprintf(tile->label, sizeof tile->label, "%s", label);
            snprintf(tile->sound, sizeof tile->sound, "say%d%d", p + 1, i + 1);
            tile->image = *image;
        }
    }
}

static void load_folder(book_t *book, const char *folder, name_t *files)
{
    char path[sizeof(ROOT) + sizeof(name_t)];
    snprintf(path, sizeof path, ROOT "/%s", folder);
    const int count = list(path, false, files);
    int *n = &book->counts[book->pages];
    for (int i = 0; i < count && *n < TILES_PER_PAGE; i++)
        if (load_tile(folder, files[i], &book->tiles[book->pages][*n])) ++*n;
    if (*n) book->pages++;
}

// Pages from the card replace the built-in ones. Photos taken on the device are always an extra last page.
static void load_pages(book_t *book)
{
    name_t *folders = malloc(sizeof(name_t) * MAX_NAMES * 2);
    if (folders) {
        name_t *files = folders + MAX_NAMES;
        const int count = list(ROOT, true, folders);
        for (int i = 0; i < count && book->pages < MAX_PAGES - 1; i++)
            if (strcmp(folders[i], PHOTO_FOLDER)) load_folder(book, folders[i], files);
        if (!book->pages) load_built_in(book);
        load_folder(book, PHOTO_FOLDER, files);
        free(folders);
    } else {
        load_built_in(book);
    }
}

static void free_book(book_t *book)
{
    if (!book) return;
    for (int p = 0; p < book->pages; p++)
        for (int i = 0; i < book->counts[p]; i++)
            if (esp_ptr_external_ram(book->tiles[p][i].image.data)) free((void *)book->tiles[p][i].image.data);
    free(book);
}

static book_t *read_book(void)
{
    const int64_t started = esp_timer_get_time();
    book_t *book = heap_caps_calloc(1, sizeof *book, MALLOC_CAP_SPIRAM);
    if (!book) return NULL;
    load_pages(book);
    ESP_LOGI(TAG, "%d pages in %d ms", book->pages, (int)((esp_timer_get_time() - started) / 1000));
    return book;
}

static bool write_file(const char *path, const void *head, size_t head_size, const void *body, size_t body_size)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const bool written = fwrite(head, 1, head_size, f) == head_size && fwrite(body, 1, body_size, f) == body_size;
    const bool closed = fclose(f) == 0;
    if (written && closed) return true;
    unlink(path);
    return false;
}

static bool exists(const char *path) { struct stat st; return stat(path, &st) == 0; }

// Photos are numbered without gaps, so the next number can be found without reading a long folder.
static int next_original(void)
{
    char path[sizeof(ORIGINALS) + 40];
    int low = 0, high = 1;
    #define TAKEN(n) (snprintf(path, sizeof path, ORIGINALS "/Photo_%04d.jpg", n), exists(path))
    while (high < 9999 && TAKEN(high)) { low = high; high = high * 2 < 9999 ? high * 2 : 9999; }
    while (high - low > 1) {
        const int mid = (low + high) / 2;
        if (TAKEN(mid)) low = mid;
        else high = mid;
    }
    #undef TAKEN
    return high;
}

// A tile for Talk, small enough to load in an instant, plus the untouched full-size photo.
static bool save_photo(const save_t *photo)
{
    if (!exists(SD_ROOT)) return false;
    mkdir(ROOT, 0775);
    mkdir(PHOTOS, 0775);
    mkdir(ORIGINALS, 0775);
    char tile[sizeof(PHOTOS) + 40], original[sizeof(ORIGINALS) + 40];
    int slot = 1;
    do snprintf(tile, sizeof tile, PHOTOS "/%d_Photo %d.jpg", slot, slot);
    while (exists(tile) && ++slot <= TILES_PER_PAGE);
    if (slot > TILES_PER_PAGE) return false;  // six already; a grown-up removes some on a computer

    size_t small_size = 0;
    uint16_t *pixels = img_cover(photo->jpeg, photo->size, TILE_W * 2, TILE_H * 2, photo->turn);
    uint8_t *small = pixels ? img_to_jpeg(pixels, TILE_W * 2, TILE_H * 2, &small_size) : NULL;
    free(pixels);
    uint8_t tag[TURN_TAG_BYTES];
    jpeg_turn_tag(photo->turn, tag);
    snprintf(original, sizeof original, ORIGINALS "/Photo_%04d.jpg", next_original());
    bool ok = small && write_file(original, tag, sizeof tag, photo->jpeg + 2, photo->size - 2);
    if (ok && !write_file(tile, small, small_size, "", 0)) {
        unlink(original);
        ok = false;
    }
    free(small);
    ESP_LOGI(TAG, "%s: %s, %u KB", original, ok ? "saved" : "not saved", (unsigned)(photo->size / 1024));
    return ok;
}

// The card is slow, and a full-size photo is about a megabyte, so it is never touched on the main task.
static void loader(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);  // several requests while busy become one
        save_t *photo = atomic_exchange(&s_save, NULL);
        if (photo) {
            const bool ok = save_photo(photo);
            free(photo);
            if (ok) atomic_store(&s_reload, true);
            app_post(EV_PHOTO_SAVED, ok, 0);
        }
        if (!atomic_exchange(&s_reload, false)) continue;
        book_t *book = read_book();
        if (!book) continue;
        free_book(atomic_exchange(&s_fresh, book));
        app_post(EV_BOOK_READY, 0, 0);
    }
}

static void tiles_reload(void)
{
    atomic_store(&s_reload, true);
    xTaskNotifyGive(s_loader);
}

bool tiles_start(void)
{
    if (xTaskCreatePinnedToCoreWithCaps(loader, "tiles", 8192, NULL, 2, &s_loader, 0, MALLOC_CAP_SPIRAM) != pdPASS) return false;
    tiles_reload();
    return true;
}

bool tiles_ready(void) { return atomic_load(&s_fresh) != NULL; }

void tiles_show(void)
{
    book_t *book = atomic_exchange(&s_fresh, NULL);
    if (!book) {
        if (s_book || !(book = heap_caps_calloc(1, sizeof *book, MALLOC_CAP_SPIRAM))) return;
        load_built_in(book);
    }
    ui_set_book(book);  // after this the screen no longer uses the old one
    free_book(s_book);
    s_book = book;
}

void tiles_say(int index)
{
    const int page = index / TILES_PER_PAGE, slot = index % TILES_PER_PAGE;
    if (!s_book || page >= s_book->pages || slot >= s_book->counts[page]) return;
    audio_stop();
    free(s_sound);
    s_sound = NULL;
    const char *sound = s_book->tiles[page][slot].sound;
    const uint8_t *wav = NULL;
    size_t size = 0;
    if (sound[0] == '/') wav = s_sound = file_load(sound, MAX_SOUND_BYTES, &size);
    else asset_sound(sound, &wav, &size);
    // Card pulled out, or an unsupported recording: still say something useful.
    if (!wav || !audio_play(wav, size, 0))
        if (asset_sound("i_want_this", &wav, &size)) audio_play(wav, size, 0);
}

bool tiles_save_photo(const uint8_t *jpeg, size_t size, int turn)
{
    if (!s_loader || size < 4) return false;
    save_t *photo = heap_caps_malloc(sizeof *photo + size, MALLOC_CAP_SPIRAM);
    if (!photo) return false;
    photo->size = size;
    photo->turn = turn;
    memcpy(photo->jpeg, jpeg, size);
    free(atomic_exchange(&s_save, photo));
    xTaskNotifyGive(s_loader);
    return true;
}
