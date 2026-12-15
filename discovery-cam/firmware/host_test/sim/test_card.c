// The real tile loader against the sort of microSD card a busy parent makes. Prepared by make_test_card.py.
#include <assert.h>
#include "../../main/tiles.c"

static const book_t *s_shown;
void ui_set_book(const book_t *book) { s_shown = book; }
void audio_stop(void) {}
static size_t s_played;
bool audio_play(const uint8_t *wav, size_t size, uint32_t tag) { (void)tag; wav_t w; s_played = wav_parse(wav, size, &w) ? size : 0; return s_played; }

void app_post(event_t type, int value, uint32_t tag) { (void)type; (void)value; (void)tag; }
static void load(void) { atomic_store(&s_fresh, read_book()); tiles_show(); }

static const tile_t *tile(const char *label)
{
    for (int p = 0; p < s_shown->pages; p++)
        for (int i = 0; i < s_shown->counts[p]; i++)
            if (!strcmp(s_shown->tiles[p][i].label, label)) return &s_shown->tiles[p][i];
    return NULL;
}
static uint16_t middle(const tile_t *t) { return ((const uint16_t *)t->image.data)[TILE_H / 2 * TILE_W + TILE_W / 2]; }

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *f = fopen(argv[1], "rb");
    fseek(f, 0, SEEK_END);
    sim_assets_size = ftell(f);
    rewind(f);
    sim_assets = aligned_alloc(16, (sim_assets_size + 15) & ~15u);
    assert(fread(sim_assets, 1, sim_assets_size, f) == sim_assets_size && assets_init(sim_assets, sim_assets_size));
    fclose(f);
    bsp_display_start();  // the PNG decoder needs LVGL running, as on the device

    tiles_show();                // card not read yet: the built-in book is there at once
    assert(s_shown->pages == 3 && !strcmp(s_shown->tiles[0][4].label, "Help"));

    load();
    assert(s_shown->pages == 2);  // the empty folder and the folder of junk make no page
    assert(!strcmp(s_shown->tiles[0][0].label, "Grandma") && s_shown->counts[0] == 4);
    assert(middle(tile("Grandma")) == 0xF800);       // 12-megapixel phone JPEG, red in the middle
    assert((middle(tile("Dog")) & 0x07E0) > 0x0600); // transparent PNG over white
    assert(tile("Tall") && tile("Wide"));            // extreme shapes
    assert(!tile("Broken") && !tile("Progressive") && !tile("Huge") && !tile("Grandma copy"));
    assert(s_shown->counts[1] == 6);                 // ten pictures, the first six by name

    tiles_say(0);
    assert(s_played > 1000);                         // her own recording
    const size_t own = s_played;
    tiles_say(1);
    assert(s_played > 1000 && s_played != own);      // no recording: falls back to "I want this"
    tiles_say(2);
    assert(s_played > 1000 && s_played != own);      // unusable recording: same
    tiles_say(999);
    tiles_say(-1 + TILES_PER_PAGE * MAX_PAGES);

    const uint8_t photo[] = {0xFF, 0xD8, 0xFF, 0xD9};
    for (int i = 0; i < 6; i++) assert(tiles_add_photo(photo, sizeof photo));
    assert(!tiles_add_photo(photo, sizeof photo));   // full: refuses, never overwrites
    load();
    assert(s_shown->pages == 2);                     // unreadable photos are skipped, nothing crashes
    puts("messy card tests passed");
}
