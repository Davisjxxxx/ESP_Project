// Plays a whole day with the device: the real main.c against the real server, with simulated hardware.
// Usage: test_flow assets.bin photo.jpg screenshot_dir   (run through run.sh)
#include "../../main/main.c"
#include <signal.h>
#ifdef __SANITIZE_ADDRESS__
#include <sanitizer/lsan_interface.h>
#endif
#include <time.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAILED line %d: %s (state %s)\n", __LINE__, #c, fsm_name(state())); exit(1); } } while (0)
#define UNTIL(c, sim_ms) do { const int64_t end_ = now_ms() + (sim_ms); while (!(c)) { if (now_ms() > end_) CHECK(c); usleep(2000); } } while (0)

// The sanitizers cannot see that a test peeking at app state is harmless, so peek in one exempt place.
__attribute__((no_sanitize("thread"))) static state_t state(void) { return *(volatile state_t *)&s_state; }
__attribute__((no_sanitize("thread"))) static int teach_phase(void) { return *(volatile int *)&s_teach; }
__attribute__((no_sanitize("thread"))) static bool quest_waiting(void)
{
    return *(volatile bool *)&s_quest_ready && !*(volatile bool *)&s_quest_used;
}
__attribute__((no_sanitize("thread"))) static void quest_name(char out[32])
{
    const volatile char *id = net_quest()->id;
    for (int i = 0; i < 32; i++) out[i] = id[i];
}
static void rest(int sim_ms) { usleep(sim_ms * 1000 / SPEED); }
static void tap(int x, int y) { sim_touch(x, y, true); rest(150); sim_touch(x, y, false); rest(150); }
// Wait for a state, then for the screen to be drawn, as a person would.
#define reach(wanted, sim_ms) do { UNTIL(state() == (wanted), sim_ms); rest(500); } while (0)
static const char *s_dir;
static void shot(const char *name) { char p[256]; snprintf(p, sizeof p, "%s/%s.ppm", s_dir, name); rest(200); sim_screenshot(p); }
static void see(const char *what)  // tells the fake vision model what the next photo shows
{
    char p[256];
    snprintf(p, sizeof p, "%s/see", s_dir);
    FILE *f = fopen(p, "w");
    fputs(what, f);
    fclose(f);
}

#define TALK 80, 25
#define CAMERA 240, 25
#define SHUTTER 160, 440
#define WANT 210, 430
#define BACK 50, 430
#define STAR 284, 36
#define TEACHER_TALK 30, 28
#define AGAIN 80, 440
#define NEXT 240, 440

static void *app(void *arg) { (void)arg; app_main(); return NULL; }

static void away_from_home(void)
{
    uint64_t heard = sim_audio_bytes();
    tap(80, 120);
    UNTIL(sim_audio_bytes() > heard + 10000, 3000);
    tap(CAMERA);
    reach(CAMERA_VIEWFINDER, 2000);
    if (getenv("SIM_SLOW_CAMERA")) UNTIL(sim_frames_taken() > 3, 20000);  // it must fix itself, with nobody touching it
    rest(1500);
    tap(SHUTTER);
    reach(SNAP_TO_SHOW_OFFLINE, 3000);
    heard = sim_audio_bytes();
    tap(WANT);
    UNTIL(sim_audio_bytes() > heard + 10000, 3000);
    shot("flow_snap");
    CHECK(sim_frames_out() == 1);  // camera stays stopped while the photo is shown
    tap(STAR);
    UNTIL(access(SD_ROOT "/tiles/9_My photos/1_Photo 1.jpg", F_OK) == 0, 3000);
    rest(3000);
    tap(BACK);
    reach(CAMERA_VIEWFINDER, 2000);
    sim_press_button();  // the physical shutter works too
    reach(SNAP_TO_SHOW_OFFLINE, 3000);
    tap(BACK);
    tap(TALK);
    reach(AAC_PICTURE_BOOK, 2000);
    bsp_display_lock(0);
    CHECK(lv_obj_get_child_count(lv_obj_get_child(lv_obj_get_child(lv_screen_active(), 1), 0)) == 4);  // 3 built-in + photos
    bsp_display_unlock();
}

static void learn(void)
{
    reach(TEACHER_3X_PLAYBACK, 20000);
    UNTIL(teach_phase() == TEACH_DONE, 40000);
    rest(500);
}

// Simulate authenticated locator events without relying on a desktop in the test.
static void find_camera(void)
{
    CHECK(state() == AAC_PICTURE_BOOK);
    const uint64_t before = sim_audio_bytes();
    app_post(EV_LOCATE, 30000, 123);
    UNTIL(sim_audio_bytes() > before + 50000, 5000);  // at least two chimes
    tap(160, 240);  // Stop sound
    rest(300);
    uint64_t quiet = sim_audio_bytes();
    app_post(EV_LOCATE, 30000, 123);  // stale request
    rest(2500);
    CHECK(sim_audio_bytes() == quiet);
    app_post(EV_LOCATE, 1000, 124);
    UNTIL(sim_audio_bytes() > quiet + 10000, 2000);
    rest(1400);
    quiet = sim_audio_bytes();
    rest(2400);
    CHECK(sim_audio_bytes() == quiet);
    app_post(EV_LOCATE, 30000, 125);
    UNTIL(sim_audio_bytes() > quiet + 10000, 2000);
    sim_press_button();
    rest(500);
    quiet = sim_audio_bytes();
    rest(2500);
    CHECK(sim_audio_bytes() == quiet && state() == AAC_PICTURE_BOOK);
    tap(80, 120);
    UNTIL(sim_audio_bytes() > quiet + 10000, 3000);
    puts("locator sound, mute, expiry, duplicate, BOOT and Talk: ok");
}

static void at_home(void)
{
    sim_wifi(true);
    UNTIL(quest_waiting(), 90000);  // reconnects on its own, up to a minute
    find_camera();
    tap(CAMERA);
    reach(CAMERA_VIEWFINDER, 2000);
    rest(1500);
    shot("flow_quest");

    char first[32], second[32];
    quest_name(first);
    see("target");
    tap(SHUTTER);
    reach(FREEZE_AND_UPLOAD_WIFI, 3000);
    learn();
    shot("flow_teacher");
    CHECK(sim_frames_out() <= 1);
    uint64_t heard = sim_audio_bytes();
    tap(AGAIN);
    UNTIL(teach_phase() == TEACH_LESSON, 3000);
    UNTIL(teach_phase() == TEACH_DONE, 40000);
    rest(500);
    CHECK(sim_audio_bytes() > heard + 100000);
    tap(NEXT);
    reach(CAMERA_VIEWFINDER, 2000);
    rest(300);
    UNTIL(quest_waiting(), 20000);
    quest_name(second);
    CHECK(strcmp(first, second));  // a new word

    // Wrong object twice: one gentle retry, then practice anyway.
    see("a cloud");
    rest(1500);
    tap(SHUTTER);
    reach(FREEZE_AND_UPLOAD_WIFI, 3000);
    reach(CAMERA_VIEWFINDER, 20000);
    rest(1500);
    tap(SHUTTER);
    learn();

    // Talking interrupts a lesson instantly, and the camera still works afterwards.
    tap(AGAIN);
    rest(1000);
    tap(TEACHER_TALK);
    reach(AAC_PICTURE_BOOK, 1000);
    CHECK(audio_position_ms() == -1);
    UNTIL(quest_waiting(), 20000);

    // Moving on after the first repetition: no need to sit through all three.
    tap(CAMERA);
    rest(1500);
    see("target");
    quest_name(first);
    tap(SHUTTER);
    reach(TEACHER_3X_PLAYBACK, 20000);
    UNTIL(teach_phase() == TEACH_LESSON, 20000);
    rest(4500);
    CHECK(teach_phase() == TEACH_LESSON);
    tap(NEXT);
    reach(CAMERA_VIEWFINDER, 1000);
    UNTIL(quest_waiting(), 20000);
    quest_name(second);
    CHECK(strcmp(first, second));
    tap(TALK);
    reach(AAC_PICTURE_BOOK, 1000);

    // Leaving mid-upload: the camera must be free again long before the answer, which must be ignored.
    tap(CAMERA);
    rest(1500);
    see("slow");
    tap(SHUTTER);
    reach(FREEZE_AND_UPLOAD_WIFI, 3000);
    tap(TALK);
    reach(AAC_PICTURE_BOOK, 1000);
    tap(CAMERA);
    reach(CAMERA_VIEWFINDER, 1000);
    const uint32_t frames = sim_frames_taken();
    rest(2000);
    CHECK(sim_frames_taken() > frames + 5);
    tap(TALK);
    rest(20000);
    CHECK(state() == AAC_PICTURE_BOOK);

    // Wi-Fi dies during the upload: the lesson is already in memory, so practice still happens.
    tap(CAMERA);
    rest(2500);
    see("slow");
    tap(SHUTTER);
    reach(FREEZE_AND_UPLOAD_WIFI, 5000);
    sim_wifi(false);
    learn();
    tap(NEXT);
    reach(CAMERA_VIEWFINDER, 2000);
    rest(1500);
    tap(SHUTTER);
    reach(SNAP_TO_SHOW_OFFLINE, 3000);  // and now it is a plain camera again
    tap(BACK);
    tap(TALK);
}

// An excited child: random taps, swipes and button presses while Wi-Fi comes and goes.
static void mash(int sim_seconds)
{
    unsigned seed = 7;
    see("target");
    const int64_t end = now_ms() + sim_seconds * 1000;
    for (int i = 0; now_ms() < end; i++) {
        if (i % 60 == 0) sim_wifi(rand_r(&seed) % 3 != 0);
        const int x = rand_r(&seed) % 320, y = rand_r(&seed) % 480;
        sim_touch(x, y, true);
        rest(30 + rand_r(&seed) % 120);
        if (rand_r(&seed) % 6 == 0) for (int dx = 0; dx < 120; dx += 20) { sim_touch(x + (x > 160 ? -dx : dx), y, true); rest(20); }
        sim_touch(x, y, false);
        rest(20 + rand_r(&seed) % 200);
        if (rand_r(&seed) % 10 == 0) sim_press_button();
        CHECK(sim_frames_out() <= 1);
    }
    // Whatever state that left behind, talking works within a second.
    for (int i = 0; i < 3 && state() != AAC_PICTURE_BOOK; i++) { tap(BACK); tap(TEACHER_TALK); tap(TALK); }
    reach(AAC_PICTURE_BOOK, 1000);
    rest(1000);
    const uint64_t heard = sim_audio_bytes();
    tap(80, 120);
    UNTIL(sim_audio_bytes() > heard + 10000, 3000);
}

// A broken speaker must cost the sound and nothing else.
static atomic_bool s_flood;
static void *flood(void *arg)  // an excited child keeps the event queue full the whole time
{
    (void)arg;
    while (atomic_load(&s_flood)) post_touch(EV_WANT, 0);
    return NULL;
}
static void without_speaker(void)
{
    sim_wifi(true);
    for (int i = 0; i < 6; i++) tap(80, 120);  // while the speaker is still failing to start
    UNTIL(quest_waiting(), 90000);
    tap(CAMERA);
    reach(CAMERA_VIEWFINDER, 2000);
    rest(1500);
    tap(SHUTTER);
    pthread_t t;
    atomic_store(&s_flood, true);
    pthread_create(&t, NULL, flood, NULL);
    UNTIL(state() == TEACHER_3X_PLAYBACK && teach_phase() == TEACH_DONE, 20000);
    atomic_store(&s_flood, false);
    pthread_join(t, NULL);
    rest(500);
    tap(NEXT);
    reach(CAMERA_VIEWFINDER, 2000);
    tap(TALK);
    reach(AAC_PICTURE_BOOK, 2000);
}

static void stuck(int sig) { (void)sig; fprintf(stderr, "DEADLOCK: no progress\n"); _exit(2); }

int main(int argc, char **argv)
{
    CHECK(argc >= 4);
    s_dir = argv[3];
    const int mash_s = argc > 4 ? atoi(argv[4]) : 300;
    signal(SIGALRM, stuck);
    alarm(getenv("SIM_NO_SPEAKER") ? 60 : 900);
    FILE *f = fopen(argv[1], "rb");
    fseek(f, 0, SEEK_END);
    sim_assets_size = ftell(f);
    rewind(f);
    sim_assets = aligned_alloc(16, (sim_assets_size + 15) & ~15u);
    CHECK(fread(sim_assets, 1, sim_assets_size, f) == sim_assets_size);
    fclose(f);
    sim_load_photo(argv[2]);
    pthread_t t;
    pthread_create(&t, NULL, app, NULL);
    rest(getenv("SIM_NO_SPEAKER") ? 300 : 3000);
    if (getenv("SIM_NO_SPEAKER")) {
        without_speaker();
        puts("broken speaker: ok");
        fflush(stdout);
        _exit(0);
    }
    shot("flow_boot");
    away_from_home();
    puts("away from home: ok");
    at_home();
    puts("at home: ok");
    mash(mash_s);
    puts("button mashing: ok");
#ifdef __SANITIZE_ADDRESS__
    bsp_display_lock(0);
    CHECK(!__lsan_do_recoverable_leak_check());
    puts("no memory leaks: ok");
#endif
    fflush(stdout);
    _exit(0);
}
