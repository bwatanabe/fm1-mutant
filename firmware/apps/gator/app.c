/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 npi3pak */
#define MUTANT_V09_APP 1
#include "macro.h"
#define MUTANT_LOFI_MODEL MACRO_ENGINES
#define MUTANT_VOICE_MODEL (MACRO_ENGINES + 1)
#define MUTANT_HYBRID_MODEL (MACRO_ENGINES + 2)
#define MUTANT_ANIMAL_MODEL (MACRO_ENGINES + 3)
#define MUTANT_ANIMAL_VOX_MODEL (MACRO_ENGINES + 4)
#define MUTANT_ENGINES (MACRO_ENGINES + 5)
#include "lofi_host.c"
#include "voice_host.c"
#include "hybrid_host.c"
#include "animal_host.c"
#include "animal_vox_host.c"

#define PRESETS 32u
#define LEGACY_PRESETS 16u
#define PATCH_NAME 12u
#define BANK_MAGIC 0x4D43524Fu
#define BANK_VERSION 2u
#define KEY_VELOCITY 100u
#define SCOPE_N 240u
#define ROW_H 28u
#define DRAWS_PER_FRAME 2u
#define CPU_GUARD_Q8 218u

enum { PAGE_MAIN, PAGE_ATTN, PAGE_LPG, PAGE_ENV, PAGE_LFO, PAGE_MATRIX, PAGE_GLOBAL, PAGE_SAVE, PAGE_MUTANT, PAGE_DEVICE, PAGE_NAME, PAGE_CLOCK, PAGES };
enum { FMT_100, FMT_BIP, FMT_INT, FMT_SEMI, FMT_ENUM, FMT_ONOFF, FMT_CHANNEL, FMT_TIME };
enum { D_HEADER = 0, D_ROW0 = 1, D_ENC = 12, D_SCOPE = 13, D_STATUS = 14, D_ALL = 0x7FFFu };

typedef struct {
    const char *label;
    int16_t *value;
    int16_t lo, hi, step;
    uint8_t fmt;
    const char *const *names;
} param_t;

typedef struct {
    const char *title;
    param_t knob[4];
    param_t enc[2];
} page_t;

typedef struct {
    uint32_t magic;
    uint16_t version, current;
    macro_global_t global;
    macro_patch_t preset[PRESETS];  /* first 16 offsets match v1 exactly */
    char names[PRESETS][PATCH_NAME];
    uint32_t used;               /* 1 = named sound, 0 = free slot */
} bank_t;
_Static_assert(sizeof(bank_t) <= FW_STORE_MAX,
               "v0.10 library would exceed atomic flash payload capacity");

static const char *const MODEL_NAME[MUTANT_ENGINES] = {
    "VA VCF", "PHASE DIST", "6-OP FM I", "6-OP FM II", "6-OP FM III", "WAVE TERRAIN", "STRING MACH", "CHIPTUNE",
    "VIRTUAL ANLG", "WAVESHAPER", "2-OP FM", "FORMANT", "HARMONIC", "WAVETABLE", "CHORDS", "SPEECH",
    "SWARM", "NOISE", "PARTICLE", "STRING", "MODAL", "BASS DRUM", "SNARE", "HI-HAT", "LOFI CHIP", "JIANT VOICE", "CHIP VOX", "ANIMAL", "ANIMAL VOX"
};

static const char *const MODEL_PARAM[MUTANT_ENGINES][3] = {
    {"RESONANCE", "CUTOFF", "WAVE+SUB"}, {"RATIO", "AMOUNT", "ASYMMETRY"},
    {"PATCH", "BRIGHTNESS", "ENVELOPE"}, {"PATCH", "BRIGHTNESS", "ENVELOPE"}, {"PATCH", "BRIGHTNESS", "ENVELOPE"},
    {"TERRAIN", "RADIUS", "OFFSET"}, {"CHORD", "FILTER/CHO", "REGISTER"}, {"CHORD", "ARP/INV", "PULSE"},
    {"DETUNE", "SQUARE", "SAW"}, {"WAVEFORM", "FOLD", "ASYMMETRY"}, {"RATIO", "INDEX", "FEEDBACK"},
    {"RATIO", "FORMANT", "WIDTH"}, {"BUMPS", "CENTER", "SHAPE"}, {"BANK", "ROW", "COLUMN"},
    {"CHORD", "INVERSION", "WAVEFORM"}, {"SYNTH/WORD", "SPECIES", "SEGMENT"},
    {"PITCH RND", "DENSITY", "GRAIN"}, {"FILTER", "CLOCK", "RESONANCE"}, {"FREQ RND", "DENSITY", "FILTER"},
    {"MATERIAL", "BRIGHTNESS", "DECAY"}, {"MATERIAL", "BRIGHTNESS", "DECAY"}, {"PUNCH", "TONE", "DECAY"},
    {"NOISE", "TONE", "DECAY"}, {"NOISE", "TONE", "DECAY"}, {"CHIP", "WAVE", "DUTY"}, {"VOWEL", "VOWL2", "TALK"}, {"CHIP", "WAVE", "VOWEL"}, {"MODE", "PRESS", "CHAOS"}, {"MODE", "CALL", "VOWEL"}
};

static const char *const SRC_NAME[SRC_COUNT] = {"OFF", "LFO1", "LFO2", "ENV", "VEL", "NOTE", "MODW", "AFT", "RAND", "GATE"};
static const char *const DST_NAME[DST_COUNT] = {"OFF", "PITCH", "HARM", "TIMBRE", "MORPH", "MODEL", "LEVEL", "LFO1 RT", "LFO2 RT"};
static const char *const LFO_NAME[LFO_SHAPES] = {"SINE", "TRI", "SAW", "SQUARE", "S&H", "SMOOTH"};
static const char *const NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *const BANK_LETTER[4] = {"A", "B", "C", "D"};
static const uint16_t KNOB_COLOR[4] = {RGB(40, 124, 255), RGB(30, 204, 112), RGB(255, 255, 255), RGB(255, 98, 26)};
static const uint16_t BANK_COLOR[4] = {RGB(255, 170, 30), RGB(60, 210, 90), RGB(240, 60, 60), RGB(162, 124, 255)};
static const char *const MODE_NAME[MODES] = {"TRIG", "DRONE", "GATE"};
static const uint16_t MODE_COLOR[MODES] = {C_HI, RGB(255, 170, 30), RGB(60, 210, 90)};
static const int16_t MODE_NEXT[MODES] = {MODE_GATE, MODE_TRIG, MODE_DRONE};

static macro_patch_t patch;
static macro_global_t global;
static macro_monitor_t mon;
static bank_t bank;
/* Slot 0 is the unchanged legacy sixteen-preset bank. The previously
 * unused second A/B storage object holds small device-only settings,
 * tagged with a version and magic to reject unrelated old content.
 * Only an explicit SAVE while on GLOBAL writes this new object. */
#define MUT_DEVICE_MAGIC 0x3144564Du /* MVD1 */
typedef struct {
    uint32_t magic;
    uint16_t version;
    int16_t midi_channel;    /* OMNI=0; otherwise 1..16 */
    int16_t button_glow;     /* 0 off, 1 dim, 2 med, 3 brighter */
    uint16_t reserved;
} mutant_device_config_t;
static int16_t button_glow = 2;
static uint8_t device_settings_dirty;
static uint32_t page = PAGE_MAIN, route_sel, save_slot, dirty = D_ALL, frame_count;
static char name_draft[PATCH_NAME];
static uint8_t name_cursor, name_staged, delete_armed;
static uint32_t delete_armed_at;
static int32_t octave;
static uint32_t hold, key_held;
static int32_t knob_fast[FW_KNOB_COUNT];
static uint32_t knob_ms[FW_KNOB_COUNT];
static uint8_t key_note[FW_KEYS];
static uint8_t mod_wheel, aftertouch;
static int16_t bend;
static int16_t scope[SCOPE_N];
static volatile uint32_t scope_ready;
static int16_t shown_mod[8];
static volatile uint32_t overloads;
static int shown_edited;
static uint32_t overloads_seen;
static const char *flash_msg;
static uint32_t flash_msg_until;
static int16_t last_plaits_engine = 0;
static macro_patch_t plaits_cached, lofi_cached, voice_cached, hybrid_cached, animal_cached, animal_vox_cached;
static uint8_t have_plaits_cache, have_lofi_cache, have_voice_cache, have_hybrid_cache, have_animal_cache,
               have_animal_vox_cache;

/* Mutant behavior needs the same app patch and UI state; include before
 * PAGE_DEF so its four control parameters can be bound to native knobs. */
static void message(const char *s, uint32_t now);
#include "mutant_behavior.c"
static uint32_t glo_press_ms, rec_press_ms;
static uint8_t glo_long, rec_long;
/* Rising-edge triggers avoid repeat RANDOM / CAPTURE commands when the
 * OP-XY re-sends a held CC value during playback. */
static uint8_t midi_trigger_high[5];


/* New engine imports should preserve the old preset format.
 * On FIRST switching from Plaits to LOFI, load Felucca's own clean
 * PULSE LD starting point, instead of interpreting arbitrary Plaits
 * parameters as bitcrush/sweep controls. A saved LOFI preset is NOT reset. */
static void lofi_clean_start(macro_patch_t *p)
{
    const preset_t *src = &LOFI_PRESETS[0]; /* PULSE LD, existing upstream preset */
    p->harmonics = (int16_t)((int32_t)src->e[0] * 1000 / 4);
    p->timbre = (int16_t)((int32_t)src->e[1] * 1000 / 4);
    p->morph = (int16_t)((int32_t)src->e[2] * 1000 / 127);
    p->fm_amt = (int16_t)((int32_t)src->e[3] * 200 / 127 - 100);
    p->timbre_amt = (int16_t)((int32_t)src->e[4] * 200 / 127 - 100);
    p->morph_amt = (int16_t)((int32_t)src->e[5] * 200 / 127 - 100);
    p->decay = (int16_t)((int32_t)src->e[6] * 1000 / 3);
    p->colour = (int16_t)((int32_t)src->e[7] * 1000 / 127);
}

/* From JIANT's existing VOX LEAD preset: [32,0,0,2,90,8,72,0].
 * Values are scaled into GATOR's unchanged persistent patch structure. */
static void voice_clean_start(macro_patch_t *p)
{
    p->harmonics = (int16_t)(32 * 1000 / 127);
    p->timbre = 0; p->morph = 0;
    p->fm_amt = (int16_t)(2 * 100 / 12);
    p->timbre_amt = (int16_t)(90 * 200 / 127 - 100);
    p->morph_amt = (int16_t)(8 * 200 / 127 - 100);
    p->decay = (int16_t)(72 * 1000 / 127);
    p->colour = 0;
}

/* Clean hybrid: pulse oscillator into an A vowel, nearly fully wet.
 * Values are cached independently from LOFI and VOICE patches. */
static void hybrid_clean_start(macro_patch_t *p)
{
    p->harmonics = 0;          /* CHIP: pulse-family */
    p->timbre = 0;             /* WAVE: pulse */
    p->morph = 0;              /* JIANT vowel A */
    p->fm_amt = 0;             /* SHIFT: zero semitones */
    p->timbre_amt = 0;         /* formant Q: midpoint */
    p->morph_amt = -100;       /* LOFI CRSH: off */
    p->decay = 900;           /* 90% filtered / wet */
    p->colour = 1000;         /* LOFI tone full open */
    p->blend = 100;           /* destination vowel U */
    p->spread = 0;            /* static vowel until motion is requested */
}

/* Source preset: JIANT ANIMAL "CMOS BIRD":
 * {MODE=0,TOUCH=90,COUPLE=0,CAP=37,HYST=16,RATE=74,GROUP=0,FM=20}. */
static void animal_clean_start(macro_patch_t *p)
{
    p->harmonics = 0;
    p->timbre = (int16_t)(90 * 1000 / 127);
    p->morph = 0;
    p->fm_amt = (int16_t)(37 * 200 / 127 - 100);
    p->timbre_amt = 25;
    p->morph_amt = (int16_t)(74 * 200 / 127 - 100);
    p->decay = 0;
    p->colour = 500;
}

/* First ANIMAL VOX patch: original JIANT CMOS bird as the source, but
 * filtered through the A vowel at 85% wet.
 * FX also retains independent RATE, GROUP and TEMP settings. */
static void animal_vox_clean_start(macro_patch_t *p)
{
    p->harmonics = 0;          /* CMOS bird */
    p->timbre = (int16_t)(90 * 1000 / 127); /* TOUCH / CALL */
    p->morph = 0;              /* A vowel */
    p->fm_amt = 0;             /* no formant shift */
    p->timbre_amt = 0;         /* mid formant Q */
    p->morph_amt = -100;       /* source COUPLE / CHAOS off */
    p->decay = 850;            /* WET 85% */
    p->colour = (int16_t)(74 * 1000 / 127); /* original CMOS BIRD RATE */
    p->blend = 0;             /* GROUP hold */
    p->spread = 55;           /* TEMP / FM approx 22/40 */
}

/* Switch engines from keyboard/encoder/MIDI with one consistent path. */
static void switch_engine(int16_t next)
{
    const int16_t prior = patch.engine;
    if (next < 0 || next >= MUTANT_ENGINES || next == prior)
        return;
    /* Keep MUTANT RUN alive across model changes, but reset the sound-space
     * anchor to the new engine once it has been selected. */
    macro_all_notes_off();
    lo_all_off();
    vo_all_off();
    hy_all_off();
    an_all_off();
    av_all_off();
    fm1_irq_off();
    if (prior == MUTANT_LOFI_MODEL) {
        lofi_cached = patch; have_lofi_cache = 1;
    } else if (prior == MUTANT_VOICE_MODEL) {
        voice_cached = patch; have_voice_cache = 1;
    } else if (prior == MUTANT_HYBRID_MODEL) {
        hybrid_cached = patch; have_hybrid_cache = 1;
    } else if (prior == MUTANT_ANIMAL_MODEL) {
        animal_cached = patch; have_animal_cache = 1;
    } else if (prior == MUTANT_ANIMAL_VOX_MODEL) {
        animal_vox_cached = patch; have_animal_vox_cache = 1;
    } else {
        plaits_cached = patch; have_plaits_cache = 1;
        last_plaits_engine = prior;
    }
    if (next == MUTANT_LOFI_MODEL) {
        if (have_lofi_cache) patch = lofi_cached;
        else lofi_clean_start(&patch);
    } else if (next == MUTANT_VOICE_MODEL) {
        if (have_voice_cache) patch = voice_cached;
        else voice_clean_start(&patch);
    } else if (next == MUTANT_HYBRID_MODEL) {
        if (have_hybrid_cache) patch = hybrid_cached;
        else hybrid_clean_start(&patch);
    } else if (next == MUTANT_ANIMAL_MODEL) {
        if (have_animal_cache) patch = animal_cached;
        else animal_clean_start(&patch);
    } else if (next == MUTANT_ANIMAL_VOX_MODEL) {
        if (have_animal_vox_cache) patch = animal_vox_cached;
        else animal_vox_clean_start(&patch);
    } else if (have_plaits_cache) {
        patch = plaits_cached;
    }
    patch.engine = next;
    fm1_irq_on();
    mut_reanchor(fm1_ms);
    dirty = D_ALL;
}

static const page_t PAGE_DEF[PAGES] = {
    [PAGE_ATTN] = {"ATTENUVERTERS", {
        {"FM", &patch.fm_amt, -100, 100, 2, FMT_BIP, 0},
        {"TIMBRE", &patch.timbre_amt, -100, 100, 2, FMT_BIP, 0},
        {"MORPH", &patch.morph_amt, -100, 100, 2, FMT_BIP, 0},
        {0, 0, 0, 0, 0, 0, 0}}, {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}}},
    [PAGE_LPG] = {"LPG / OUT", {
        {"DECAY", &patch.decay, 0, 1000, 10, FMT_100, 0},
        {"COLOUR", &patch.colour, 0, 1000, 10, FMT_100, 0},
        {"OUT>AUX", &patch.blend, 0, 100, 2, FMT_INT, 0},
        {"STEREO", &patch.spread, 0, 100, 2, FMT_INT, 0}}, {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}}},
    [PAGE_ENV] = {"MOD ENV", {
        {"ATTACK", &patch.env_a, 0, 1000, 10, FMT_TIME, 0},
        {"DECAY", &patch.env_d, 0, 1000, 10, FMT_TIME, 0},
        {"SUSTAIN", &patch.env_s, 0, 1000, 10, FMT_100, 0},
        {"RELEASE", &patch.env_r, 0, 1000, 10, FMT_TIME, 0}}, {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}}},
    [PAGE_LFO] = {"LFO", {
        {"LFO1 RATE", &patch.lfo_rate[0], 0, 1000, 10, FMT_100, 0},
        {"LFO1 WAVE", &patch.lfo_shape[0], 0, LFO_SHAPES - 1, 1, FMT_ENUM, LFO_NAME},
        {"LFO2 RATE", &patch.lfo_rate[1], 0, 1000, 10, FMT_100, 0},
        {"LFO2 WAVE", &patch.lfo_shape[1], 0, LFO_SHAPES - 1, 1, FMT_ENUM, LFO_NAME}}, {
        {"SYNC1", &patch.lfo_sync[0], 0, 1, 1, FMT_ONOFF, 0},
        {"SYNC2", &patch.lfo_sync[1], 0, 1, 1, FMT_ONOFF, 0}}},
    [PAGE_CLOCK] = {"CLOCK", {
        {"SOURCE", &mut_clock_mode, 0, MUT_CLK_COUNT-1, 1, FMT_ENUM, MUT_CLK_NAME},
        {"BPM", &mut_bpm, 40, 240, 1, FMT_INT, 0},
        {"DIVISION", &mut_div, 0, 4, 1, FMT_ENUM, MUT_DIV_NAME},
        {0,0,0,0,0,0,0}},
        {{0,0,0,0,0,0,0},{0,0,0,0,0,0,0}}},
    [PAGE_MUTANT] = {"MUTATION", {
        {"DEPTH", &mut_depth, 0, 100, 2, FMT_INT, 0},
        {"SPEED", &mut_speed, 0, 100, 2, FMT_INT, 0},
        {"INSTAB", &mut_instability, 0, 100, 2, FMT_INT, 0},
        {"STYLE", &mut_style, 0, MUT_STYLES - 1, 1, FMT_ENUM, MUT_STYLE_NAME}},
        {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}}},
    [PAGE_DEVICE] = {"DEVICE", {
        {"BUTTON LIGHT", &button_glow, 0, 3, 1, FMT_INT, 0},
        {"MIDI CH", &global.channel, 0, 16, 1, FMT_CHANNEL, 0},
        {0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}},
        {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}}},
    [PAGE_GLOBAL] = {"GLOBAL", {
        {"GLIDE", &patch.glide, 0, 1000, 10, FMT_100, 0},
        {"BEND RANGE", &global.bend_range, 0, 12, 1, FMT_SEMI, 0},
        {"FINE TUNE", &global.fine, -100, 100, 1, FMT_BIP, 0},
        {"MIDI CH", &global.channel, 0, 16, 1, FMT_CHANNEL, 0}}, {
        {"LEGATO", &global.legato, 0, 1, 1, FMT_ONOFF, 0},
        {"KEY MODE", &patch.mode, 0, MODES - 1, 1, FMT_ENUM, MODE_NAME}}},
};

static int16_t *knob_field(uint32_t i)
{
    if (i == 1u)
        return &patch.timbre;
    if (i == 2u)
        return &patch.morph;
    return &patch.harmonics;
}

static int32_t clampi(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static void patch_init(macro_patch_t *p, int32_t engine)
{
    memset(p, 0, sizeof *p);
    p->engine = (int16_t)engine;
    p->mode = MODE_GATE;
    p->harmonics = 500;
    p->timbre = 500;
    p->morph = 500;
    p->decay = 500;
    p->colour = 500;
    p->lfo_rate[0] = 500;
    p->lfo_rate[1] = 350;
    p->lfo_shape[1] = LFO_TRI;
    p->env_d = 500;
    p->env_s = 700;
    p->env_r = 550;
}

static void route_set(macro_patch_t *p, uint32_t i, int32_t src, int32_t dst, int32_t amount)
{
    p->route[i].src = (int8_t)src;
    p->route[i].dst = (int8_t)dst;
    p->route[i].amount = (int16_t)amount;
}

static void library_name_default(uint32_t i)
{
    char n[12];
    bank.names[i][0] = 0;
    str_cpy(bank.names[i], "PATCH ", PATCH_NAME);
    fmt_int(n, (int32_t)i + 1);
    str_cpy(bank.names[i] + str_len(bank.names[i]), n,
            PATCH_NAME - str_len(bank.names[i]));
}

/* v1 bank is a strict prefix of the v2 patch array; no destructive
 * reinitialization is necessary. The exact old byte length is checked. */
static void factory_bank(void)
{
    static const int16_t E[PRESETS][4] = {
        {8, 250, 500, 500}, {0, 600, 300, 250}, {10, 300, 400, 500}, {2, 0, 500, 500},
        {11, 450, 400, 500}, {13, 300, 500, 400}, {14, 300, 400, 300}, {15, 600, 500, 300},
        {6, 300, 500, 400}, {5, 400, 500, 500}, {7, 300, 300, 400}, {19, 300, 500, 600},
        {20, 500, 400, 700}, {21, 400, 500, 500}, {22, 500, 500, 400}, {23, 500, 500, 300}
    };
    uint32_t i;
    memset(&bank, 0, sizeof bank);
    bank.magic = BANK_MAGIC;
    bank.version = BANK_VERSION;
    bank.global.bend_range = 2;
    bank.global.volume = 256;
    for (i = 0; i < PRESETS; i++) {
        macro_patch_t *p = &bank.preset[i];
        patch_init(p, i < LEGACY_PRESETS ? E[i][0] : 0);
        if (i < LEGACY_PRESETS) {
            p->harmonics = E[i][1];
            p->timbre = E[i][2];
            p->morph = E[i][3];
        }
        library_name_default(i);
    }
    bank.used = 0x0000FFFFu; /* factory sounds occupy first 16 */
    route_set(&bank.preset[0], 0, SRC_LFO1, DST_PITCH, 2);
    bank.preset[0].lfo_rate[0] = 620;
    route_set(&bank.preset[1], 0, SRC_ENV, DST_TIMBRE, 45);
    bank.preset[1].env_s = 200;
    bank.preset[1].env_d = 520;
    bank.preset[2].timbre_amt = 40;
    route_set(&bank.preset[4], 0, SRC_LFO1, DST_TIMBRE, 30);
    bank.preset[4].lfo_rate[0] = 300;
    route_set(&bank.preset[5], 0, SRC_LFO2, DST_MORPH, 40);
    route_set(&bank.preset[5], 1, SRC_LFO1, DST_TIMBRE, 25);
    route_set(&bank.preset[7], 0, SRC_RAND, DST_MORPH, 50);
    route_set(&bank.preset[8], 0, SRC_ENV, DST_LEVEL, 100);
    bank.preset[8].env_a = 620;
    bank.preset[8].env_s = 800;
    bank.preset[8].env_r = 780;
    bank.preset[8].spread = 60;
    route_set(&bank.preset[9], 0, SRC_LFO1, DST_TIMBRE, 30);
    route_set(&bank.preset[9], 1, SRC_LFO2, DST_MORPH, 30);
    bank.preset[9].mode = MODE_DRONE;
    bank.preset[2].mode = MODE_TRIG;
    for (i = 11; i < PRESETS; i++)
        bank.preset[i].mode = MODE_TRIG;
    bank.preset[13].transpose = -12;
}

static void clamp16(int16_t *v, int32_t lo, int32_t hi) { *v = (int16_t)clampi(*v, lo, hi); }

static void patch_sanitize(macro_patch_t *p)
{
    uint32_t i;
    clamp16(&p->engine, 0, MUTANT_ENGINES - 1);
    clamp16(&p->harmonics, 0, 1000);
    clamp16(&p->timbre, 0, 1000);
    clamp16(&p->morph, 0, 1000);
    clamp16(&p->transpose, -24, 24);
    clamp16(&p->fm_amt, -100, 100);
    clamp16(&p->timbre_amt, -100, 100);
    clamp16(&p->morph_amt, -100, 100);
    clamp16(&p->decay, 0, 1000);
    clamp16(&p->colour, 0, 1000);
    for (i = 0; i < MACRO_LFOS; i++) {
        clamp16(&p->lfo_rate[i], 0, 1000);
        clamp16(&p->lfo_shape[i], 0, LFO_SHAPES - 1);
        clamp16(&p->lfo_sync[i], 0, 1);
    }
    clamp16(&p->env_a, 0, 1000);
    clamp16(&p->env_d, 0, 1000);
    clamp16(&p->env_s, 0, 1000);
    clamp16(&p->env_r, 0, 1000);
    clamp16(&p->blend, 0, 100);
    clamp16(&p->spread, 0, 100);
    clamp16(&p->mode, 0, MODES - 1);
    clamp16(&p->glide, 0, 1000);
    for (i = 0; i < MACRO_ROUTES; i++) {
        p->route[i].src = (int8_t)clampi(p->route[i].src, 0, SRC_COUNT - 1);
        p->route[i].dst = (int8_t)clampi(p->route[i].dst, 0, DST_COUNT - 1);
        clamp16(&p->route[i].amount, -100, 100);
    }
}

static void bank_load(void)
{
    const int n = fw_store_load(0, &bank, sizeof bank);
    const int old_n = (int)(sizeof bank.magic + sizeof bank.version +
                            sizeof bank.current + sizeof bank.global +
                            LEGACY_PRESETS * sizeof(macro_patch_t));
    uint32_t i;
    if (n == old_n && bank.magic == BANK_MAGIC && bank.version == 1u &&
        bank.current < LEGACY_PRESETS) {
        /* SAFE v1 migration: preserve all first 16 patches verbatim. Never
         * write the migrated bank to flash until the user explicitly SAVEs. */
        for (i = 0; i < PRESETS; ++i) {
            library_name_default(i);
            if (i >= LEGACY_PRESETS)
                patch_init(&bank.preset[i], 0);
        }
        bank.used = 0x0000FFFFu;
        bank.version = BANK_VERSION;
    } else if (n != (int)sizeof bank || bank.magic != BANK_MAGIC ||
               bank.version != BANK_VERSION || bank.current >= PRESETS) {
        factory_bank();
    }
    for (i = 0; i < PRESETS; i++) {
        patch_sanitize(&bank.preset[i]);
        bank.names[i][PATCH_NAME - 1u] = 0;
    }
    clamp16(&bank.global.bend_range, 0, 12);
    clamp16(&bank.global.fine, -100, 100);
    clamp16(&bank.global.legato, 0, 1);
    clamp16(&bank.global.channel, 0, 16);
}

static void mutant_device_load(void)
{
    mutant_device_config_t c;
    const int n = fw_store_load(1, &c, sizeof c);
    if (n == (int)sizeof c && c.magic == MUT_DEVICE_MAGIC &&
        c.version == 1u && c.midi_channel >= 0 && c.midi_channel <= 16 &&
        c.button_glow >= 0 && c.button_glow <= 3) {
        global.channel = c.midi_channel;
        button_glow = c.button_glow;
    }
    device_settings_dirty = 0;
}

static int mutant_device_save(void)
{
    mutant_device_config_t c;
    memset(&c, 0, sizeof c);
    c.magic = MUT_DEVICE_MAGIC;
    c.version = 1;
    c.midi_channel = global.channel;
    c.button_glow = button_glow;
    if (fw_store_save(1, &c, sizeof c) != 0)
        return -1;
    device_settings_dirty = 0;
    return 0;
}

static void preset_select(uint32_t i)
{
    i %= PRESETS;
    if (!(bank.used & (1u << i))) {
        message("EMPTY SLOT", fm1_ms);
        return; /* empty patches cannot be recalled */
    }
    bank.current = (uint16_t)i;
    fm1_irq_off();
    patch = bank.preset[bank.current];
    fm1_irq_on();
    /* Recalling a preset resets the temporary per-engine edit histories. */
    have_plaits_cache = 0;
    have_lofi_cache = 0;
    have_voice_cache = 0;
    have_hybrid_cache = 0;
    have_animal_cache = 0;
    have_animal_vox_cache = 0;
    mut_reset_on_preset();
    if (patch.engine < MUTANT_LOFI_MODEL)
        last_plaits_engine = patch.engine;
    dirty = D_ALL;
}

static void message(const char *s, uint32_t now)
{
    flash_msg = s;
    flash_msg_until = now + 1500u;
    dirty |= FW_BIT(D_STATUS);
}

static int edited(void) { return memcmp(&patch, &bank.preset[bank.current], sizeof patch) != 0; }

static void bank_save(uint32_t slot, uint32_t now)
{
    macro_patch_t previous;
    char previous_name[PATCH_NAME];
    const uint16_t keep = bank.current;
    const uint32_t used = bank.used;
    const macro_global_t prev_global = bank.global;
    if (slot >= PRESETS) return;
    previous = bank.preset[slot];
    memcpy(previous_name, bank.names[slot], PATCH_NAME);
    bank.preset[slot] = patch;
    if (name_staged) memcpy(bank.names[slot], name_draft, PATCH_NAME);
    else if (!(bank.used & (1u << slot))) library_name_default(slot);
    bank.names[slot][PATCH_NAME-1] = 0;
    bank.used |= 1u << slot;
    bank.current = (uint16_t)slot;
    bank.global = global;
    if (fw_store_save(0, &bank, sizeof bank) == 0) {
        name_staged = 0;
        message("PATCH SAVED", now);
        return;
    }
    bank.current = keep;
    bank.used = used;
    bank.global = prev_global;
    bank.preset[slot] = previous;
    memcpy(bank.names[slot], previous_name, PATCH_NAME);
    message("SAVE FAILED", now);
}

/* Rename an occupied patch WITHOUT overwriting its saved sound. */
static void bank_rename(uint32_t slot, const char name[PATCH_NAME], uint32_t now)
{
    char prior[PATCH_NAME];
    if (slot >= PRESETS || !(bank.used & (1u << slot))) return;
    memcpy(prior, bank.names[slot], PATCH_NAME);
    memcpy(bank.names[slot], name, PATCH_NAME);
    bank.names[slot][PATCH_NAME - 1u] = 0;
    if (fw_store_save(0, &bank, sizeof bank) != 0) {
        memcpy(bank.names[slot], prior, PATCH_NAME);
        message("NAME ERROR", now);
    } else {
        message("NAME SAVED", now);
    }
}

static void bank_delete(uint32_t slot, uint32_t now)
{
    const uint32_t previous = bank.used;
    const uint16_t old_current = bank.current;
    uint32_t i;
    if (slot >= PRESETS || !(bank.used & (1u << slot))) {
        message("EMPTY SLOT", now);
        return;
    }
    if ((bank.used & (bank.used - 1u)) == 0u) {
        message("KEEP ONE PATCH", now);
        return; /* startup always needs one valid playable preset */
    }
    bank.used &= ~(1u << slot);
    if (bank.current == slot) {
        for (i = 0; i < PRESETS; ++i)
            if (bank.used & (1u << i)) {
                bank.current = (uint16_t)i;
                break;
            }
    }
    if (fw_store_save(0, &bank, sizeof bank) != 0) {
        bank.used = previous;
        bank.current = old_current;
        message("DELETE FAILED", now);
        return;
    }
    delete_armed = 0;
    name_staged = 0;
    message("PATCH DELETED", now);
    dirty = D_ALL;
}

static int adjust(int16_t *v, int32_t d, int32_t step, int32_t lo, int32_t hi)
{
    const int16_t next = (int16_t)clampi(*v + d * step, lo, hi);
    if (next == *v)
        return 0;
    *v = next;
    return 1;
}

/* steps scaled by how fast the knob turns: ms per detent, measured across frames */
static int32_t knob_accel(int32_t d, uint32_t gap)
{
    const uint32_t each = gap / (uint32_t)(d < 0 ? -d : d);
    if (each <= 20u)
        return d * 8;
    if (each <= 40u)
        return d * 4;
    if (each <= 80u)
        return d * 2;
    return d;
}

static void knob_speed(const fw_input_t *in)
{
    uint32_t k;
    for (k = 0; k < FW_KNOB_COUNT; k++) {
        knob_fast[k] = in->knob[k] ? knob_accel(in->knob[k], in->ms - knob_ms[k]) : 0;
        if (in->knob[k])
            knob_ms[k] = in->ms;
    }
}

static int adjust_param(const param_t *p, const fw_input_t *in, uint32_t k)
{
    if (!p->value || !in->knob[k])
        return 0;
    if (p->hi - p->lo < 40 * p->step)
        return adjust(p->value, in->knob[k], p->step, p->lo, p->hi);
    return adjust(p->value, knob_fast[k], p->step, p->lo, p->hi);
}

static void fmt_signed(char *b, int32_t v)
{
    if (v > 0) {
        b[0] = '+';
        fmt_int(b + 1, v);
        return;
    }
    fmt_int(b, v);
}

/* the envelope's times, as macro.cc: 1 ms * 10^(4 v / 1000), 250 steps a decade */
static uint32_t env_time_us(int32_t v)
{
    static const uint16_t DECADE[26] = {1000, 1096, 1202, 1318, 1445, 1585, 1738, 1905, 2089, 2291, 2512, 2754, 3020,
                                        3311, 3631, 3981, 4365, 4786, 5248, 5754, 6310, 6918, 7586, 8318, 9120, 10000};
    static const uint32_t SCALE[5] = {1u, 10u, 100u, 1000u, 10000u};
    const int32_t c = clampi(v, 0, 1000);
    const int32_t s = c / 10, f = c % 10;
    const int32_t j = s % 25;
    const uint32_t m = (uint32_t)(DECADE[j] * (10 - f) + DECADE[j + 1] * f) / 10u;
    return m * SCALE[s / 25];
}

static void fmt_time(char *b, uint32_t size, uint32_t us)
{
    if (us < 9950u) {
        fmt_fix(b, (int32_t)((us + 50u) / 100u), 1);
        str_cpy(b + str_len(b), " ms", size - str_len(b));
        return;
    }
    if (us < 999500u) {
        fmt_int(b, (int32_t)((us + 500u) / 1000u));
        str_cpy(b + str_len(b), " ms", size - str_len(b));
        return;
    }
    if (us < 9995000u) {
        fmt_fix(b, (int32_t)((us + 5000u) / 10000u), 2);
        str_cpy(b + str_len(b), " s", size - str_len(b));
        return;
    }
    fmt_fix(b, (int32_t)((us + 50000u) / 100000u), 1);
    str_cpy(b + str_len(b), " s", size - str_len(b));
}

static void format_param(char *b, uint32_t size, const param_t *p)
{
    const int32_t v = *p->value;
    if (p->fmt == FMT_TIME) {
        fmt_time(b, size, env_time_us(v));
        return;
    }
    if (p->fmt == FMT_100) {
        fmt_int(b, v / 10);
        return;
    }
    if (p->fmt == FMT_BIP || p->fmt == FMT_SEMI) {
        fmt_signed(b, v);
        if (p->fmt == FMT_SEMI)
            str_cpy(b + str_len(b), " ST", size - str_len(b));
        return;
    }
    if (p->fmt == FMT_ENUM) {
        str_cpy(b, p->names[v], size);
        return;
    }
    if (p->fmt == FMT_ONOFF) {
        str_cpy(b, v ? "ON" : "OFF", size);
        return;
    }
    if (p->fmt == FMT_CHANNEL && v == 0) {
        str_cpy(b, "OMNI", size);
        return;
    }
    fmt_int(b, v);
}

static void note_name(char *b, int32_t note10)
{
    const int32_t n = (note10 + 5) / 10;
    const int32_t safe = clampi(n, 0, 127);
    str_cpy(b, NOTE_NAME[safe % 12], 4);
    fmt_int(b + str_len(b), safe / 12 - 1);
}

static void draw_bar(int32_t x, int32_t y, int32_t w, int32_t base, int32_t lo, int32_t hi, int32_t mod, uint16_t c)
{
    const int32_t span = hi - lo;
    const int32_t bx = x + (clampi(base, lo, hi) - lo) * w / span;
    const int32_t mx = x + (clampi(mod, lo, hi) - lo) * w / span;
    const int32_t zero = lo < 0 ? x + (0 - lo) * w / span : x;
    cv_rect(x, y, w, 4, C_DIM);
    cv_rect(zero < bx ? zero : bx, y, zero < bx ? bx - zero : zero - bx, 4, c);
    if (mx != bx)
        cv_rect(mx - 1, y - 3, 3, 10, C_WHITE);
}

static void draw_row(uint32_t y, uint16_t c, const char *label, const char *sub, const char *value,
                     int32_t base, int32_t lo, int32_t hi, int32_t mod)
{
    int32_t x;
    cv_begin(240, ROW_H, C_BLACK);
    x = cv_text(8, 1, &FONT_S, label, c);
    if (sub)
        cv_text(x + 8, 1, &FONT_S, sub, C_HI);
    cv_text(232 - text_w(&FONT_S, value), 1, &FONT_S, value, C_HI);
    draw_bar(8, 20, 224, base, lo, hi, mod, c);
    cv_blit(0, y);
}

static void draw_title(const char *title, const char *right)
{
    cv_begin(240, 46, C_BLACK);
    cv_text(8, 8, &FONT_L, title, C_WHITE);
    if (right)
        cv_text(232 - text_w(&FONT_S, right), 2, &FONT_S, right, C_GRAY);
    cv_blit(0, 0);
}

static void draw_main_header(void)
{
    char b[16];
    const int32_t e = patch.engine;
    const uint32_t bk = (uint32_t)e / 8u;
    int32_t i;
    cv_begin(240, 46, C_BLACK);
    cv_rect(8, 2, 14, 14, BANK_COLOR[bk]);
    cv_text(11, 0, &FONT_S, BANK_LETTER[bk], C_BLACK);
    fmt_int(b, e % 8 + 1);
    str_cpy(b + str_len(b), e >= MUTANT_LOFI_MODEL ? " / 5" : " / 8", sizeof b - str_len(b));
    cv_text(28, 0, &FONT_S, b, C_GRAY);
    for (i = 0; i < MUTANT_ENGINES; i++) {
        const int32_t x = 160 + (i % 8) * 9, y = 2 + (i / 8) * 5;
        cv_rect(x, y, 7, 3, i == e ? BANK_COLOR[i / 8] : C_DIM);
        if (i == mon.engine && i != e)
            cv_rect(x, y, 7, 3, C_GRAY);
    }
    cv_text(8, 14, &FONT_L, MODEL_NAME[e], C_WHITE);
    cv_blit(0, 0);
}

static int32_t patched(uint32_t dst) { return (mon.patched >> (dst - 1u)) & 1u; }

static int32_t main_mod(uint32_t row)
{
    static const uint8_t DST[4] = {DST_HARM, DST_TIMBRE, DST_MORPH, DST_PITCH};
    const int32_t v = mon.dst[DST[row]];
    if (row == 3)
        return patch.transpose + v * 12 / 1000;
    return *knob_field(row) + v;
}

static void draw_main_row(uint32_t row)
{
    static const char *const LABEL[4] = {"HARM", "TIMBRE", "MORPH", "FREQ"};
    static const char *const CHIP_LABEL[4] = {"CHIP", "WAVE", "DUTY", "FREQ"};
    static const char *const VOICE_LABEL[4] = {"VOWEL", "VOWL2", "TALK", "FREQ"};
    static const char *const HYBRID_LABEL[4] = {"CHIP", "WAVE", "VOWEL", "FREQ"};
    static const char *const ANIMAL_VOX_LABEL[4] = {"MODE", "CALL", "VOWEL", "FREQ"};
    static const char *const ANIMAL_LABEL[5][4] = {
        {"MODE", "TOUCH", "COUPLE", "FREQ"},
        {"MODE", "CLICK", "Q", "FREQ"},
        {"MODE", "PRESS", "CHAOS", "FREQ"},
        {"MODE", "BUZZ", "DRIFT", "FREQ"},
        {"MODE", "MOUTH", "ROUGH", "FREQ"}
    };
    const uint32_t animal_mode = (uint32_t)(patch.harmonics * 4 / 1000);
    const char *const *names = patch.engine == MUTANT_LOFI_MODEL ? CHIP_LABEL :
                               patch.engine == MUTANT_VOICE_MODEL ? VOICE_LABEL :
                               patch.engine == MUTANT_HYBRID_MODEL ? HYBRID_LABEL :
                               patch.engine == MUTANT_ANIMAL_MODEL ? ANIMAL_LABEL[animal_mode] :
                               patch.engine == MUTANT_ANIMAL_VOX_MODEL ? ANIMAL_VOX_LABEL : LABEL;
    char b[16], n[8];
    const uint32_t y = 48u + row * 30u;
    if (row == 3) {
        fmt_signed(b, patch.transpose);
        note_name(n, mon.note10);
        str_cpy(b + str_len(b), " ST  ", sizeof b - str_len(b));
        str_cpy(b + str_len(b), n, sizeof b - str_len(b));
        draw_row(y, KNOB_COLOR[3], names[3], 0, b, patch.transpose, -24, 24, main_mod(3));
        return;
    }
    if (patch.engine == MUTANT_ANIMAL_MODEL || patch.engine == MUTANT_ANIMAL_VOX_MODEL) {
        if (row == 0)
            str_cpy(b, N_ANIMAL_MODE[animal_mode], sizeof b);
        else
            fmt_int(b, *knob_field(row) * 127 / 1000);
    }
    else if (patch.engine == MUTANT_LOFI_MODEL || patch.engine == MUTANT_HYBRID_MODEL)
        fmt_int(b, row < 2u ? *knob_field(row) * 4 / 1000 : *knob_field(row) * 127 / 1000);
    else if (patch.engine == MUTANT_VOICE_MODEL)
        fmt_int(b, *knob_field(row) * 127 / 1000);
    else
        fmt_int(b, *knob_field(row) / 10);
    draw_row(y, KNOB_COLOR[row], names[row], patch.engine >= MUTANT_LOFI_MODEL ? 0 :
             MODEL_PARAM[patch.engine][row], b, *knob_field(row), 0, 1000, main_mod(row));
}

static void draw_text_line(uint32_t y, const char *s, uint16_t c)
{
    cv_begin(240, 18, C_BLACK);
    cv_text(8, 1, &FONT_S, s, c);
    cv_blit(0, y);
}

static void draw_enc_line(void)
{
    char b[40], v[16];
    const page_t *pg = &PAGE_DEF[page];
    uint32_t i;
    b[0] = 0;
    if (page == PAGE_MAIN)
        str_cpy(b, "SEL MODEL  ALGO BANK", sizeof b);
    if (page == PAGE_MATRIX)
        str_cpy(b, "SEL SLOT  K1 SRC K2 DST K3/4 AMT", sizeof b);
    if (page == PAGE_SAVE)
        str_cpy(b, delete_armed ? "REC=CONFIRM DEL  SAVE=CANCEL" : "EDIT=NAME  REC HOLD=DEL", sizeof b);
    if (page == PAGE_NAME)
        str_cpy(b, "SEL=CURSOR  ALGO=CHAR  SAVE=OK", sizeof b);
    if (page == PAGE_CLOCK)
        str_cpy(b, "SEQ=MUTATION  CLOCK=TARGETS", sizeof b);
    if (page == PAGE_MUTANT)
        str_cpy(b, "SEQ=CLOCK  PLAY=MUT/RUN", sizeof b);
    for (i = 0; page != PAGE_MAIN && page != PAGE_MATRIX &&
         page != PAGE_SAVE && page != PAGE_NAME && i < 2u; i++) {
        if (!pg->enc[i].label)
            continue;
        str_cpy(b + str_len(b), i ? " ALGO " : "SEL ", sizeof b - str_len(b));
        str_cpy(b + str_len(b), pg->enc[i].label, sizeof b - str_len(b));
        str_cpy(b + str_len(b), " ", sizeof b - str_len(b));
        format_param(v, sizeof v, &pg->enc[i]);
        str_cpy(b + str_len(b), v, sizeof b - str_len(b));
    }
    draw_text_line(168, b, C_GRAY);
}

static void draw_status(void)
{
    char b[48], n[8];
    cv_begin(240, 18, C_BLACK);
    cv_rect(0, 0, 240, 1, C_DIM);
    if (flash_msg) {
        cv_text(8, 2, &FONT_S, flash_msg, C_ACCENT);
        cv_blit(0, 222);
        return;
    }
    cv_text(8, 2, &FONT_S, mut_machine ? "MUTANT" : "STUDIO",
            mut_machine ? C_ACCENT : C_HI);
    cv_text(60, 2, &FONT_S, mut_running ? "RUN" :
            mut_have_capture ? "CAP" : "", BANK_COLOR[2]);
    str_cpy(b, "P", sizeof b);
    fmt_int(n, bank.current + 1);
    str_cpy(b + 1, n, sizeof b - 1);
    str_cpy(b + str_len(b), edited() ? "*" : "", sizeof b - str_len(b));
    cv_text(104, 2, &FONT_S, b, C_HI);
    str_cpy(b, "OCT", sizeof b);
    fmt_signed(n, octave);
    str_cpy(b + 3, n, sizeof b - 3);
    cv_text(140, 2, &FONT_S, b, C_GRAY);
    fmt_int(n, (int32_t)(fw_stats.cpu_q8 * 100u >> 8));
    str_cpy(n + str_len(n), overloads != overloads_seen ? "%!" : "%", sizeof n - str_len(n));
    cv_text(232 - text_w(&FONT_S, n), 2, &FONT_S, n,
            fw_stats.cpu_q8 > 192u || overloads != overloads_seen ? BANK_COLOR[2] : C_GRAY);
    overloads_seen = overloads;
    cv_blit(0, 222);
}

static void draw_scope(void)
{
    uint32_t x;
    int32_t prev = 16;
    cv_begin(240, 32, C_BLACK);
    cv_rect(0, 16, 240, 1, C_DIM);
    for (x = 0; x < SCOPE_N; x++) {
        const int32_t y = 16 - scope[x] / 900;
        cv_line((int32_t)x - 1, prev, (int32_t)x, y, BANK_COLOR[patch.engine / 8]);
        prev = y;
    }
    cv_blit(0, 188);
    scope_ready = 0;
}

static void draw_generic_row(uint32_t row)
{
    const param_t *p = &PAGE_DEF[page].knob[row];
    char b[16];
    const uint32_t y = 48u + row * 30u;
    if (!p->label) {
        cv_begin(240, ROW_H, C_BLACK);
        cv_blit(0, y);
        return;
    }
    format_param(b, sizeof b, p);
    if (patch.engine == MUTANT_ANIMAL_VOX_MODEL && page == PAGE_ATTN && row < 3u) {
        static const char *const N[] = {"SHIFT", "Q", "CHAOS"};
        fmt_int(b, row == 0u ? *p->value * 12 / 100 : (*p->value + 100) * 127 / 200);
        draw_row(y, KNOB_COLOR[row], N[row], 0, b, *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_ANIMAL_VOX_MODEL && page == PAGE_LPG) {
        static const char *const N[] = {"WET %", "RATE", "GROUP", "TEMP/FM"};
        const int32_t v = row == 0u ? *p->value / 10 :
                          row == 1u ? *p->value * 127 / 1000 :
                          row == 2u ? *p->value * 15 / 100 : *p->value * 40 / 100;
        fmt_int(b, v);
        draw_row(y, KNOB_COLOR[row], N[row], 0, b, *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_ANIMAL_MODEL && page == PAGE_ATTN && row < 3u) {
        const uint32_t mode = (uint32_t)(patch.harmonics * 4 / 1000);
        const char *label = row == 0u ? (mode == AN_CMOS ? "CAP" : "SIZE") :
                            row == 1u ? (mode == AN_CMOS ? "HYST" :
                                           mode == AN_PULSE ? "DETUNE" :
                                           mode == AN_WING ? "DOPPLR" : "SWEEP") : "RATE";
        fmt_int(b, row == 1u ? *p->value * 64 / 100 : (*p->value + 100) * 127 / 200);
        draw_row(y, KNOB_COLOR[row], label, 0, b, *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_ANIMAL_MODEL && page == PAGE_LPG && row < 2u) {
        fmt_int(b, row == 0u ? *p->value * 15 / 1000 : *p->value * 40 / 1000);
        draw_row(y, KNOB_COLOR[row], row == 0u ? "GROUP" :
                 patch.harmonics * 4 / 1000 == AN_CMOS ? "FM" :
                 patch.harmonics * 4 / 1000 == AN_GLOTT ? "AIR" : "TEMP",
                 0, b,
                 *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_HYBRID_MODEL && page == PAGE_ATTN && row < 3u) {
        static const char *const N[] = {"SHIFT", "Q", "CRSH"};
        fmt_int(b, row == 0 ? *p->value * 12 / 100 : (*p->value + 100) * 127 / 200);
        draw_row(y, KNOB_COLOR[row], N[row], 0, b, *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_HYBRID_MODEL && page == PAGE_LPG) {
        static const char *const N[] = {"WET %", "TONE", "VOWL2", "SPEED"};
        const int32_t v = row == 0 ? *p->value / 10 :
                          row == 1 ? *p->value * 127 / 1000 :
                          row == 2 ? *p->value * 127 / 100 : *p->value;
        fmt_int(b, v);
        draw_row(y, KNOB_COLOR[row], N[row], 0, b, *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_VOICE_MODEL && page == PAGE_ATTN && row < 3u) {
        static const char *const N[] = {"SHIFT", "BUZZ", "BREATH"};
        fmt_int(b, row == 0u ? *p->value * 12 / 100 : (*p->value + 100) * 127 / 200);
        draw_row(y, KNOB_COLOR[row], N[row], 0, b, *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_VOICE_MODEL && page == PAGE_LPG && row < 2u) {
        fmt_int(b, *p->value * 127 / 1000);
        draw_row(y, KNOB_COLOR[row], row ? "RAND" : "Q", 0, b,
                 *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_LOFI_MODEL && page == PAGE_ATTN && row < 3u) {
        static const char *const N[] = {"CRSH", "SWP", "VIB"};
        fmt_int(b, (*p->value + 100) * 127 / 200);
        draw_row(y, KNOB_COLOR[row], N[row], 0, b, *p->value, p->lo, p->hi, *p->value);
        return;
    }
    if (patch.engine == MUTANT_LOFI_MODEL && page == PAGE_LPG && row < 2u) {
        fmt_int(b, *p->value * (row ? 127 : 3) / 1000);
        draw_row(y, KNOB_COLOR[row], row ? "TONE" : "ARP", 0, b,
                 *p->value, p->lo, p->hi, *p->value);
        return;
    }
    draw_row(y, KNOB_COLOR[row], p->label, 0, b, *p->value, p->lo, p->hi, *p->value);
}

static void draw_matrix_row(uint32_t i)
{
    const macro_route_t *r = &patch.route[i];
    const int32_t live = mon.src[(uint32_t)r->src % SRC_COUNT] * r->amount / 100;
    const uint16_t c = i == route_sel ? C_WHITE : C_GRAY;
    char b[8];
    cv_begin(240, 18, i == route_sel ? RGB(30, 40, 70) : C_BLACK);
    fmt_int(b, (int32_t)i + 1);
    cv_text(6, 1, &FONT_S, b, i == route_sel ? C_ACCENT : C_DIM);
    cv_text(24, 1, &FONT_S, SRC_NAME[(uint32_t)r->src % SRC_COUNT], c);
    cv_text(72, 1, &FONT_S, ">", C_DIM);
    cv_text(86, 1, &FONT_S, DST_NAME[(uint32_t)r->dst % DST_COUNT], c);
    fmt_signed(b, r->amount);
    cv_text(186 - text_w(&FONT_S, b), 1, &FONT_S, b, c);
    cv_rect(192, 7, 44, 4, C_DIM);
    if (r->src && r->dst && r->amount) {
        const int32_t w = clampi(live, -1000, 1000) * 22 / 1000;
        cv_rect(w < 0 ? 214 + w : 214, 7, w < 0 ? -w : w, 4, C_ACCENT);
    }
    cv_blit(0, 48u + i * 20u);
}

static void draw_save_row(uint32_t row)
{
    char b[32], n[8];
    const uint32_t slot = (save_slot + PRESETS + row - 1u) % PRESETS;
    str_cpy(b, row == 1 ? "> P" : "  P", sizeof b);
    fmt_int(n, (int32_t)slot + 1);
    str_cpy(b + 3, n, sizeof b - 3);
    str_cpy(b + str_len(b), bank.used & (1u << slot) ? "  " : "  [EMPTY] ", sizeof b - str_len(b));
    if (bank.used & (1u << slot))
        str_cpy(b + str_len(b), bank.names[slot], sizeof b - str_len(b));
    cv_begin(240, ROW_H, C_BLACK);
    cv_text(8, 6, &FONT_S, b, row == 1 ? C_WHITE : C_DIM);
    cv_blit(0, 48u + row * 30u);
}

static void draw_name_row(uint32_t row)
{
    char b[48], n[8];
    if (row == 0u) {
        str_cpy(b, "NAME: ", sizeof b);
        str_cpy(b + str_len(b), name_draft, sizeof b - str_len(b));
    } else if (row == 1u) {
        str_cpy(b, "CHAR ", sizeof b);
        fmt_int(n, name_cursor + 1);
        str_cpy(b + str_len(b), n, sizeof b - str_len(b));
        str_cpy(b + str_len(b), "  (SELECT / ALGO)", sizeof b - str_len(b));
    } else {
        str_cpy(b, "SAVE = ACCEPT, HOME = EXIT", sizeof b);
    }
    draw_text_line(48u + row * 30u, b, row ? C_GRAY : C_WHITE);
}

static void draw_strip(uint32_t bit)
{
    if (bit == D_HEADER && page == PAGE_MAIN)
        draw_main_header();
    if (bit == D_HEADER && page == PAGE_MATRIX)
        draw_title("MOD MATRIX", 0);
    if (bit == D_HEADER && page == PAGE_SAVE)
        draw_title("PATCH LIBRARY", "SAVE=WRITE");
    if (bit == D_HEADER && page == PAGE_NAME)
        draw_title("EDIT NAME", "12 CHARS");
    if (bit == D_HEADER && page == PAGE_MUTANT)
        draw_title("MUTATION", mut_machine ? "MUTANT" : "STUDIO");
    if (bit == D_HEADER && page == PAGE_DEVICE)
        draw_title("DEVICE", "SAVE=CONFIG");
    if (bit == D_HEADER && page != PAGE_MAIN && page != PAGE_MATRIX &&
        page != PAGE_SAVE && page != PAGE_NAME && page != PAGE_MUTANT)
        draw_title(PAGE_DEF[page].title, 0);
    if (bit >= D_ROW0 && bit < D_ROW0 + 8u && page == PAGE_MATRIX)
        draw_matrix_row(bit - D_ROW0);
    if (bit >= D_ROW0 && bit < D_ROW0 + 4u && page == PAGE_MAIN)
        draw_main_row(bit - D_ROW0);
    if (bit >= D_ROW0 && bit < D_ROW0 + 3u && page == PAGE_SAVE)
        draw_save_row(bit - D_ROW0);
    if (bit >= D_ROW0 && bit < D_ROW0 + 3u && page == PAGE_NAME)
        draw_name_row(bit - D_ROW0);
    if (bit >= D_ROW0 && bit < D_ROW0 + 4u && page != PAGE_MAIN &&
        page != PAGE_MATRIX && page != PAGE_SAVE && page != PAGE_NAME)
        draw_generic_row(bit - D_ROW0);
    if (bit == D_ENC && page != PAGE_MATRIX)
        draw_enc_line();
    if (bit == D_SCOPE && page != PAGE_MATRIX)
        draw_scope();
    if (bit == D_STATUS)
        draw_status();
}

static void clear_page(void)
{
    lcd_fill(0, 0, 240, 222, C_BLACK);
}

static void draw(void)
{
    uint32_t n = 0, bit;
    for (bit = 0; bit < 15u && n < DRAWS_PER_FRAME; bit++) {
        if (!(dirty & FW_BIT(bit)) || bit == D_SCOPE)
            continue;
        dirty &= ~FW_BIT(bit);
        draw_strip(bit);
        n++;
    }
    if (n == 0 && (dirty & FW_BIT(D_SCOPE)) && scope_ready) {
        dirty &= ~FW_BIT(D_SCOPE);
        draw_strip(D_SCOPE);
    }
}

static void track_modulation(void)
{
    uint32_t i;
    if (page == PAGE_MAIN) {
        for (i = 0; i < 4u; i++) {
            const int16_t m = (int16_t)main_mod(i);
            const int32_t diff = m - shown_mod[i];
            if (diff > 8 || diff < -8 || (i == 3u && diff)) {
                shown_mod[i] = m;
                dirty |= FW_BIT(D_ROW0 + i);
            }
        }
        if (mon.engine != shown_mod[4]) {
            shown_mod[4] = mon.engine;
            dirty |= FW_BIT(D_HEADER) | FW_BIT(D_ROW0 + 3u);
        }
        dirty |= FW_BIT(D_SCOPE);
        return;
    }
    if (page == PAGE_MATRIX && (frame_count & 3u) == 0u)
        dirty |= FW_BIT(D_ROW0 + frame_count / 4u % MACRO_ROUTES);
}

static void set_page(uint32_t p)
{
    if (p == page)
        return;
    page = p;
    dirty = D_ALL;
    clear_page();
}

static void note_on(uint32_t note, uint32_t vel)
{
    if (patch.engine == MUTANT_LOFI_MODEL)
        lo_note_on((uint8_t)note, (uint8_t)vel, &patch);
    else if (patch.engine == MUTANT_HYBRID_MODEL)
        hy_note_on((uint8_t)note, (uint8_t)vel, &patch);
    else if (patch.engine == MUTANT_ANIMAL_MODEL)
        an_note_on((uint8_t)note, (uint8_t)vel, &patch);
    else if (patch.engine == MUTANT_ANIMAL_VOX_MODEL)
        av_note_on((uint8_t)note, (uint8_t)vel, &patch);
    else if (patch.engine == MUTANT_VOICE_MODEL)
        vo_note_on((uint8_t)note, (uint8_t)vel, &patch);
    else
        macro_note_on((uint8_t)note, (uint8_t)vel);
}

static void note_off(uint32_t note)
{
    if (hold)
        return;
    if (patch.engine == MUTANT_LOFI_MODEL)
        lo_note_off((uint8_t)note);
    else if (patch.engine == MUTANT_HYBRID_MODEL)
        hy_note_off((uint8_t)note);
    else if (patch.engine == MUTANT_ANIMAL_MODEL)
        an_note_off((uint8_t)note);
    else if (patch.engine == MUTANT_ANIMAL_VOX_MODEL)
        av_note_off((uint8_t)note);
    else if (patch.engine == MUTANT_VOICE_MODEL)
        vo_note_off((uint8_t)note);
    else
        macro_note_off((uint8_t)note);
}

static void handle_buttons(const fw_input_t *in)
{
    static const uint8_t MAP[][2] = {
        {FW_BTN_HOME, PAGE_MAIN}, {FW_BTN_SCL, PAGE_ATTN}, {FW_BTN_FX, PAGE_LPG}, {FW_BTN_ENV, PAGE_ENV},
        {FW_BTN_LFO, PAGE_LFO}, {FW_BTN_EDIT, PAGE_MATRIX}, {FW_BTN_SEQ, PAGE_MUTANT}
    };
    const uint32_t was = page;
    uint32_t i;
    for (i = 0; i < FW_NELEM(MAP); i++) {
        if (in->pressed & FW_BIT(MAP[i][0])) {
            if (MAP[i][0] == FW_BTN_SEQ && was == PAGE_MUTANT)
                set_page(PAGE_CLOCK);
            else
                set_page(MAP[i][1]);
        }
    }
    if (was == PAGE_SAVE && (in->pressed & FW_BIT(FW_BTN_EDIT))) {
        memcpy(name_draft, bank.names[save_slot], PATCH_NAME);
        if (!(bank.used & (1u << save_slot)))
            str_cpy(name_draft, "UNTITLED", PATCH_NAME);
        name_cursor = 0;
        name_staged = 0;
        delete_armed = 0;
        set_page(PAGE_NAME);
    }
    /* GLO short click toggles machine only on release. A long hold opens
     * the unmodified GLOBAL controls, and does not toggle the machine. */
    if (in->pressed & FW_BIT(FW_BTN_GLO)) {
        glo_press_ms = in->ms;
        glo_long = 0;
    }
    if ((in->held & FW_BIT(FW_BTN_GLO)) && !glo_long &&
        (uint32_t)(in->ms - glo_press_ms) >= 650u) {
        glo_long = 1;
        /* A second long GLO press from GLOBAL opens DEVICE;
         * from DEVICE it returns to GLOBAL. A tap always switches
         * STUDIO/MUTANT as before. */
        set_page(page == PAGE_GLOBAL ? PAGE_DEVICE : PAGE_GLOBAL);
    }
    if (in->released & FW_BIT(FW_BTN_GLO)) {
        if (!glo_long) {
            mut_toggle_machine(in->ms);
            set_page(PAGE_MAIN);
        }
    }
    /* REC: tap captures, hold 0.65..2s restores, hold >2s clears.
     * Wait for release before restoring to distinguish the two
     * long-press gestures WITHOUT restoring while clearing.
     * The snapshot remains shared between the two machine modes. */
    if (in->pressed & FW_BIT(FW_BTN_REC)) {
        rec_press_ms = in->ms;
        rec_long = 0;
    }
    if ((in->held & FW_BIT(FW_BTN_REC)) && !rec_long &&
        (uint32_t)(in->ms - rec_press_ms) >= 2000u) {
        rec_long = 1;
        if (was == PAGE_SAVE) {
            delete_armed = 1;
            delete_armed_at = in->ms;
            message("REC TO DELETE", in->ms);
        } else if (was != PAGE_NAME) {
            mut_clear_capture(in->ms);
        }
    }
    if (in->released & FW_BIT(FW_BTN_REC)) {
        if (was == PAGE_SAVE && !rec_long) {
            if (delete_armed && (uint32_t)(in->ms - delete_armed_at) < 8000u) {
                bank_delete(save_slot, in->ms);
                delete_armed = 0;
                dirty = D_ALL;
            }
        } else if (was != PAGE_NAME) {
            if (rec_long) { /* clear action already fired */ }
            else if ((uint32_t)(in->ms - rec_press_ms) >= 650u)
                mut_restore(in->ms);
            else mut_checkpoint(in->ms);
        }
    }
    /* HOME cycles Plaits -> LOFI -> VOICE -> CHIP VOX -> ANIMAL -> ANIMAL VOX -> Plaits.
     * One-button access for web emulator; HOME + key still selects exactly. */
    if (was == PAGE_MAIN && (in->pressed & FW_BIT(FW_BTN_HOME)) &&
        !in->keys && !in->keys_pressed) {
        switch_engine(patch.engine == MUTANT_LOFI_MODEL ? MUTANT_VOICE_MODEL :
                      patch.engine == MUTANT_VOICE_MODEL ? MUTANT_HYBRID_MODEL :
                      patch.engine == MUTANT_HYBRID_MODEL ? MUTANT_ANIMAL_MODEL :
                      patch.engine == MUTANT_ANIMAL_MODEL ? MUTANT_ANIMAL_VOX_MODEL :
                      patch.engine == MUTANT_ANIMAL_VOX_MODEL ? last_plaits_engine : MUTANT_LOFI_MODEL);
    }
    if ((in->pressed & FW_BIT(FW_BTN_SAVE)) &&
        (was == PAGE_GLOBAL || was == PAGE_DEVICE)) {
        /* Explicit device-only SAVE, no preset or bank write. */
        message(mutant_device_save() == 0 ? "CONFIG SAVED" : "CONFIG ERROR", in->ms);
    }
    if ((in->pressed & FW_BIT(FW_BTN_SAVE)) && was == PAGE_SAVE) {
        if (delete_armed) {
            delete_armed = 0;
            message("DELETE CANCELLED", in->ms);
        } else {
            bank_save(save_slot, in->ms);
            set_page(PAGE_MAIN);
        }
    }
    if ((in->pressed & FW_BIT(FW_BTN_SAVE)) && was == PAGE_NAME) {
        name_draft[PATCH_NAME - 1] = 0;
        if (bank.used & (1u << save_slot)) {
            bank_rename(save_slot, name_draft, in->ms);
            name_staged = 0; /* leave original saved sound intact */
        } else {
            name_staged = 1; /* staged for first SAVE of new sound */
        }
        set_page(PAGE_SAVE);
    }
    if ((in->pressed & FW_BIT(FW_BTN_SAVE)) && was != PAGE_SAVE &&
        was != PAGE_NAME && was != PAGE_GLOBAL && was != PAGE_DEVICE) {
        save_slot = bank.current;
        name_staged = 0;
        delete_armed = 0;
        set_page(PAGE_SAVE);
    }
    /* PLAY performs one bounded mutation in STUDIO; starts/stops autonomous
     * behavior in MUTANT. ARP is full-range RANDOM in STUDIO and a one-step
     * perturbation in MUTANT. Both actions preserve engine and EDIT routes. */
    if (in->pressed & FW_BIT(FW_BTN_PLAY)) {
        if (mut_machine)
            mut_toggle_run(in->ms);
        else
            mut_step(in->ms);
    }
    if (in->pressed & FW_BIT(FW_BTN_ARP)) {
        if (mut_machine)
            mut_step(in->ms);
        else
            mut_randomize_full(in->ms);
    }
    if (in->pressed & FW_BIT(FW_BTN_OCT_DOWN))
        octave = clampi(octave - 1, -3, 3);
    if (in->pressed & FW_BIT(FW_BTN_OCT_UP))
        octave = clampi(octave + 1, -3, 3);
    if (in->pressed & (FW_BIT(FW_BTN_OCT_DOWN) | FW_BIT(FW_BTN_OCT_UP)))
        dirty |= FW_BIT(D_STATUS);
}

static void handle_keys(const fw_input_t *in)
{
    const uint32_t model_mode = (in->held & FW_BIT(FW_BTN_HOME)) != 0u;
    uint32_t k;
    for (k = 0; k < FW_KEYS; k++) {
        if ((in->keys_released & FW_BIT(k)) && (key_held & FW_BIT(k))) {
            key_held &= ~FW_BIT(k);
            note_off(key_note[k]);
        }
        if (!(in->keys_pressed & FW_BIT(k)))
            continue;
        if (model_mode && k < MUTANT_ENGINES) {
            switch_engine((int16_t)k);
            continue;
        }
        key_note[k] = (uint8_t)clampi((int32_t)(FW_KEY_BASE_NOTE + k) + octave * 12, 0, 127);
        key_held |= FW_BIT(k);
        note_on(key_note[k], KEY_VELOCITY);
    }
}

static void handle_midi_cc(uint32_t cc, uint32_t v)
{
    /* Dedicated Mutant performance CCs, accepted only on selected MIDI CH.
     * 40 DEPTH; 41 SPEED; 42 INSTAB; 43 STYLE.
     * 44 RUN (>=64 on, <64 off); 45 RANDOM/STEP; 46 CAPTURE;
     * 47 RESTORE; 48 STUDIO/MUTANT; 49 CLEAR CAPTURE.
     * The action CCs are triggered on low-to-high transitions only. */
    if (cc >= 40u && cc <= 43u) {
        int16_t *dest = cc == 40u ? &mut_depth : cc == 41u ? &mut_speed :
                        cc == 42u ? &mut_instability : &mut_style;
        *dest = (int16_t)(cc == 43u ? v * MUT_STYLES / 128u : v * 100u / 127u);
        dirty |= FW_BIT(D_HEADER) | 0x1Eu;
        return;
    }
    if (cc >= 50u && cc <= 52u) {
        if (cc == 50u) mut_clock_mode = (int16_t)(v * MUT_CLK_COUNT / 128u);
        else if (cc == 51u) mut_bpm = (int16_t)(40 + v * 200u / 127u);
        else mut_div = (int16_t)(v * 5u / 128u);
        /* Refresh the target phase following external tempo/clock edits. */
        if (mut_running) mut_reanchor(fm1_ms);
        dirty = D_ALL;
        return;
    }
    if (cc == 44u) {
        if (mut_machine && (!!mut_running != (v >= 64u)))
            mut_toggle_run(fm1_ms);
        return;
    }
    if (cc == 48u) {
        if ((uint32_t)mut_machine != (v >= 64u))
            mut_toggle_machine(fm1_ms);
        return;
    }
    if (cc == 45u || cc == 46u || cc == 47u || cc == 49u) {
        const uint32_t slot = cc - 45u;
        const uint8_t high = v >= 64u;
        if (high && !midi_trigger_high[slot]) {
            if (cc == 45u) {
                if (mut_machine) mut_step(fm1_ms);
                else mut_randomize_full(fm1_ms);
            } else if (cc == 46u) {
                mut_checkpoint(fm1_ms);
            } else if (cc == 47u) {
                mut_restore(fm1_ms);
            } else {
                mut_clear_capture(fm1_ms);
            }
        }
        midi_trigger_high[slot] = high;
        return;
    }
    if (cc == 1u)
        mod_wheel = (uint8_t)v;  /* Manual CHIP VOX vowel morph when SPEED=0 */
    if (cc >= 16u && cc <= 18u)
        *knob_field(cc - 16u) = (int16_t)(v * 1000u / 127u);
    if (cc == 19u)
        switch_engine((int16_t)(v * MUTANT_ENGINES / 128u));
    /* Stable direct model selection: MIDI CC27 value is the zero-based model
     * number (0..28).  Unlike CC19's scaled mapping, this does not shift when
     * new engines are appended to the instrument.  Ideal for OP-XY mapping. */
    if (cc == 27u && v < MUTANT_ENGINES)
        switch_engine((int16_t)v);
    if ((cc >= 16u && cc <= 19u) || cc == 27u)
        dirty |= FW_BIT(D_HEADER) | 0x1Eu;
    if (patch.engine >= MUTANT_LOFI_MODEL && cc >= 20u && cc <= 24u) {
        int16_t *field = cc == 20u ? &patch.fm_amt : cc == 21u ? &patch.timbre_amt :
                         cc == 22u ? &patch.morph_amt : cc == 23u ? &patch.decay : &patch.colour;
        *field = (int16_t)(cc <= 22u ? (int32_t)v * 200 / 127 - 100 : (int32_t)v * 1000 / 127);
        dirty |= FW_BIT(D_HEADER) | 0x1Eu;
    }
    if (patch.engine == MUTANT_ANIMAL_VOX_MODEL && (cc == 25u || cc == 26u)) {
        /* CC25 GROUP and CC26 TEMP / FM for ANIMAL VOX only. */
        int16_t *field = cc == 25u ? &patch.blend : &patch.spread;
        *field = (int16_t)(v * 100u / 127u);
        dirty |= FW_BIT(D_ROW0 + 2u) | FW_BIT(D_ROW0 + 3u);
    }
    if (patch.engine == MUTANT_HYBRID_MODEL && (cc == 25u || cc == 26u)) {
        /* Existing GATOR fields are reused only within CHIP VOX:
         * CC25 destination vowel (0..127), CC26 sweep speed (0..100). */
        int16_t *field = cc == 25u ? &patch.blend : &patch.spread;
        *field = (int16_t)(v * 100u / 127u);
        dirty |= FW_BIT(D_ROW0 + 2u) | FW_BIT(D_ROW0 + 3u);
    }
    if (cc == 120u || cc == 123u) {
        macro_all_notes_off();
        lo_all_off();
        vo_all_off();
        hy_all_off();
        an_all_off();
        av_all_off();
    }
}

static void handle_midi(void)
{
    fw_midi_t m;
    while (fw_midi_read(&m)) {
        const uint32_t kind = m.status & 0xF0u, ch = (m.status & 15u) + 1u;
        /* System realtime timing is channel-less and must be handled BEFORE
         * the MIDI receive channel filter. */
        if (m.status >= 0xF8u) {
            mut_clock_receive(m.status, fm1_ms);
            continue;
        }
        if (kind < 0x80u || kind == 0xF0u)
            continue;
        if (global.channel && (uint32_t)global.channel != ch)
            continue;
        if (kind == 0x90u && m.d2)
            note_on(m.d1, m.d2);
        if (kind == 0x80u || (kind == 0x90u && !m.d2))
            note_off(m.d1);
        if (kind == 0xB0u)
            handle_midi_cc(m.d1, m.d2);
        /* Program Change is a read-only recall of the exact named slot.
         * Do not wrap out-of-range program numbers or touch the flash bank.
         * Empty slots retain the current sound and running mutation. */
        if (kind == 0xC0u && m.d1 < PRESETS) {
            if (bank.used & (1u << m.d1)) {
                macro_all_notes_off();
                lo_all_off();
                vo_all_off();
                hy_all_off();
                an_all_off();
                av_all_off();
            }
            preset_select(m.d1);
        }
        if (kind == 0xD0u)
            aftertouch = m.d1;
        if (kind == 0xE0u)
            bend = (int16_t)(((int32_t)m.d2 << 7 | m.d1) - 8192);
    }
    macro_controller(mod_wheel, aftertouch, bend);
}

static void handle_knobs_main(const fw_input_t *in)
{
    uint32_t i;
    for (i = 0; i < 3u; i++) {
        const int32_t step = (patch.engine == MUTANT_LOFI_MODEL ||
                              patch.engine == MUTANT_HYBRID_MODEL ||
                              patch.engine == MUTANT_ANIMAL_MODEL ||
                              patch.engine == MUTANT_ANIMAL_VOX_MODEL) && i == 0u ? 250 : 10;
        const int32_t delta = step == 250 ? in->knob[FW_KNOB_1 + i] : knob_fast[FW_KNOB_1 + i];
        if (adjust(knob_field(i), delta, step, 0, 1000))
            dirty |= FW_BIT(D_ROW0 + i);
    }
    if (adjust(&patch.transpose, in->knob[FW_KNOB_4], 1, -24, 24))
        dirty |= FW_BIT(D_ROW0 + 3u);
    {
        int16_t next = patch.engine;
        adjust(&next, in->knob[FW_KNOB_SELECT], 1, 0, MUTANT_ENGINES - 1);
        adjust(&next, in->knob[FW_KNOB_ALGO], 8, 0, MUTANT_ENGINES - 1);
        switch_engine(next);
    }
}

static void handle_knobs_matrix(const fw_input_t *in)
{
    macro_route_t *r = &patch.route[route_sel];
    int16_t src = r->src, dst = r->dst;
    const uint32_t before = route_sel;
    route_sel = (uint32_t)clampi((int32_t)route_sel + in->knob[FW_KNOB_SELECT] + in->knob[FW_KNOB_ALGO], 0,
                                 MACRO_ROUTES - 1);
    if (route_sel != before) {
        dirty |= FW_BIT(D_ROW0 + before) | FW_BIT(D_ROW0 + route_sel);
        return;
    }
    if (adjust(&src, in->knob[FW_KNOB_1], 1, 0, SRC_COUNT - 1) | adjust(&dst, in->knob[FW_KNOB_2], 1, 0, DST_COUNT - 1) |
        adjust(&r->amount, knob_fast[FW_KNOB_3], 5, -100, 100) | adjust(&r->amount, in->knob[FW_KNOB_4], 1, -100, 100)) {
        r->src = (int8_t)src;
        r->dst = (int8_t)dst;
        dirty |= FW_BIT(D_ROW0 + route_sel);
    }
}

static void handle_knobs_name(const fw_input_t *in)
{
    static const char ALPHABET[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
    const int32_t length = (int32_t)str_len(ALPHABET);
    const int32_t cursor = in->knob[FW_KNOB_SELECT] +
                           in->knob[FW_KNOB_1];
    const int32_t delta = in->knob[FW_KNOB_ALGO] +
                          in->knob[FW_KNOB_2];
    if (cursor) {
        name_cursor = (uint8_t)clampi((int32_t)name_cursor + cursor,
                                      0, PATCH_NAME - 2);
        dirty = D_ALL;
    }
    if (delta) {
        int32_t k;
        char c = name_draft[name_cursor];
        for (k=0; k<length; ++k) if (ALPHABET[k] == c) break;
        if (k == length) k = 0;
        k = (k + delta % length + length) % length;
        name_draft[name_cursor] = ALPHABET[k];
        if (name_draft[name_cursor + 1] == 0 &&
            name_cursor + 1 < PATCH_NAME - 1)
            name_draft[name_cursor + 1] = 0;
        dirty = D_ALL;
    }
}

static void handle_knobs_save(const fw_input_t *in)
{
    const int32_t d = in->knob[FW_KNOB_SELECT] + in->knob[FW_KNOB_ALGO] + in->knob[FW_KNOB_1];
    if (!d)
        return;
    save_slot = (uint32_t)(((int32_t)save_slot + d) % (int32_t)PRESETS + (int32_t)PRESETS) % PRESETS;
    delete_armed = 0;
    name_staged = 0;
    dirty |= 0x0Eu;
}

static void handle_knobs_generic(const fw_input_t *in)
{
    const page_t *pg = &PAGE_DEF[page];
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        if (patch.engine == MUTANT_LOFI_MODEL && page == PAGE_LPG && i == 0u) {
            if (adjust(&patch.decay, in->knob[FW_KNOB_1], 334, 0, 1000))
                dirty |= FW_BIT(D_ROW0);
        } else if (adjust_param(&pg->knob[i], in, FW_KNOB_1 + i)) {
            dirty |= FW_BIT(D_ROW0 + i);
        }
    }
    if (adjust_param(&pg->enc[0], in, FW_KNOB_SELECT) | adjust_param(&pg->enc[1], in, FW_KNOB_ALGO))
        dirty |= FW_BIT(D_ENC);
}

static void handle_knobs(const fw_input_t *in)
{
    const int32_t p = in->knob[FW_KNOB_PRESET];
    knob_speed(in);
    if (p && page != PAGE_SAVE && page != PAGE_NAME) {
        preset_select((uint32_t)(((int32_t)bank.current + p) % (int32_t)PRESETS + (int32_t)PRESETS));
        clear_page();
        return;
    }
    if (page == PAGE_MAIN)
        handle_knobs_main(in);
    if (page == PAGE_MATRIX)
        handle_knobs_matrix(in);
    if (page == PAGE_SAVE)
        handle_knobs_save(in);
    if (page == PAGE_NAME)
        handle_knobs_name(in);
    if (page != PAGE_MAIN && page != PAGE_MATRIX &&
        page != PAGE_SAVE && page != PAGE_NAME)
        handle_knobs_generic(in);
    if (page == PAGE_DEVICE || page == PAGE_GLOBAL)
        device_settings_dirty = 1;
}

static void update_leds(const fw_input_t *in)
{
    static const uint8_t PAGE_LED[PAGES] = {FW_BTN_HOME, FW_BTN_SCL, FW_BTN_FX, FW_BTN_ENV, FW_BTN_LFO, FW_BTN_EDIT,
                                            FW_BTN_GLO, FW_BTN_SAVE, FW_BTN_SEQ, FW_BTN_GLO, FW_BTN_EDIT, FW_BTN_SEQ};
    uint32_t i;
    for (i = 0; i < PAGES; i++)
        fw_led_button(PAGE_LED[i], i == page);
    fw_led_button(FW_BTN_GLO, mut_machine || page == PAGE_GLOBAL);
    fw_led_button(FW_BTN_PLAY, mut_running);
    fw_led_button(FW_BTN_REC, mut_have_capture);
    fw_led_button_background((uint32_t)button_glow);
    if (in->held & FW_BIT(FW_BTN_HOME)) {
        fw_leds_keys(FW_BIT(patch.engine));
        return;
    }
    fw_leds_keys(key_held);
}

static void app_init(void)
{
    bank_load();
    global = bank.global;
    mutant_device_load();  /* optional slot 1 overrides legacy channel */
    preset_select(bank.current);
    if (patch.engine < MUTANT_LOFI_MODEL)
        last_plaits_engine = patch.engine;
    macro_init();
    lo_all_off();
    vo_all_off();
    hy_all_off();
    an_all_off();
    av_all_off();
}

static void app_frame(const fw_input_t *in)
{
    const uint32_t prev_engine = (uint32_t)patch.engine;
    frame_count++;
    global.volume = (int16_t)(in->master * in->master >> 12);
    handle_buttons(in);
    handle_knobs(in);
    if ((uint32_t)patch.engine != prev_engine) {
        /* Switching synth families silences the old engine before further MIDI events. */
        macro_all_notes_off();
        lo_all_off();
        vo_all_off();
        hy_all_off();
        an_all_off();
        av_all_off();
        dirty = D_ALL;
    }
    handle_keys(in);
    handle_midi();
    mut_motion_tick(in->ms);
    macro_monitor(&mon);
    if (patch.engine >= MUTANT_LOFI_MODEL) {
        memset(&mon, 0, sizeof mon);
        mon.engine = patch.engine;
        mon.note10 = (int16_t)(patch.engine == MUTANT_VOICE_MODEL ? vo_current_note10() :
                               patch.engine >= MUTANT_ANIMAL_MODEL ? av_note10() : lo_current_note10());
        mon.gate = (uint8_t)(patch.engine == MUTANT_VOICE_MODEL ? vo_current_gate() :
                              patch.engine >= MUTANT_ANIMAL_MODEL ? av_gate() : lo_current_gate());
    }
    if ((uint32_t)patch.engine != prev_engine)
        dirty |= FW_BIT(D_STATUS);
    if (flash_msg && (int32_t)(in->ms - flash_msg_until) > 0) {
        flash_msg = 0;
        dirty |= FW_BIT(D_STATUS);
    }
    if ((frame_count & 31u) == 0u || edited() != shown_edited) {
        shown_edited = edited();
        dirty |= FW_BIT(D_STATUS);
    }
    track_modulation();
    update_leds(in);
    draw();
}

static void app_audio(int32_t *lr, uint32_t frames)
{
    uint32_t i;
    if (fw_stats.cpu_q8 > CPU_GUARD_Q8) {
        memset(lr, 0, frames * 2u * sizeof *lr);
        overloads++;
        return;
    }
    if (patch.engine == MUTANT_LOFI_MODEL)
        lo_render(&patch, &global, bend, lr, frames);
    else if (patch.engine == MUTANT_HYBRID_MODEL)
        hy_render(&patch, &global, bend, mod_wheel, lr, frames);
    else if (patch.engine == MUTANT_VOICE_MODEL)
        vo_render(&patch, &global, bend, lr, frames);
    else if (patch.engine == MUTANT_ANIMAL_MODEL)
        an_render(&patch, &global, bend, lr, frames);
    else if (patch.engine == MUTANT_ANIMAL_VOX_MODEL)
        av_render(&patch, &global, bend, lr, frames);
    else
        macro_render(&patch, &global, lr, frames);
    if (scope_ready)
        return;
    for (i = 0; i < SCOPE_N && i < frames; i++)
        scope[i] = (int16_t)clampi(lr[2u * i], -32768, 32767);
    scope_ready = 1;
}
