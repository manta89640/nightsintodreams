/*
 * Reference for the port's sound player: the game's own 68000 sound driver
 * (SDDRVS.TSK) running on an emulated 68000 and SCSP, set up and commanded the
 * way the game does it (asm/game/0600D3D0.s: snd_init_stage, snd_seq_start).
 *
 * The 68000 and SCSP cores are Mednafen's (GPL-2), which tools/build_snd_ref.sh
 * fetches and builds under build/; nothing of theirs is in this repository.
 *
 *   snd_ref SDDRVS.TSK xxxSND.BIN [options]
 *     --seq FILE:OFFSET   a sequence bank for the next free music slot (repeatable)
 *     --chain a,b,..      the playlist the game writes to sound RAM 0x7C0
 *     --seconds N         how long to run after the song starts
 *     --wav FILE          the SCSP's output, 44.1 kHz stereo
 *     --log FILE          the SCSP's state at the start, then every slot register
 *                         write ("w") and key on/off, timed in samples
 *     --ram FILE          sound RAM from 0xA000 as it is when the song starts: the
 *                         *SND file with the sequences in place
 *     --snap N            also log every slot's registers and envelope phase every N samples
 *     --cmd T:B0,B1,..    a host command, sent T samples after the song's start, as the
 *                         game sends them: B0 the command, B1.. its parameters (repeatable;
 *                         in time order). 1,ctl,bank,song: sequence start; 2,ctl: stop
 *     --solo N            only sequence channel N is heard
 *     --dry               nothing is sent to the DSP (no reverb)
 *     --effects-only      only what sequences other than the music's play is heard
 *     --cpu-speed N       the 68000 runs N times as fast as the Saturn's. The real
 *                         one takes about 24 samples to set a note up and can
 *                         spend more than a timer period in its sequencer
 *                         interrupt, which drags the tempo; a fast one shows
 *                         what the driver means to do.
 */
#include <mednafen/mednafen.h>
#include <mednafen/hw_cpu/m68k/m68k.h>

#include <string>
#include <vector>

class SS_SCSP;
static void SCSP_SoundIntChanged(SS_SCSP *, unsigned level);
static void SCSP_MainIntChanged(SS_SCSP *, bool) {}
#define SS_DBG(...) ((void)0)

/* the harness reads slot state (envelope phase, mix levels) straight from the core */
#define private public
#include "scsp.h"
#include "scsp.inc"
#undef private

static SS_SCSP SCSP;
static M68K CPU(true);
static int32 next_scsp_time;

static void SCSP_SoundIntChanged(SS_SCSP *, unsigned level)
{
    CPU.SetIPL(level);
}

/* ---- options and output ---------------------------------------------------- */

static FILE *evlog;
static int solo = -1;
static bool dry, effects_only;
static bool log_timers;        /* also log the driver's timer reloads */
static int snap;                /* samples between "snap" lines in the log, 0: none */
static int32 sample_cycles = 256;   /* 68000 cycles (at its 11.2896 MHz) per SCSP sample */
static bool started;            /* the song start command has been sent */
static int64_t now, t0;         /* samples since reset; sample of the song start */
static std::vector<int16_t> pcm;

/* Driver work RAM (SDDRVS.TSK): 64 bytes a slot from 0x8000. +1 channel,
 * +2 key, +3 velocity, +6 the sequence's block (0x200 each, from 0x7000),
 * +8 the tone bank layer. */
#define SLOT_WORK 0x8000u

static uint8_t ram8(uint32_t a)
{
    return ne16_rbo_be<uint8>(SCSP.RAM, a & 0x7FFFF);
}

static uint32_t ram32(uint32_t a)
{
    return (uint32_t)ram8(a) << 24 | ram8(a + 1) << 16 | ram8(a + 2) << 8 | ram8(a + 3);
}

static void poke(uint32_t a, uint8_t v)
{
    ne16_wbo_be<uint8>(SCSP.RAM, a & 0x7FFFF, v);
}

static int slot_channel(unsigned slot)
{
    return ram8(SLOT_WORK + slot * 64 + 1) & 15;
}

static int slot_sequence(unsigned slot)
{
    return ram8(SLOT_WORK + slot * 64 + 6) >> 1;
}

static uint8_t prev_phase[32];

/* A write to a slot register, as the whole register after it. KYONEX doesn't
 * stay in the register, so it is logged as written (bit 12 of register 0). */
static void log_slot_write(uint32 A, unsigned kyonex)
{
    unsigned slot = (A >> 5) & 31, r = (A >> 1) & 15;
    if (evlog && r < 12)
        fprintf(evlog, "%lld w %u %u %04x\n", (long long)(now - t0), slot, r, SCSP.SlotRegs[slot][r] | kyonex);
}

/* At the start of each sequencer interrupt: which sequence control numbers are
 * playing, and the song each has, from their blocks (96 bytes each from the
 * address at 0x450, + 0x2100): byte 0 bit 7 playing, +16 the song. */
static void log_sequences(void)
{
    uint32_t base = ram32(0x450) + 0x2100;
    fprintf(evlog, "%lld seqs", (long long)(now - t0));
    for (unsigned n = 0; n < 8; n++) {
        uint32_t b = base + n * 0x60;
        fprintf(evlog, " %x:%05x", ram8(b) >> 7, ram32(b + 16) & 0xFFFFF);
    }
    /* the slot queue (0x88C0, from tail 0x8822 and head 0x8820), free count 0x882A */
    unsigned tail = (ram8(0x8823) & 0x3E) / 2, freec = ram8(0x882B);
    fprintf(evlog, " q");
    for (unsigned i = 0; i < 32; i++)
        fprintf(evlog, "%s%u", i == 32 - freec ? "|" : ",", ((ram8(0x88C0 + ((tail + i) & 31) * 2) << 8 | ram8(0x88C1 + ((tail + i) & 31) * 2)) >> 6) & 31);
    fprintf(evlog, "\n");
}

static bool is_slot_reg(uint32 A)
{
    return (A & 0x1FFFFF) >= 0x100000 && (A & 0x1FFFFF) < 0x100400;
}

static void run_scsp(void)
{
    for (unsigned i = 0; i < 32; i++) {
        auto *s = &SCSP.Slots[i];
        if (dry)
            s->ToDSPLevel = 0;
        if ((solo >= 0 && slot_channel(i) != solo) || (effects_only && slot_sequence(i) == 0)) {
            s->DirectVolume[0] = s->DirectVolume[1] = 0;
            s->ToDSPLevel = 0;
        }
    }

    if (evlog && snap && now >= t0 && (now - t0) % snap == 0) {
        fprintf(evlog, "%lld snap", (long long)(now - t0));
        for (unsigned i = 0; i < 32; i++) {
            fprintf(evlog, " %u", SCSP.Slots[i].EnvPhase);
            for (unsigned r = 0; r < 12; r++)
                fprintf(evlog, ",%04x", SCSP.SlotRegs[i][r]);
        }
        fprintf(evlog, "\n");
    }

    int16_t out[2];
    SCSP.RunSample(out);
    next_scsp_time += sample_cycles;

    if (evlog) {
        for (unsigned i = 0; i < 32; i++) {
            auto *s = &SCSP.Slots[i];
            uint8_t ph = s->EnvPhase;
            bool on = ph != SS_SCSP::ENV_PHASE_RELEASE, was = prev_phase[i] != SS_SCSP::ENV_PHASE_RELEASE;
            /* a retrigger shows as a fresh attack from the start of the sample */
            if (on && !was) {
                uint32_t w = SLOT_WORK + i * 64;
                fprintf(evlog, "%lld on slot=%u seq=%d ch=%d key=%u vel=%u layer=%05x regs=", (long long)(now - t0), i,
                        slot_sequence(i), slot_channel(i), ram8(w + 2), ram8(w + 3), ram32(w + 8));
                for (unsigned r = 0; r < 12; r++)
                    fprintf(evlog, "%04x%s", SCSP.SlotRegs[i][r], r < 11 ? "," : "\n");
            } else if (!on && was) {
                fprintf(evlog, "%lld off slot=%u env=%u\n", (long long)(now - t0), i, (unsigned)s->EnvLevel);
            }
            prev_phase[i] = ph;
        }
    }
    if (started) {
        pcm.push_back(out[0]);
        pcm.push_back(out[1]);
    }
    now++;
}

/* ---- 68000 bus (after Mednafen's ss/sound.cpp) ------------------------------ */

static void bus_fault(const char *what, uint32 A)
{
    fprintf(stderr, "snd_ref: 68000 %s at 0x%06x (pc 0x%06x)\n", what, A, CPU.PC);
    exit(1);
}

template<typename T> static T bus_read(uint32 A)
{
    if (A & (0xE00000 | (sizeof(T) - 1)))
        bus_fault("bad read", A);
    T ret;
    CPU.timestamp += 4;
    if (CPU.timestamp >= next_scsp_time)
        run_scsp();
    SCSP.RW<T, false>(A & 0x1FFFFF, ret);
    CPU.timestamp += 2;
    return ret;
}

static uint16 bus_read_instr(uint32 A)
{
    if (A & 0xE00001)
        bus_fault("bad fetch", A);
    uint16 ret;
    CPU.timestamp += 4;
    SCSP.RW<uint16, false>(A & 0x1FFFFF, ret);
    CPU.timestamp += 2;
    return ret;
}

template<typename T> static void bus_write(uint32 A, T V)
{
    if (A & (0xE00000 | (sizeof(T) - 1)))
        bus_fault("bad write", A);
    CPU.timestamp += 2;
    if (CPU.timestamp >= next_scsp_time)
        run_scsp();
    CPU.timestamp += 2;
    SCSP.RW<T, true>(A & 0x1FFFFF, V);
    CPU.timestamp += 2;
    if (is_slot_reg(A))
        log_slot_write(A, ((A >> 1) & 15) == 0 && (sizeof(T) == 2 ? V & 0x1000 : !(A & 1) && (V & 0x10)) ? 0x1000 : 0);
    if (evlog && (A & 0x1FFFFF) == 0x10041A)
        log_sequences();
    if (evlog && (A & 0x1FFFFF) >= 0x100400 && (A & 0x1FFFFF) < 0x100430 && (log_timers || ((A & 0xFFC) != 0x418 && (A & 0xFFE) != 0x422)))
        fprintf(evlog, "%lld common a=%03x v=%0*x\n", (long long)(now - t0), A & 0xFFF, (int)sizeof(T) * 2, (unsigned)V);
    if (evlog && sizeof(T) == 2 && (A & 0x1FFFFF) >= 0x100700 && (A & 0x1FFFFF) < 0x100780)     /* a DSP coefficient */
        fprintf(evlog, "%lld coef %u %04x\n", (long long)(now - t0), (A & 0x7F) >> 1, (unsigned)V);
}

static void bus_rmw(uint32 A, uint8 (*cb)(M68K *, uint8))
{
    if (A & 0xE00000)
        bus_fault("bad rmw", A);
    uint8 tmp;
    CPU.timestamp += 4;
    if (CPU.timestamp >= next_scsp_time)
        run_scsp();
    SCSP.RW<uint8, false>(A & 0x1FFFFF, tmp);
    tmp = cb(&CPU, tmp);
    CPU.timestamp += 6;
    SCSP.RW<uint8, true>(A & 0x1FFFFF, tmp);
    CPU.timestamp += 2;
    if (is_slot_reg(A))
        log_slot_write(A, ((A >> 1) & 15) == 0 && !(A & 1) && (tmp & 0x10) ? 0x1000 : 0);
}

static unsigned bus_int_ack(uint8)
{
    CPU.timestamp += 10;
    return M68K::BUS_INT_ACK_AUTO;
}

static void bus_reset(bool) {}

static void dbg(const char *, ...) noexcept {}

static void run_samples(int64_t n)
{
    int64_t end = now + n;
    while (now < end) {
        CPU.Run(next_scsp_time);
        if (CPU.timestamp >= next_scsp_time)
            run_scsp();
        next_scsp_time -= CPU.timestamp;
        CPU.timestamp = 0;
    }
}

/* ---- the game's side ------------------------------------------------------- */

static std::vector<uint8_t> read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "snd_ref: can't read %s\n", path);
        exit(2);
    }
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        d.insert(d.end(), buf, buf + n);
    fclose(f);
    return d;
}

/* A host command: 16-byte blocks at 0x700, the command in byte 0 and its
 * parameters from byte 2; the driver clears the command when it has run it.
 * The game clears the first four bytes of a block and writes those it sends. */
static void send(const std::vector<int> &bytes)
{
    static unsigned next;
    for (int tries = 0; ram8(0x700 + next * 16) != 0; tries++) {
        run_samples(1);
        if (tries > 441000) {
            fprintf(stderr, "snd_ref: the driver isn't taking commands\n");
            exit(1);
        }
    }
    uint32_t a = 0x700 + next * 16;
    for (unsigned i = 1; i < 4; i++)
        poke(a + i, 0);
    for (unsigned i = 1; i < bytes.size(); i++)
        poke(a + 1 + i, (uint8_t)bytes[i]);
    poke(a, (uint8_t)bytes[0]);
    next = (next + 1) & 7;
}

static void command(std::initializer_list<int> bytes)
{
    send(std::vector<int>(bytes));
    run_samples(735);               /* the game sends them a frame apart at best */
}

static void write_wav(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "snd_ref: can't write %s\n", path);
        exit(2);
    }
    uint32_t bytes = (uint32_t)(pcm.size() * 2), rate = 44100;
    uint8_t h[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0,
                      0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 16, 0, 'd', 'a', 't', 'a' };
    uint32_t v;
    v = bytes + 36; memcpy(h + 4, &v, 4);
    memcpy(h + 24, &rate, 4);
    v = rate * 4; memcpy(h + 28, &v, 4);
    memcpy(h + 40, &bytes, 4);
    fwrite(h, 1, 44, f);
    fwrite(pcm.data(), 2, pcm.size(), f);
    fclose(f);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: snd_ref SDDRVS.TSK xxxSND.BIN [--seq FILE:OFFSET]... [--chain a,b,..] "
                        "[--seconds N] [--wav FILE] [--log FILE] [--ram FILE] [--snap N] [--solo CH] [--dry] [--cpu-speed N]\n");
        return 2;
    }
    std::vector<std::pair<std::string, uint32_t>> seqs;
    std::vector<int> chain;
    std::vector<std::pair<int64_t, std::vector<int>>> cmds;
    double seconds = 60;
    const char *wav = NULL, *log_path = NULL, *ram_path = NULL;
    for (int i = 3; i < argc; i++) {
        std::string a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : "";
        if (a == "--seq") {
            std::string s = v;
            size_t c = s.rfind(':');
            seqs.push_back({ s.substr(0, c), (uint32_t)strtoul(s.c_str() + c + 1, NULL, 0) });
            i++;
        } else if (a == "--chain") {
            for (const char *p = v; *p;) {
                char *e;
                chain.push_back((int)strtol(p, &e, 0));
                p = *e ? e + 1 : e;
            }
            i++;
        } else if (a == "--seconds") {
            seconds = atof(v), i++;
        } else if (a == "--wav") {
            wav = v, i++;
        } else if (a == "--log") {
            log_path = v, i++;
        } else if (a == "--solo") {
            solo = atoi(v), i++;
        } else if (a == "--dry") {
            dry = true;
        } else if (a == "--effects-only") {
            effects_only = true;
        } else if (a == "--ram") {
            ram_path = v, i++;
        } else if (a == "--snap") {
            snap = atoi(v), i++;
        } else if (a == "--cpu-speed") {
            sample_cycles = 256 * atoi(v), i++;
        } else if (a == "--cmd") {
            std::vector<int> bytes;
            char *e;
            int64_t at = strtoll(v, &e, 0);
            for (const char *p = *e ? e + 1 : e; *p;) {
                bytes.push_back((int)strtol(p, &e, 0));
                p = *e ? e + 1 : e;
            }
            cmds.push_back({ at, bytes });
            i++;
        } else if (a == "--timers") {
            log_timers = true;
        } else {
            fprintf(stderr, "snd_ref: unknown option %s\n", argv[i]);
            return 2;
        }
    }

    CPU.BusRead8 = bus_read<uint8>;
    CPU.BusRead16 = bus_read<uint16>;
    CPU.BusWrite8 = bus_write<uint8>;
    CPU.BusWrite16 = bus_write<uint16>;
    CPU.BusReadInstr = bus_read_instr;
    CPU.BusRMW = bus_rmw;
    CPU.BusIntAck = bus_int_ack;
    CPU.BusRESET = bus_reset;
    CPU.DBG_Warning = dbg;
    CPU.DBG_Verbose = dbg;
    SCSP.Reset(true);

    /* snd_init_stage: the driver at 0, the stage's sound file at 0xA000, then the
     * music's sequence banks into the area map's sequence slots of bank 0
     * (snd_upload_area_map_tones), every map entry marked as loaded. */
    std::vector<uint8_t> tsk = read_file(argv[1]), snd = read_file(argv[2]);
    for (size_t i = 0; i < tsk.size(); i++)
        poke((uint32_t)i, tsk[i]);
    for (size_t i = 0; i < snd.size() && 0xA000 + i < 0x80000; i++)
        poke((uint32_t)(0xA000 + i), snd[i]);
    unsigned slot = 0;
    for (uint32_t e = 0xA000; e < 0xA100 && ram8(e) != 0xFF; e += 8) {
        if (ram8(e) != 0x10 || slot >= seqs.size())
            continue;
        uint32_t addr = ram32(e) & 0x7FFFF, size = ram32(e + 4) & 0x7FFFF;
        std::vector<uint8_t> f = read_file(seqs[slot].first.c_str());
        for (uint32_t i = 0; i < size && seqs[slot].second + i < f.size(); i++)
            poke(addr + i, f[seqs[slot].second + i]);
        slot++;
    }
    for (uint32_t e = 0xA000; e < 0xA100; e += 8)
        poke(e + 4, ram8(e + 4) | 0x80);

    CPU.Reset(true);
    if (log_path && !(evlog = fopen(log_path, "w"))) {
        fprintf(stderr, "snd_ref: can't write %s\n", log_path);
        return 2;
    }
    t0 = INT64_MAX / 2;             /* nothing is logged with a sensible time before the start */
    FILE *keep = evlog;
    evlog = NULL;
    run_samples(4410);

    command({ 0x10, 1, 1, 1, 1, 1 });       /* sound initial */
    command({ 0x80, 0xC0, 0xC0 });          /* CD-DA level */
    command({ 0x81, 31, 15 });              /* CD-DA pan */
    command({ 0x08, 0 });                   /* map change: area map 0 */
    command({ 0x83, 0 });                   /* effect change: DSP program 0 */
    command({ 0x87, 0, 0 });                /* mixer change: tone bank 0, mixer 0 */
    run_samples(22050);                     /* the driver takes a while to bring the effect in */

    /* The music is sequence control number 0, which this driver plays as a
     * playlist of the bank 0 sequences, read from 0x7C0 (func_06032608 etc.). */
    for (size_t i = 0; i < chain.size(); i++)
        poke((uint32_t)(0x7C0 + i), (uint8_t)chain[i]);
    if (ram_path) {
        FILE *f = fopen(ram_path, "wb");
        if (!f) {
            fprintf(stderr, "snd_ref: can't write %s\n", ram_path);
            return 2;
        }
        for (uint32_t a = 0xA000; a < 0x80000; a++)
            fputc(ram8(a), f);
        fclose(f);
    }
    evlog = keep;
    t0 = now;
    started = true;
    if (evlog)
        fprintf(evlog, "0 state sc=%u lfsr=%u mdec=%u\n", (unsigned)(SCSP.GlobalCounter >> 5), (unsigned)SCSP.LFSR,
                (unsigned)SCSP.DSP.MDEC_CT);
    for (unsigned i = 0; i < 32; i++) {
        auto *sl = &SCSP.Slots[i];
        prev_phase[i] = sl->EnvPhase;
        if (!evlog)
            continue;
        fprintf(evlog, "0 slot %u lfo=%u,%u eg=%u,%u regs=", i, sl->LFOCounter, sl->LFOTimeCounter, sl->EnvPhase,
                (unsigned)sl->EnvLevel);
        for (unsigned r = 0; r < 12; r++)
            fprintf(evlog, "%04x%s", SCSP.SlotRegs[i][r], r < 11 ? "," : "\n");
    }
    command({ 0x01, 0, 0, 0, 0 });          /* sequence start */
    for (auto &c : cmds) {
        if (c.first > now - t0)
            run_samples(c.first - (now - t0));
        if (evlog)
            fprintf(evlog, "%lld cmd %d %d\n", (long long)(now - t0), c.second[0], c.second.size() > 1 ? c.second[1] : 0);
        send(c.second);
    }
    run_samples((int64_t)(seconds * 44100) - (now - t0));

    if (wav)
        write_wav(wav);
    if (evlog)
        fclose(evlog);
    return 0;
}
