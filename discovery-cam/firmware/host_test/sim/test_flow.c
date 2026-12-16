// Plays a whole day with the device: the real main.c against the real server, with simulated hardware.
// Usage: test_flow assets.bin work_dir [mash seconds]   (run through run.sh)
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
// Positions are given as the person sees them; the glass reports where that is on the panel.
static void touch(int x, int y, bool down)
{
    switch (ui_turned()) {
    case 1: sim_touch(y, SCREEN_H - 1 - x, down); break;
    case 2: sim_touch(SCREEN_W - 1 - x, SCREEN_H - 1 - y, down); break;
    case 3: sim_touch(SCREEN_W - 1 - y, x, down); break;
    default: sim_touch(x, y, down);
    }
}
static void tap(int x, int y) { touch(x, y, true); rest(150); touch(x, y, false); rest(150); }
// Wait for a state, then for the screen to be drawn, as a person would.
#define reach(wanted, sim_ms) do { UNTIL(state() == (wanted), sim_ms); rest(500); } while (0)
static const char *s_dir;
static void shot(const char *name) { char p[256]; snprintf(p, sizeof p, "%s/%s.ppm", s_dir, name); rest(200); sim_screenshot(p); }
__attribute__((no_sanitize("thread"))) static int g_prefs_focus(void) { return *(volatile int16_t *)&g_prefs.focus; }
static void see(const char *what)  // tells the fake vision model what the next photo shows
{
    char p[256];
    snprintf(p, sizeof p, "%s/see", s_dir);
    FILE *f = fopen(p, "w");
    fputs(what, f);
    fclose(f);
}

#define SIDE (ui_turned() & 1)  // held on its side
#define TALK (SIDE ? 50 : 80), 25
#define CAMERA (SIDE ? 170 : 240), 25
#define SHUTTER (SIDE ? 120 : 160), (SIDE ? 256 : 440)
#define WANT (SIDE ? 360 : 210), (SIDE ? 100 : 430)
#define BACK (SIDE ? 360 : 50), (SIDE ? 260 : 430)
#define STAR (SIDE ? 204 : 284), 36
#define TEACHER_TALK 30, 28
#define AGAIN 80, (SIDE ? 212 : 440)
#define NEXT (SIDE ? 80 : 240), (SIDE ? 282 : 440)
#define SETUP_FLIP 80, 340
#define SETUP_MIRROR 240, 340
#define SETUP_UP 80, 390
#define SETUP_TURNING 240, 390
#define SETUP_FOCUS 80, 440
#define SETUP_DONE 240, 440

static void *app(void *arg) { (void)arg; app_main(); return NULL; }

static void turn_to(int turn)
{
    sim_tilt(turn, 0.5f);
    UNTIL(ui_turned() == turn, 3000);
    rest(600);
}

// The sensor is fixed to the case. So however the device is held, the live picture on the glass must keep the
// sensor's own top left (red) at the top left of the panel. If it does, the picture is upright for the child.
static void check_live_picture(void)
{
    static const int top[4] = {154, 0, 86, 240};
    const int y = top[ui_turned()] + 8;
    uint16_t c = 0;
    const int64_t end = now_ms() + 4000;
    do {
        rest(100);
        c = sim_panel(8, y);
    } while (((c >> 11) < 28 || (c >> 5 & 63) > 12 || (c & 31) > 6) && now_ms() < end);
    if ((c >> 11) < 28 || (c >> 5 & 63) > 12 || (c & 31) > 6) fprintf(stderr, "turn %d shows %04x\n", ui_turned(), c);
    CHECK((c >> 11) >= 28 && (c >> 5 & 63) <= 12 && (c & 31) <= 6);
}

// What the vision model was really given.
static void check_seen(const char *want)
{
    char p[256], got[32] = "";
    snprintf(p, sizeof p, "%s/got", s_dir);
    FILE *f = fopen(p, "r");
    if (f) { CHECK(fgets(got, sizeof got, f)); fclose(f); }
    if (strcmp(got, want)) fprintf(stderr, "the model got %s, wanted %s\n", got, want);
    CHECK(!strcmp(got, want));
}

// The very first start opens setup by itself. Everything in it must stick.
static void set_up(void)
{
    reach(GROWN_UP_SETUP, 5000);
    if (getenv("SIM_SLOW_CAMERA")) UNTIL(sim_frames_taken() > 3, 20000);
    rest(500);
    shot("flow_setup");
    CHECK(sim_photo_flips() == 1);             // the new starting point: half a turn from the old picture
    tap(SETUP_FLIP); rest(300);
    CHECK(sim_photo_flips() == 2);             // half a turn changes both
    tap(SETUP_MIRROR); rest(300);
    CHECK(sim_photo_flips() == 3);
    tap(SETUP_MIRROR); tap(SETUP_FLIP); rest(300);
    CHECK(sim_photo_flips() == 1);

    tap(SETUP_FOCUS);
    rest(9000);
    shot("flow_setup_focus");
    CHECK(g_prefs_focus() == (getenv("SIM_FOCUS") ? 639 : FOCUS_NONE));

    sim_tilt(0, 0.3f); rest(1000);
    tap(SETUP_TURNING);                        // refuses until it knows which way is up
    tap(SETUP_UP); rest(300);
    tap(SETUP_UP); rest(300);                  // not turned yet: asks again
    sim_tilt(1, 0.3f); rest(1500);
    CHECK(ui_turned() == 0);                   // setup itself never turns
    tap(SETUP_UP); rest(300);
    shot("flow_setup_done");
    sim_tilt(0, 0.3f); rest(1000);
    tap(SETUP_DONE);
    reach(AAC_PICTURE_BOOK, 1000);
    CHECK(sim_frames_out() <= 1);
    puts("first start and setup: ok");
}

static void hold_every_way(void)
{
    static const char *const seen[4] = {"1024x768 red", "768x1024 blue", "1024x768 yellow", "768x1024 green"};
    char name[32];
    for (int i = 1; i <= 4; i++) {
        const int turn = i % 4;
        turn_to(turn);
        uint64_t heard = sim_audio_bytes();
        snprintf(name, sizeof name, "turn%d_talk", turn); shot(name);
        tap(80, 120);
        UNTIL(sim_audio_bytes() > heard + 10000, 3000);

        tap(CAMERA);
        reach(CAMERA_VIEWFINDER, 2000);
        check_live_picture();
        snprintf(name, sizeof name, "turn%d_camera", turn); shot(name);
        tap(SHUTTER);
        reach(SNAP_TO_SHOW_OFFLINE, 8000);
        snprintf(name, sizeof name, "turn%d_snap", turn); shot(name);
        heard = sim_audio_bytes();
        tap(WANT);
        UNTIL(sim_audio_bytes() > heard + 10000, 3000);
        turn_to((turn + 1) % 4);               // the photo follows when the device is turned to show someone
        snprintf(name, sizeof name, "turn%d_snap_after", turn); shot(name);
        tap(BACK);
        reach(CAMERA_VIEWFINDER, 2000);
        tap(TALK);
        reach(AAC_PICTURE_BOOK, 2000);
    }
    turn_to(1);
    sim_tilt(1, 1); rest(3000);
    CHECK(ui_turned() == 1);                   // laid on the table: stays as it was
    turn_to(0);

    sim_wifi(true);
    UNTIL(quest_waiting(), 90000);
    see("target");
    for (int turn = 0; turn < 4; turn++) {
        turn_to(turn);
        tap(CAMERA);
        reach(CAMERA_VIEWFINDER, 2000);
        UNTIL(quest_waiting(), 20000);
        check_live_picture();
        snprintf(name, sizeof name, "turn%d_quest", turn); shot(name);
        tap(SHUTTER);
        rest(300);
        snprintf(name, sizeof name, "turn%d_still", turn); shot(name);
        reach(TEACHER_3X_PLAYBACK, 20000);
        check_seen(seen[turn]);                // full photo in, upright and sensibly sized picture out
        UNTIL(teach_phase() == TEACH_LESSON, 20000);
        rest(800);
        snprintf(name, sizeof name, "turn%d_teacher", turn); shot(name);
        UNTIL(teach_phase() == TEACH_DONE, 40000);
        rest(300);
        snprintf(name, sizeof name, "turn%d_teacher_done", turn); shot(name);
        tap(NEXT);
        reach(CAMERA_VIEWFINDER, 2000);
        tap(TALK);
        reach(AAC_PICTURE_BOOK, 2000);
    }
    turn_to(0);
    sim_wifi(false);

    // Shaky hands: it waits for a better moment, but not for ever.
    tap(CAMERA);
    reach(CAMERA_VIEWFINDER, 2000);
    rest(1500);
    sim_shake(60);
    tap(SHUTTER);
    reach(SNAP_TO_SHOW_OFFLINE, 8000);
    sim_shake(0);
    tap(BACK);
    // Walking off while the photo is being taken.
    rest(1500);
    tap(SHUTTER);
    tap(TALK);
    reach(AAC_PICTURE_BOOK, 1000);
    tap(CAMERA);
    reach(CAMERA_VIEWFINDER, 1000);
    check_live_picture();
    tap(TALK);

    // BOOT held on the Talk page opens setup; turning can be switched off there.
    sim_hold_button(true); rest(4000); sim_hold_button(false);
    reach(GROWN_UP_SETUP, 1000);
    tap(SETUP_TURNING);
    tap(SETUP_DONE);
    reach(AAC_PICTURE_BOOK, 1000);
    sim_tilt(2, 0.3f); rest(3000);
    CHECK(ui_turned() == 0);
    sim_hold_button(true); rest(4000); sim_hold_button(false);
    reach(GROWN_UP_SETUP, 1000);
    tap(SETUP_TURNING);
    tap(SETUP_DONE);
    UNTIL(ui_turned() == 2, 3000);
    turn_to(0);
    sim_battery(12);
    rest(31000);
    shot("flow_battery");
    turn_to(1);
    shot("turn1_battery");
    turn_to(0);
    sim_battery(-1);
    puts("held every way round: ok");
}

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
    reach(SNAP_TO_SHOW_OFFLINE, 20000);
    heard = sim_audio_bytes();
    tap(WANT);
    UNTIL(sim_audio_bytes() > heard + 10000, 3000);
    shot("flow_snap");
    CHECK(sim_frames_out() == 1);  // camera stays stopped while the photo is shown
    tap(STAR);
    UNTIL(access(SD_ROOT "/tiles/9_My photos/1_Photo 1.jpg", F_OK) == 0, 8000);
    CHECK(access(SD_ROOT "/photos/Photo_0001.jpg", F_OK) == 0);
    rest(3000);
    tap(BACK);
    reach(CAMERA_VIEWFINDER, 2000);
    rest(1000);
    sim_press_button();  // the physical shutter works too
    reach(SNAP_TO_SHOW_OFFLINE, 8000);
    tap(BACK);
    tap(TALK);
    reach(AAC_PICTURE_BOOK, 2000);
    bsp_display_lock(0);
    CHECK(lv_obj_get_child_count(lv_obj_get_child(lv_obj_get_child(lv_screen_active(), 0), 0)) == 4);  // 3 built-in + photos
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
    reach(FREEZE_AND_UPLOAD_WIFI, 8000);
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
    reach(FREEZE_AND_UPLOAD_WIFI, 8000);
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
    reach(FREEZE_AND_UPLOAD_WIFI, 8000);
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
    reach(FREEZE_AND_UPLOAD_WIFI, 8000);
    sim_wifi(false);
    learn();
    tap(NEXT);
    reach(CAMERA_VIEWFINDER, 2000);
    rest(1500);
    tap(SHUTTER);
    reach(SNAP_TO_SHOW_OFFLINE, 8000);  // and now it is a plain camera again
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
        if (rand_r(&seed) % 12 == 0) sim_tilt(rand_r(&seed) % 4, (rand_r(&seed) % 10) / 10.0f);
        if (rand_r(&seed) % 15 == 0) sim_shake(rand_r(&seed) % 3 * 20);
        CHECK(sim_frames_out() <= 1);
    }
    sim_shake(0);
    if (!getenv("SIM_NO_MOTION")) turn_to(0);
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
    reach(GROWN_UP_SETUP, 5000);
    tap(SETUP_DONE);
    reach(AAC_PICTURE_BOOK, 2000);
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
    CHECK(argc >= 3);
    s_dir = argv[2];
    const int mash_s = argc > 3 ? atoi(argv[3]) : 300;
    signal(SIGALRM, stuck);
    alarm(getenv("SIM_NO_SPEAKER") ? 60 : 900);
    FILE *f = fopen(argv[1], "rb");
    fseek(f, 0, SEEK_END);
    sim_assets_size = ftell(f);
    rewind(f);
    sim_assets = aligned_alloc(16, (sim_assets_size + 15) & ~15u);
    CHECK(fread(sim_assets, 1, sim_assets_size, f) == sim_assets_size);
    fclose(f);
    char small[256], full[256];
    snprintf(small, sizeof small, "%s/preview.jpg", s_dir);
    snprintf(full, sizeof full, "%s/full.jpg", s_dir);
    sim_load_photo(small, full);
    pthread_t t;
    pthread_create(&t, NULL, app, NULL);
    rest(getenv("SIM_NO_SPEAKER") ? 300 : 3000);
    if (getenv("SIM_NO_SPEAKER")) {
        without_speaker();
        puts("broken speaker: ok");
        fflush(stdout);
        _exit(0);
    }
    if (getenv("SIM_NO_MOTION")) {             // the motion chip is dead: everything else still works, upright
        reach(GROWN_UP_SETUP, 5000);
        tap(SETUP_UP);
        tap(SETUP_DONE);
        reach(AAC_PICTURE_BOOK, 2000);
    } else {
        set_up();
        hold_every_way();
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
