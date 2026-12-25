/* DSi backend for port/platform/platform.h (libnds 2 / calico). */
#include <nds.h>
#include <stdalign.h>
#include <fat.h>
#include <filesystem.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "frame.h"
#include "vdp1_gx.h"
#include "platform/platform.h"

/* `make dsi` packs the game files into the ROM's NitroFS. An SD card copy is
 * still honoured, for builds made without them. */
static const char *const roots[] = { "nitro:/", "sd:/nights/" };
static const char *data_root;

static uint32_t pad_held, pad_pressed;

/* Provisional layout: A/B/Y are the Saturn's three main buttons. */
static uint32_t map_keys(uint32_t k)
{
    uint32_t p = 0;
    if (k & KEY_RIGHT)  p |= PAD_RIGHT;
    if (k & KEY_LEFT)   p |= PAD_LEFT;
    if (k & KEY_DOWN)   p |= PAD_DOWN;
    if (k & KEY_UP)     p |= PAD_UP;
    if (k & KEY_START)  p |= PAD_START;
    if (k & KEY_A)      p |= PAD_A;
    if (k & KEY_B)      p |= PAD_B;
    if (k & KEY_Y)      p |= PAD_C;
    if (k & KEY_X)      p |= PAD_X;
    if (k & KEY_SELECT) p |= PAD_Z;
    if (k & KEY_L)      p |= PAD_L;
    if (k & KEY_R)      p |= PAD_R;
    return p;
}

static void path_for(char *buf, size_t n, const char *root, const char *name)
{
    snprintf(buf, n, "%s%s", root, name);
}

/* melonDS's emulated DSi SD card reports 240 MB whatever the image size, so the
 * partition it formats runs past the end of the card and the volume manager's
 * partition probe rejects it. Same card through an interface with an unknown
 * size: the probe has nothing to check the partition against. */
static bool sd_startup(void)     { return blkDevInit(BlkDevice_TwlSdCard); }
static bool sd_inserted(void)    { return blkDevIsPresent(BlkDevice_TwlSdCard); }
/* The driver DMAs straight into the buffer, so it has to be cache-line
 * aligned; the FAT layer's own buffers aren't always. */
static u8 bounce[512] ALIGN(32);

static bool sd_read(sec_t first, sec_t n, void *buf)
{
    if (((uintptr_t)buf & 31) == 0)
        return blkDevReadSectors(BlkDevice_TwlSdCard, buf, first, n);
    for (sec_t i = 0; i < n; i++) {
        if (!blkDevReadSectors(BlkDevice_TwlSdCard, bounce, first + i, 1))
            return false;
        memcpy((u8 *)buf + i * 512, bounce, 512);
    }
    return true;
}
static bool sd_write(sec_t first, sec_t n, const void *buf)
{
    if (((uintptr_t)buf & 31) == 0)
        return blkDevWriteSectors(BlkDevice_TwlSdCard, buf, first, n);
    for (sec_t i = 0; i < n; i++) {
        memcpy(bounce, (const u8 *)buf + i * 512, 512);
        if (!blkDevWriteSectors(BlkDevice_TwlSdCard, bounce, first + i, 1))
            return false;
    }
    return true;
}
static bool sd_nop(void) { return true; }

static const DISC_INTERFACE sd_unchecked = {
    .ioType = 0x4B434E55, /* "UNCK" */
    .features = FEATURE_MEDIUM_CANREAD | FEATURE_MEDIUM_CANWRITE,
    .startup = sd_startup,
    .isInserted = sd_inserted,
    .readSectors = sd_read,
    .writeSectors = sd_write,
    .clearStatus = sd_nop,
    .shutdown = sd_nop,
};

static bool mount_sd_unchecked(void)
{
    return dvmProbeMountDiscIface("sd", &sd_unchecked, 0, 0) != 0;
}

static volatile uint32_t vblanks;

static void count_vblank(void)
{
    vblanks++;
    vdp1_gx_vblank();
}

uint32_t frame_vblanks(void)
{
    return vblanks;
}

static volatile bool idle_on;
static volatile uint32_t idle_cycles_hi, idle_cycles_lo;   /* bus cycles */
static Thread idle_thread;
static alignas(8) uint8_t idle_stack[512];

/* Consecutive readings a few cycles apart mean nothing else ran between. */
static int idle_main(void *arg)
{
    (void)arg;
    uint32_t last = cpuGetTiming();
    uint64_t n = 0;
    while (idle_on) {
        uint32_t t = cpuGetTiming(), d = t - last;
        last = t;
        if (d < 2048)           /* a gap longer than ~60 us: something else ran */
            n += d;
        idle_cycles_lo = (uint32_t)n;
        idle_cycles_hi = (uint32_t)(n >> 32);
    }
    return 0;
}

void frame_idle_meter(bool on)
{
    if (on == idle_on)
        return;
    idle_on = on;
    if (on) {
        idle_cycles_lo = idle_cycles_hi = 0;
        threadPrepare(&idle_thread, idle_main, NULL, &idle_stack[sizeof idle_stack], 0x3F);
        threadStart(&idle_thread);
    } else {
        threadJoin(&idle_thread);
    }
}

uint64_t frame_idle_us(void)
{
    uint64_t n = (uint64_t)idle_cycles_hi << 32 | idle_cycles_lo;
    return n * 1000000ull / BUS_CLOCK;
}

bool plat_init(void)
{
    irqSet(IRQ_VBLANK, count_vblank);
    irqEnable(IRQ_VBLANK);
    /* The log on the bottom screen, in bank H (32 KB), so bank C is free for
     * 3D textures (vdp1_gx.c). */
    videoSetModeSub(MODE_0_2D);
    vramSetBankH(VRAM_H_SUB_BG);
    consoleInit(NULL, 0, BgType_Text4bpp, BgSize_T_256x256, 31, 0, false, true);
    cpuStartTiming(0);

    bool nitro = nitroFSInit(NULL);
    bool sd = fatInitDefault() || (isDSiMode() && mount_sd_unchecked());
    if (!nitro && !sd) {
        plat_log("No game files in the ROM, and no SD card.\n");
        return false;
    }
    for (size_t i = 0; i < sizeof roots / sizeof roots[0]; i++) {
        char path[64];
        struct stat st;
        path_for(path, sizeof path, roots[i], "0NIGHTS");
        if (stat(path, &st) == 0) {
            data_root = roots[i];
            return true;
        }
    }
    plat_log("Game files not found.\nBuild with `make dsi` after\n`make setup`.\n");
    return false;
}

const char *plat_data_root(void)
{
    return data_root ? data_root : "(none)";
}

long plat_file_size(const char *name)
{
    char path[64];
    struct stat st;
    if (!data_root)
        return -1;
    path_for(path, sizeof path, data_root, name);
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

long plat_file_read(const char *name, void *dst, size_t max)
{
    char path[64];
    if (!data_root)
        return -1;
    path_for(path, sizeof path, data_root, name);
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    size_t got = fread(dst, 1, max, f);
    bool err = ferror(f);
    fclose(f);
    return err ? -1 : (long)got;
}

/* A card's folder for the saves: the DSi's own slot, or a flashcart's. */
static const char *save_root(void)
{
    static const char *const cards[] = { "sd:/", "fat:/" };
    static const char *const folders[] = { "sd:/nights/", "fat:/nights/" };
    struct stat st;
    for (size_t i = 0; i < sizeof cards / sizeof cards[0]; i++)
        if (stat(cards[i], &st) == 0 && (stat(folders[i], &st) == 0 || mkdir(folders[i], 0777) == 0))
            return folders[i];
    return NULL;
}

static long read_whole(const char *path, void *dst, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    size_t got = fread(dst, 1, max, f);
    bool err = ferror(f);
    fclose(f);
    return err ? -1 : (long)got;
}

/* A write goes to NAME.new, which then takes NAME's place: FAT can't rename onto a file, so
 * for a moment only NAME.new is there. */
long plat_save_read(const char *name, void *dst, size_t max)
{
    char path[64], fresh[72];
    const char *root = save_root();
    if (!root)
        return -1;
    path_for(path, sizeof path, root, name);
    long got = read_whole(path, dst, max);
    if (got >= 0)
        return got;
    snprintf(fresh, sizeof fresh, "%s.new", path);
    return read_whole(fresh, dst, max);
}

bool plat_save_write(const char *name, const void *src, size_t size)
{
    enum { MOST = 4096 };
    static uint8_t again[MOST];
    char path[64], fresh[72];
    const char *root = save_root();
    if (!root || size > MOST)
        return false;
    path_for(path, sizeof path, root, name);
    snprintf(fresh, sizeof fresh, "%s.new", path);
    FILE *f = fopen(fresh, "wb");
    if (!f)
        return false;
    bool ok = fwrite(src, 1, size, f) == size;
    ok &= fclose(f) == 0;
    if (!ok || read_whole(fresh, again, MOST) != (long)size || memcmp(again, src, size) != 0) {
        remove(fresh);
        return false;
    }
    remove(path);
    return rename(fresh, path) == 0;
}

uint32_t plat_pad_held(void)    { return pad_held; }
uint32_t plat_pad_pressed(void) { return pad_pressed; }

bool plat_frame_end(void)
{
    if (!pmMainLoop())
        return false;
    threadWaitForVBlank();      /* other threads run meanwhile */
    scanKeys();
    pad_held = map_keys(keysHeld());
    pad_pressed = map_keys(keysDown());
    return true;
}

/* cpuGetTiming wraps every ~128 s; called more often than that, the
 * difference since the last call is always right. */
uint64_t plat_time_us(void)
{
    static uint64_t total;
    static uint32_t last;
    uint32_t now = cpuGetTiming();
    total += now - last;
    last = now;
    return total * 1000000ull / BUS_CLOCK;
}

/* Everything logged, plus the self-check result, for tools/dsi_run.py to read
 * over melonDS's GDB stub. It finds this by symbol in nights.elf. */
enum { REPORT_RUNNING, REPORT_OK, REPORT_FAILED };
#define MAX_SHOTS 24
struct report {
    char magic[8] __attribute__((nonstring));
    uint32_t status;
    uint32_t len;
    uint32_t n_shots;
    struct {
        uint32_t addr;   /* 256x192 RGB555 capture */
        char label[12];
    } shots[MAX_SHOTS];
    char text[8192];
};
struct report dsi_report = { .magic = "NIGHTSLG", .status = REPORT_RUNNING };

/* The harness reads RAM, not the ARM9's write-back data cache. */
static void report_sync(void)
{
    DC_FlushRange(&dsi_report, sizeof dsi_report);
}

void plat_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);

    size_t room = sizeof dsi_report.text - dsi_report.len;
    if (room > 1) {
        va_start(ap, fmt);
        int n = vsnprintf(dsi_report.text + dsi_report.len, room, fmt, ap);
        va_end(ap);
        if (n > 0)
            dsi_report.len += (size_t)n < room ? (size_t)n : room - 1;
        report_sync();
    }
}

void plat_set_result(bool ok)
{
    dsi_report.status = ok ? REPORT_OK : REPORT_FAILED;
    report_sync();
}

/* Display capture of the main screen into VRAM bank D, copied to RAM where the
 * harness reads it. The capture runs while the next frame is displayed. */
enum { SHOT_BYTES = 256 * 192 * 2, BANK_D_BYTES = 128 * 1024 };
static void (*capture_compose)(uint16_t *pixels, const uint16_t *solid);

void plat_set_capture_compose(void (*compose)(uint16_t *pixels, const uint16_t *solid))
{
    capture_compose = compose;
}

static void capture(uint32_t *copy, uint32_t source)
{
    vramSetBankD(VRAM_D_LCD);
    REG_DISPCAPCNT = DCAP_ENABLE | DCAP_MODE(DCAP_MODE_A) | DCAP_SRC_A(source) |
                     DCAP_SIZE(3) /* 256x192 */ | DCAP_BANK(3) /* bank D */;
    while (REG_DISPCAPCNT & DCAP_ENABLE)
        swiWaitForVBlank();
    const uint32_t *src = (const uint32_t *)VRAM_D;
    for (unsigned i = 0; i < SHOT_BYTES / 4; i++)
        copy[i] = src[i];
}

uint16_t *plat_new_shot(const char *label)
{
    unsigned n = dsi_report.n_shots;
    uint16_t *copy = n < MAX_SHOTS ? malloc(SHOT_BYTES) : NULL;
    if (copy) {
        dsi_report.shots[n].addr = (uint32_t)copy;
        snprintf(dsi_report.shots[n].label, sizeof dsi_report.shots[n].label, "%s", label);
    }
    return copy;
}

void plat_shot_done(void)
{
    DC_FlushRange((void *)dsi_report.shots[dsi_report.n_shots].addr, SHOT_BYTES);
    dsi_report.n_shots++;
    report_sync();
}

void plat_capture_screen(const char *label)
{
    uint32_t *copy = (uint32_t *)plat_new_shot(label);
    if (!copy)
        return;
    /* Bank D may hold a background (sky.c): keep it, and capture the 3D
     * layer alone for compose to put the backgrounds under. A capture says
     * only where that layer drew, not how see-through it is, so a second one
     * leaves out all that isn't solid. */
    uint32_t *saved_d = capture_compose ? malloc(BANK_D_BYTES) : NULL;
    uint32_t *solid = saved_d ? malloc(SHOT_BYTES) : NULL;
    if (solid) {
        memcpy(saved_d, (const void *)0x06020000, BANK_D_BYTES);
        capture(copy, DCAP_SRC_A_3DONLY);
        glAlphaFunc(30);
        glEnable(GL_ALPHA_TEST);
        swiWaitForVBlank();                 /* the 3D engine draws a frame ahead */
        swiWaitForVBlank();
        capture(solid, DCAP_SRC_A_3DONLY);
        glDisable(GL_ALPHA_TEST);
        memcpy((void *)VRAM_D, saved_d, BANK_D_BYTES);
        vramSetBankD(VRAM_D_MAIN_BG_0x06020000);
        capture_compose((uint16_t *)copy, (const uint16_t *)solid);
    } else {
        capture(copy, DCAP_SRC_A_COMPOSITED);
    }
    free(solid);
    free(saved_d);
    plat_shot_done();
}
