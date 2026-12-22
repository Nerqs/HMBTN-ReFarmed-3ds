/* Random names (randomnames): on the game's naming screen, Select fills in a name picked at random
 * for what is being named (the farmer, the farm, the dog, the horse, the baby, the other animals);
 * pressed again, another. The name can still be changed letter by letter before it is accepted.
 *
 * The naming screen is the main program's (80023100 sets it up; 80023130, 80023170 and 800231AC
 * open it with a0 = where the name goes, kept at gp+236; 800231E8 runs it each frame and 80023DBC
 * reads the buttons). The name is written straight into its place: 9 halfwords, the game's glyphs
 * (A-Z 0.., a-z 0x20.., 0-9 0x40.., space 0FFD), FFFF after the last; 8 letters at most. gp+208 is
 * the screen's state (1 typing, 2 "is this right?", 3 / 4 left), gp+218 how many letters, gp+220
 * set once a letter is typed (the name can't be accepted without it). Select is not one of the
 * screen's buttons (Circle rubs out, Cross types, L / R the other letters, Start is done).
 *
 * What is named: the farmer (80071A00), the farm (80070D18) and the dog (800759E8) at the start;
 * the rest goes through a buffer of its own and is told apart by who opened the screen: the
 * farm's event routine (GF_FARM 800E729C, its s0 the kind: 0 the horse, copied to 80075AD8; 4 the
 * baby, to 8007AFBC; the others animals) or anything else (the ranch and the poultry farm: animals).
 *
 * The lists are the built-in ones of the game's language (languages[], English for one without
 * its own), or those of names.txt next to the exe
 * (one name per line under [farmer], [farm], [dog], [horse], [baby], [animal]; a list missing
 * there keeps the built-in one). Online both sides must pick the same, so names.txt is not read
 * then. The pick comes from the game's own random seed (gp+28, read, never moved) and how many
 * names were picked, so a recording picks the same again.
 *
 * Typing by touch (names_touch; the 3DS's bottom screen, 3ds/ui_keys.c): each key is done by the
 * screen's own routine. The cursor (gp+226: the row * 14 + the column; gp+228 the page) is put on
 * the letter and Cross pressed, or Circle, Start or Select, when the routine is about to read the
 * buttons and the player pressed none: its sounds, its 8 letters and what it accepts are the game's.
 * The accented letters its page hasn't are written as it writes one (80023F80).
 *
 * The birthday of a new game (80023030 opens it, a0 the farmer's: +2 the season, +4 the day from 0;
 * 80023060 runs it each frame): gp+196 the state (1 the season, 2 the day, 3 "is this right?", 4 / 5
 * left), gp+198 the cursor, gp+200 the question's. 800236EC takes the season and goes on to the day,
 * 80023710 takes the day, 80023774 goes back to the season. It takes any day.
 *
 * With the keys on another screen (g_names_below) neither draws anything on this one (names_unseen),
 * and its window at the bottom keeps the question that was asked in place of the help on the buttons.
 * That window is not closed and opened again: the button that ends the question leaves it as it is
 * (names_hold), the screen's own closings are left out (names_stays) and the next text ("is this
 * right?", the question again after a no, the title's next question) takes its place at once
 * (change_text), read from the disc a sector a frame meanwhile. */
#include "psx.h"
#include "psx_recomp.h"
#include "text_pt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAME_STATE 0x8005E344u      /* gp+208, halfword: 1 typing */
#define NAME_LEN   0x8005E34Eu      /* gp+218, halfword */
#define NAME_TYPED 0x8005E350u      /* gp+220, word */
#define NAME_DEST  0x8005E360u      /* gp+236 */
#define GAME_SEED  0x8005E290u      /* gp+28: rand()'s seed (80012A34) */
#define PAD_STATE  0x8005E3A8u      /* -> the pad: +0 held, +8 newly pressed */
#define PAD_SELECT 0x0100u
#define SOUND      0x8001FABCu      /* a sound effect (0: a letter typed) */
#define NAME_YES   0x8005E354u      /* gp+224, halfword: the question's cursor, 0 yes */
#define NAME_AT    0x8005E356u      /* gp+226, halfword */
#define NAME_PAGE  0x8005E358u      /* gp+228, halfword */
#define TEXT_STATE 0x8005E5B4u      /* gp+832: 2 or 5 the window is there and minds the buttons (800226B0) */
#define PAD_CROSS  0x0040u
#define PAD_CIRCLE 0x0020u
#define PAD_START  0x0800u
#define AT_SPACE   27               /* 80023F5C */
#define NAME_SIGN_PAGE 0x800559D4u  /* 800245C8: rows of 10 halfwords; 10, 10 and 8 are on the page */
#define DATE_STATE 0x8005E338u      /* gp+196, halfword */
#define DATE_AT    0x8005E33Au      /* gp+198, halfword */
#define DATE_YES   0x8005E33Cu      /* gp+200, halfword: the question's cursor, 0 yes */
#define DATE_DEST  0x8005E340u      /* gp+204 */
#define DATE_SEASON_TAKEN 0x800236ECu
#define DATE_BACK  0x80023774u
#define TEXT_ID    0x8005E5A8u      /* gp+820: the text in the window ... */
#define TEXT_BANK  0x8005E5ACu      /* gp+824: ... and its bank */
#define HELP_NAMES 936              /* bank 3: "Directional Buttons: Move cursor ..." */
#define HELP_DATE  937
#define TYPING 1
#define ASKING 2
#define NAME_MAX 8
#define NAME_SLOTS 9

#define FARMER_NAME 0x80071A00u
#define FARM_NAME   0x80070D18u
#define DOG_NAME    0x800759E8u
#define EVENT_NAMING 0x800E729Cu    /* GF_FARM: the event's naming, its s0 the kind */
#define EVENT_NAMING_END 0x800E7494u
#define KIND_HORSE 0
#define KIND_BABY  4

enum { FARMER, FARM, DOG, HORSE, BABY, ANIMAL, LISTS };
static const char *const list_names[LISTS] = { "farmer", "farm", "dog", "horse", "baby", "animal" };

/* the built-in lists: at most 8 letters (an accented letter is one) */
#define END NULL
static const char *const pt_lists[LISTS][40] = {
    { "Ana", "Bruno", "Caio", "Duda", "Enzo", "Gabi", "Heitor", "Iara", "João", "Júlia", "Kauã", "Lara",
      "Luna", "Malu", "Miguel", "Nina", "Otávio", "Pedro", "Rafa", "Sofia", "Théo", "Yuri", "Zeca",
      "Bento", "Cecília", "Davi", "Lívia", "Maitê", "Tomás", "Benício", END },
    { "Aurora", "Girassol", "Ipê", "Jatobá", "Bonança", "Alvorada", "Harmonia", "Sabiá", "Cerrado",
      "Orvalho", "Pomar", "Colina", "Raízes", "Trevo", "Serena", "Boa Vida", "Lua Nova", "Cantinho",
      "Recanto", "Paraíso", "Ventura", "Alegria", "Jardim", "Vale Sol", END },
    { "Pipoca", "Totó", "Bidu", "Rex", "Thor", "Pingo", "Bolinha", "Paçoca", "Biscoito", "Fumaça",
      "Pretinha", "Caramelo", "Faísca", "Mel", "Banzé", "Tobias", "Zeus", "Pituco", "Fred", "Nescau",
      "Costela", "Pandora", "Brigite", "Feijão", END },
    { "Trovão", "Pégaso", "Ventania", "Corisco", "Estrela", "Sereno", "Alazão", "Tufão", "Cometa",
      "Galope", "Baio", "Furacão", "Pampa", "Ouro", "Brisa", "Zorro", "Diamante", "Raio", "Fogo",
      "Tornado", END },
    { "Ana", "Theo", "Alice", "Gael", "Helena", "Bento", "Laura", "Davi", "Clara", "Noah", "Maria",
      "Lucas", "Isis", "Levi", "Lis", "Ravi", "Aurora", "Joaquim", "Liz", "Arthur", END },
    { "Mimosa", "Malhada", "Estrela", "Flor", "Branca", "Neve", "Algodão", "Fofinha", "Pintada",
      "Cocó", "Penélope", "Gigi", "Dondoca", "Mococa", "Bolota", "Docinho", "Quindim", "Cocada",
      "Pamonha", "Canjica", "Nuvem", "Lulu", "Violeta", "Bela", "Jujuba", "Mariola", "Pitanga",
      "Amora", "Cacau", "Manteiga", END },
};
static const char *const en_lists[LISTS][40] = {
    { "Alex", "Sam", "Jamie", "Riley", "Casey", "Morgan", "Taylor", "Jordan", "Avery", "Quinn",
      "Charlie", "Robin", "Skyler", "Emery", "Rowan", "Harper", "Finley", "Sage", "Ellis", "Parker",
      "Logan", "Max", "Lily", "Oliver", "Emma", "Noah", "Mia", "Leo", "Ruby", "Theo", END },
    { "Sunny", "Meadow", "Willow", "Clover", "Maple", "Bluebell", "Harvest", "Oakhill", "Cedar",
      "Hollow", "Brook", "Daisy", "Juniper", "Golden", "Pine", "Hilltop", "Rosebud", "Ivy",
      "Riverbed", "Thistle", END },
    { "Buddy", "Max", "Biscuit", "Rusty", "Scout", "Pepper", "Bandit", "Cookie", "Duke", "Lucky",
      "Shadow", "Toby", "Rocky", "Peanut", "Ziggy", "Bingo", "Bear", "Waffles", "Sparky", "Patch", END },
    { "Thunder", "Comet", "Storm", "Spirit", "Blaze", "Maverick", "Dusty", "Apollo", "Chestnut",
      "Flash", "Rocket", "Bolt", "Majesty", "Pegasus", "Copper", "Ranger", "Tornado", "Midnight", END },
    { "Lily", "Leo", "Ella", "Finn", "Rose", "Jack", "Ivy", "Owen", "Grace", "Eli", "Hazel", "Milo",
      "Nora", "Theo", "Lucy", "Sam", "Ada", "Ben", "Iris", "Jude", END },
    { "Daisy", "Bessie", "Clover", "Molly", "Snowball", "Cotton", "Fluffy", "Nugget", "Henny",
      "Peaches", "Honey", "Muffin", "Pudding", "Marble", "Dotty", "Rosie", "Mabel", "Penny", "Cocoa",
      "Sprout", "Tilly", "Oreo", "Lulu", "Pickles", "Bubbles", END },
};
static const char *const id_lists[LISTS][40] = {
    { "Adi", "Ayu", "Budi", "Dewi", "Eka", "Fajar", "Gita", "Hana", "Indra", "Joko", "Kartika",
      "Lestari", "Made", "Nanda", "Putri", "Rizki", "Sari", "Tono", "Wulan", "Yudi", "Bayu", "Citra",
      "Dimas", "Rina", END },
    { "Melati", "Mawar", "Kenanga", "Cempaka", "Makmur", "Lestari", "Subur", "Damai", "Bahagia",
      "Harapan", "Sentosa", "Asri", "Permai", "Indah", "Bukit", "Sawah", "Pelangi", "Mentari", END },
    { "Bleki", "Molly", "Brownie", "Kopi", "Coklat", "Bobo", "Choco", "Belang", "Gembul", "Kiki",
      "Jojo", "Bruno", "Snowy", "Momo", "Tofu", "Cimol", "Bakso", "Lucky", END },
    { "Kilat", "Petir", "Guntur", "Bintang", "Angin", "Badai", "Garuda", "Satria", "Perkasa", "Jaya",
      "Raja", "Rajawali", "Bara", "Elang", "Topan", "Sakti", "Wira", END },
    { "Aditya", "Bunga", "Cahya", "Dian", "Elok", "Galih", "Intan", "Kirana", "Laras", "Nadia",
      "Raka", "Salsa", "Tirta", "Wisnu", "Zahra", END },
    { "Mimi", "Susu", "Putih", "Belang", "Manis", "Gendut", "Mochi", "Kapas", "Bunga", "Melon",
      "Ciko", "Jeli", "Lala", "Nini", "Pipi", "Tutul", "Cici", "Ndut", "Gula", "Kacang", END },
};

/* the lists of each language of the game (GAME_LANG_CODE); one not here gets the English ones.
 * A new language: its lists above and a line here (letters its font hasn't are left out by
 * glyphs(): such a name is skipped) */
static const struct { const char *code; const char *const (*lists)[40]; } languages[] = {
    { "en", en_lists },
    { "pt", pt_lists },
    { "id", id_lists },
};

/* names.txt's lists (UTF-8, one name a line), read the first time */
#define FILE_NAMES 200
static char *file_text;
static const char *file_lists[LISTS][FILE_NAMES + 1];
static int file_read;

static void read_names_file(void) {
    file_read = 1;
    char path[1100];
    snprintf(path, sizeof path, "%snames.txt", exe_dir_path());
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 1 << 20 || !(file_text = calloc((size_t)n + 1, 1))) { fclose(f); return; }
    if (fread(file_text, 1, (size_t)n, f) != (size_t)n) LOGE("names: short read of %s", path);
    fclose(f);
    int list = -1, count[LISTS] = { 0 }, total = 0;
    for (char *line = file_text, *next; line && *line; line = next) {
        next = strpbrk(line, "\r\n");
        if (next) { *next++ = 0; next += strspn(next, "\r\n"); }
        if ((uint8_t)line[0] == 0xEF && (uint8_t)line[1] == 0xBB && (uint8_t)line[2] == 0xBF) line += 3;
        line += strspn(line, " \t");
        char *e = line + strlen(line);
        while (e > line && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        if (!*line || *line == '#') continue;
        if (*line == '[') {
            list = -1;
            for (int k = 0; k < LISTS; k++)
                if (!strncmp(line + 1, list_names[k], strlen(list_names[k])) && line[1 + strlen(list_names[k])] == ']') list = k;
            continue;
        }
        if (list >= 0 && count[list] < FILE_NAMES) { file_lists[list][count[list]++] = line; total++; }
    }
    LOGI("names: %d names read from %s", total, path);
}

static const char *const *names_of(int list) {
    if (!netplay_active()) {
        if (!file_read) read_names_file();
        if (file_lists[list][0]) return file_lists[list];
    }
    for (unsigned k = 0; k < sizeof languages / sizeof *languages; k++)
        if (!strcmp(GAME_LANG_CODE, languages[k].code)) return languages[k].lists[list];
    return en_lists[list];
}

/* a name in the game's glyphs; how many (0 if it has a letter the font hasn't) */
static int glyphs(const char *s, uint16_t out[NAME_MAX]) {
    int n = 0;
    for (; *s && n < NAME_MAX; s++) {
        char ch = *s;
        int g = GAME_PT || g_game_lang == 5 ? pt_glyph(&s) : -1;
        if (g >= 0) out[n++] = (uint16_t)g;
        else if (ch >= 'A' && ch <= 'Z') out[n++] = (uint16_t)(ch - 'A');
        else if (ch >= 'a' && ch <= 'z') out[n++] = (uint16_t)(0x20 + ch - 'a');
        else if (ch >= '0' && ch <= '9') out[n++] = (uint16_t)(0x40 + ch - '0');
        else if (ch == ' ') out[n++] = 0x0FFD;
        else return 0;
    }
    while (n > 0 && out[n - 1] == 0x0FFD) n--;
    return n;
}

static int opener_kind = ANIMAL;
static uint32_t picks;
static uint32_t asked_text, asked_bank;     /* the window's text as the screen was opened */
int g_names_below;

/* the screen is opened (80023130, 80023170, 800231AC; entry, ra the caller's, s0 still its) */
void names_open(CPU *c) {
    uint32_t ra = c->r[31];
    if (ra >= EVENT_NAMING && ra < EVENT_NAMING_END)
        opener_kind = (int16_t)c->r[16] == KIND_HORSE ? HORSE : (int16_t)c->r[16] == KIND_BABY ? BABY : ANIMAL;
    else opener_kind = ANIMAL;
    asked_text = MEM_R32(TEXT_ID);
    asked_bank = MEM_R32(TEXT_BANK);
}

static int what_is_named(uint32_t dest) {
    if (dest == FARMER_NAME) return FARMER;
    if (dest == FARM_NAME) return FARM;
    if (dest == DOG_NAME) return DOG;
    return opener_kind;
}

/* ------------------------------------------------------------------ the window that stays */
#define WINDOW     0x8006C904u      /* the window: 0 none, 4 open, 5 closing */
#define TEXT_FILE  0x8006C910u      /* the text's file: the portrait (-1 none), its picture, and the words at +6144 */
#define TEXT_SIZE  8192u
#define TEXT_WORDS 0x8005E5B0u      /* gp+828 */
#define TEXT_MINDS 0x8005E2BCu      /* gp+72: the text minds the buttons */
#define TEXT_ARROW 0x8005E334u      /* gp+192: ... and shows the arrow */
#define TEXT_WAS   0x8005E44Eu      /* gp+474, halfword: 2 all said, waiting for the button */
#define TEXT_IS    0x8005E446u      /* gp+466, halfword */
#define SAID 2
#define PRINTER    0x8005E444u      /* gp+464 .. gp+583: where the printer is in the text */
#define PRINTER_SIZE 120u
#define TEXT_BANKS 0x8005597Cu      /* (22908) halfwords: the file of each bank ... */
#define FILE_PLACE 0x80048B40u      /* ... and where it begins, 40 bytes a file */
#define A_FILE_LBA 0x8005E430u
#define OPEN 4
#define NEW_GAME 3                  /* the bank of the title's questions and of these */
#define ASK_NAME 919
#define ASK_DOG  931
#define ASK_FARM 932
#define ASK_DATE 933
#define RIGHT_NAME 934
#define RIGHT_DATE 935

static bool asks(uint32_t bank, uint32_t id) {      /* the questions a naming follows */
    return bank == NEW_GAME ? id == ASK_NAME || (id >= ASK_DOG && id <= ASK_DATE)
         : bank == 2 && (id == 115 || id == 86);    /* the ranch's and the poultry farm's */
}

/* an event's: its script (runtime/giftback.c) goes from the text (2) to a naming (33, or 81 13 2),
 * maybe with something appearing (49) in between */
static bool script_names(void) {
    uint32_t base = MEM_R32(0x801291B0u), at = MEM_R32(0x801291B4u);
    if ((base >> 21) != 0x400u || (at >> 21) != 0x400u || at < base || MEM_R8(at) != 2) return false;
    for (int k = 0; k < 4; k++) {
        uint32_t to = MEM_R8(at + 1);
        at = to == 0xFF ? at + 16 : base + to * 16;
        if ((at >> 21) != 0x400u) return false;
        int what = MEM_R8(at);
        if (what == 33) return true;
        if (what == 81) return MEM_R16(at + 4) == 13 && MEM_R16(at + 6) == 2;
        if (what != 49) return false;
    }
    return false;
}

static bool held;
/* the text's frame begins (80022B98, entry): the button ends the question of a naming */
void names_hold(CPU *c) {
    (void)c;
    held = false;
    if (!g_names_below || g_view2_run || MEM_R16(TEXT_IS) != SAID || MEM_R16(TEXT_WAS) != SAID || !MEM_R32(TEXT_MINDS)) return;
    if (!(MEM_R32(MEM_R32(PAD_STATE) + 8u) & (PAD_CROSS | PAD_CIRCLE))) return;
    uint32_t bank = MEM_R32(TEXT_BANK);
    if (!asks(bank, MEM_R32(TEXT_ID)) && !(bank == 1 && script_names())) return;
    MEM_W32(TEXT_MINDS, 0);
    MEM_W32(TEXT_ARROW, 0);
    held = true;
}
void names_held(void) {             /* ... and ends (80022D44): "closed", to who asked it */
    if (held) MEM_W32(TEXT_STATE, 2);
    held = false;
}

/* the texts to come, a sector a frame */
static struct { uint32_t bank, id, have; uint8_t file[TEXT_SIZE]; } next[6];
static unsigned next_slot;

static int slot_of(uint32_t bank, uint32_t id) {
    for (unsigned k = 0; k < sizeof next / sizeof *next; k++)
        if (next[k].id == id && next[k].bank == bank) return (int)k;
    unsigned k = next_slot++ % (sizeof next / sizeof *next);
    next[k].bank = bank;
    next[k].id = id;
    next[k].have = 0;
    return (int)k;
}
static bool read_more(int k) {
    uint8_t raw[2352];
    if (next[k].bank > 4 || next[k].have >= TEXT_SIZE) return false;
    uint32_t file = MEM_R16(TEXT_BANKS + next[k].bank * 2u);
    uint32_t at = MEM_R32(FILE_PLACE + file * 40u) + next[k].id * TEXT_SIZE + next[k].have;
    if (!cdrom_read_sector_raw(MEM_R32(A_FILE_LBA) + at / 2048u, raw)) return false;
    memcpy(next[k].file + next[k].have, raw + 24, 2048);
    next[k].have += 2048;
    return true;
}
static void read_ahead(bool date) {
    static const uint16_t after_name[] = { RIGHT_NAME, ASK_DATE, ASK_DOG }, after_date[] = { RIGHT_DATE, ASK_FARM, ASK_NAME };
    if (!g_names_below) return;
    bool title = MEM_R32(TEXT_BANK) == NEW_GAME;
    for (int i = 0; i < (title ? 3 : 1); i++)
        if (read_more(slot_of(NEW_GAME, (date ? after_date : after_name)[i]))) return;
}

/* the question as it was, all said, for after a no */
static struct { uint32_t bank, id; uint8_t file[TEXT_SIZE], printer[PRINTER_SIZE]; } question;

/* another text in the open window: what 80022A84 and 80022B74 do once it is read and the window is open */
static bool change_text(CPU *c, uint32_t bank, uint32_t id) {
    uint32_t was = MEM_R32(TEXT_ID);
    if (was != RIGHT_NAME && was != RIGHT_DATE && MEM_R16(TEXT_IS) == SAID) {
        question.bank = MEM_R32(TEXT_BANK);
        question.id = was;
        for (uint32_t k = 0; k < TEXT_SIZE; k++) question.file[k] = MEM_R8(TEXT_FILE + k);
        for (uint32_t k = 0; k < PRINTER_SIZE; k++) question.printer[k] = MEM_R8(PRINTER + k);
    }
    bool again = bank == question.bank && id == question.id;
    int s = 0;
    if (!again) {
        s = slot_of(bank, id);
        while (next[s].have < TEXT_SIZE) if (!read_more(s)) return false;
    }
    const uint8_t *file = again ? question.file : next[s].file;
    for (uint32_t k = 0; k < TEXT_SIZE; k++) MEM_W8(TEXT_FILE + k, file[k]);
    MEM_W32(TEXT_BANK, bank);
    MEM_W32(TEXT_ID, id);
    MEM_W32(TEXT_WORDS, TEXT_FILE + 6144u);
    if (!again) between_call(c, 0x80022FE0u, TEXT_FILE, 0);         /* the portrait */
    between_call(c, 0x800179E8u, 0, 0);                             /* from the first letter */
    between_call(c, 0x80022008u, 0, 0);
    if (again) for (uint32_t k = 0; k < PRINTER_SIZE; k++) MEM_W8(PRINTER + k, question.printer[k]);
    MEM_W32(TEXT_STATE, again ? 5 : 14);
    return true;
}

/* the window is told to close (80022738, entry): true, it stays, as another text comes at once */
int names_stays(uint32_t ra) {
    if (!names_unseen(ra) || g_view2_run || MEM_R8(WINDOW) != OPEN) return 0;
    if (ra == 0x80023EC4u || ra == 0x80024088u)     /* the naming left, or done: the title asks on, but after the dog's */
        return MEM_R32(TEXT_BANK) == NEW_GAME && (what_is_named(MEM_R32(NAME_DEST)) <= FARM
            || (ra == 0x80023EC4u && MEM_R32(NAME_DEST) == DOG_NAME));
    return 1;
}

/* a text is asked for (8002261C, entry) */
void names_text(CPU *c) {
    static const uint16_t questions[LISTS] = { [FARMER] = ASK_NAME, [FARM] = ASK_FARM, [DOG] = ASK_DOG };
    if (!g_names_below || g_view2_run) return;
    bool stays = MEM_R8(WINDOW) == OPEN && MEM_R32(TEXT_ID);
    if (!names_unseen(c->r[31])) {                  /* the title's next question */
        uint32_t was = MEM_R32(TEXT_ID);
        if (stays && MEM_R32(TEXT_BANK) == NEW_GAME && c->r[4] == NEW_GAME && c->r[5] != was && asks(NEW_GAME, c->r[5])
            && (asks(NEW_GAME, was) || was == RIGHT_NAME || was == RIGHT_DATE)
            && change_text(c, NEW_GAME, c->r[5])) {
            MEM_W32(TEXT_MINDS, 1);
            MEM_W32(TEXT_ARROW, 1);
            MEM_W32(TEXT_STATE, 14);
        }
        return;
    }
    if (c->r[5] == HELP_DATE) c->r[5] = ASK_DATE;
    else if (c->r[5] == HELP_NAMES) {
        int q = questions[what_is_named(MEM_R32(NAME_DEST))];
        if (q) c->r[5] = (uint32_t)q;
        else if (asked_text) { c->r[4] = asked_bank; c->r[5] = asked_text; }
        if (MEM_R16(NAME_STATE) != TYPING) return;  /* (asked for every frame, also below the other) */
    }
    if (stays && (c->r[4] != MEM_R32(TEXT_BANK) || c->r[5] != MEM_R32(TEXT_ID))) change_text(c, c->r[4], c->r[5]);
}

static void play_sound(CPU *c, uint32_t id) {
    uint32_t regs[32], hi = c->hi, lo = c->lo;
    memcpy(regs, c->r, sizeof regs);
    c->r[29] = regs[29] - 0x80;
    c->r[4] = id;
    call_addr(c, SOUND);
    memcpy(c->r, regs, sizeof regs);
    c->hi = hi;
    c->lo = lo;
}

/* ------------------------------------------------------------------ the touched keys */
static uint16_t keys[8];
static unsigned n_keys;
enum { NAMES, DATE };
static uint64_t seen_at[2];             /* the last frame each screen ran: gp+208 and gp+196 may be left over */
static bool ever_seen[2];

static bool there(int s) { return ever_seen[s] && frame_count() - seen_at[s] < 15; }       /* (a state loaded: another frame) */

int names_shown(uint16_t name[9], int *what) {
    int st = MEM_R16(NAME_STATE);
    uint32_t dest = MEM_R32(NAME_DEST);
    if (!there(NAMES) || (st != TYPING && st != ASKING) || (dest & 0x1FFFFFu) > 0x1FFFF0u) return 0;
    for (int k = 0; k < NAME_SLOTS; k++) name[k] = MEM_R16(dest + 2u * k);
    *what = what_is_named(dest);
    return st;
}

void names_touch(int key) { if (n_keys < sizeof keys / sizeof *keys) keys[n_keys++] = (uint16_t)key; }

int names_letter(const char *s) {       /* one letter of UTF-8, as the game has it; -1: it hasn't */
    uint16_t g[NAME_MAX];
    return glyphs(s, g) == 1 ? g[0] : -1;
}

int names_sign(int i) { return MEM_R16(NAME_SIGN_PAGE + 2u * (uint32_t)i); }

int names_date(int *season, int *day) {
    int st = MEM_R16(DATE_STATE);
    uint32_t dest = MEM_R32(DATE_DEST);
    if (!there(DATE) || st < 1 || st > 3 || (dest & 0x1FFFFFu) > 0x1FFFF0u) return 0;
    *season = (st == 1 ? MEM_R16(DATE_AT) : MEM_R16(dest + 2)) & 3;
    *day = st == 1 ? -1 : st == 2 ? MEM_R16(DATE_AT) : MEM_R16(dest + 4);
    return st;
}

bool names_yes(bool date) { return !MEM_R16(date ? DATE_YES : NAME_YES); }
bool names_minding(void) { uint32_t t = MEM_R32(TEXT_STATE); return t == 2 || t == 5; }

/* where the screen's first page has a glyph (80024578), or -1 */
static int place_of(int g) {
    if (g >= 0 && g < 26) return g / 5 * 14 + g % 5;
    if (g >= 0x20 && g < 0x20 + 26) return (g - 0x20) / 5 * 14 + 5 + (g - 0x20) % 5;
    if (g >= 0x40 && g < 0x4A) return (g - 0x40) / 3 * 14 + 10 + (g - 0x40) % 3;
    return g == NAME_SPACE ? AT_SPACE : -1;
}

/* the screen's routine begins: the next key as buttons; -1 none now */
static int next_key(int s) {
    if (!there(s)) n_keys = 0;          /* (touched before another screen) */
    seen_at[s] = frame_count();
    ever_seen[s] = true;
    read_ahead(s == DATE);
    if (!n_keys) return -1;
    if (!names_minding() || MEM_R32(MEM_R32(PAD_STATE) + 8u)) return -1;      /* not yet, or the player's own first */
    int key = keys[0];
    memmove(keys, keys + 1, --n_keys * sizeof *keys);
    return key;
}
static void press(uint32_t button) { MEM_W32(MEM_R32(PAD_STATE) + 8u, button); }

static void type_key(CPU *c, int key) {
    int at = place_of(key), page = 0;
    for (int i = 0; at < 0 && i < NAME_SIGNS; i++)
        if (names_sign(i) == key) { at = i / 10 * 14 + i % 10; page = 1; }
    uint32_t len = MEM_R16(NAME_LEN), dest = MEM_R32(NAME_DEST);
    if (key == NAME_ERASE) {            /* (with nothing to rub out Circle would leave the screen) */
        if (len) press(PAD_CIRCLE); else play_sound(c, 2);
    } else if (key == NAME_DONE) press(PAD_START);
    else if (key == NAME_SUGGEST) press(PAD_SELECT);
    else if (at >= 0) {
        MEM_W16(NAME_AT, (uint16_t)at);
        MEM_W16(NAME_PAGE, (uint16_t)page);
        press(PAD_CROSS);
    } else if (key < 0x60 && (dest & 0x1FFFFFu) <= 0x1FFFF0u) {
        if (len < NAME_MAX) {
            MEM_W16(dest + 2u * len, (uint16_t)key);
            MEM_W16(NAME_LEN, (uint16_t)(len + 1));
            MEM_W32(NAME_TYPED, 1);
        }
        play_sound(c, 0);               /* (also when it is full, as 80023F50) */
    }
}

/* the two answers are side by side on the other screen, one over the other here */
static void sideways(void) {
    uint32_t pad = MEM_R32(PAD_STATE);
    if (g_names_below && (MEM_R32(pad) & 0xA000u)) MEM_W32(pad, 0x1000u);
}

/* "is this right?" reads the buttons (80024030, entry) */
void names_question(CPU *c) {
    (void)c;
    if (g_view2_run || MEM_R16(NAME_STATE) != ASKING) return;
    int key = next_key(NAMES);
    sideways();
    if (key == NAME_OK) { MEM_W16(NAME_YES, 0); press(PAD_CROSS); }
    else if (key == NAME_AGAIN) press(PAD_CIRCLE);
}

/* the birthday's question (80023910, entry) */
void names_date_question(CPU *c) {
    (void)c;
    if (g_view2_run || MEM_R16(DATE_STATE) != 3) return;
    int key = next_key(DATE);
    sideways();
    if (key == NAME_OK) { MEM_W16(DATE_YES, 0); press(PAD_CROSS); }
    else if (key == NAME_AGAIN) press(PAD_CIRCLE);
}

/* the birthday's season and day (80023600, entry). Both are on the other screen at once: a season
 * touched is taken, also from the day (which stays), and a day takes the season marked */
void names_date_buttons(CPU *c) {
    int st = MEM_R16(DATE_STATE);
    if (g_view2_run || (st != 1 && st != 2)) return;
    int key = next_key(DATE), at = MEM_R16(DATE_AT);
    if (key == NAME_DONE) {
        if (st == 2) press(PAD_CROSS); else play_sound(c, 2);
    } else if (key >= NAME_SEASON && key < NAME_SEASON + 4) {
        if (st == 2) between_call(c, DATE_BACK, 0, 0);
        MEM_W16(DATE_AT, (uint16_t)(key - NAME_SEASON));
        between_call(c, DATE_SEASON_TAKEN, 0, 0);
        if (st == 2) MEM_W16(DATE_AT, (uint16_t)at);
        play_sound(c, 0);
    } else if (key >= NAME_DAY && key < NAME_DAY + 30) {
        if (st == 1) between_call(c, DATE_SEASON_TAKEN, 0, 0);
        MEM_W16(DATE_AT, (uint16_t)(key - NAME_DAY));
        play_sound(c, 5);
    }
}

/* the screen reads the buttons (80023DBC, entry) */
void names_buttons(CPU *c) {
    if (g_view2_run || MEM_R16(NAME_STATE) != TYPING) return;
    int key = next_key(NAMES);
    if (key >= 0) type_key(c, key);
    if (!g_cfg.randomnames) return;
    if (!(MEM_R32(MEM_R32(PAD_STATE) + 8u) & PAD_SELECT)) return;
    uint32_t dest = MEM_R32(NAME_DEST);
    if ((dest & 0x1FFFFFu) > 0x1FFFF0u) return;
    int list = what_is_named(dest);
    const char *const *names = names_of(list);
    int n = 0;
    while (names[n]) n++;
    if (!n) return;
    uint16_t now[NAME_SLOTS], name[NAME_MAX];
    for (int k = 0; k < NAME_SLOTS; k++) now[k] = MEM_R16(dest + 2u * k);
    uint32_t x = MEM_R32(GAME_SEED) ^ (++picks * 0x9E3779B9u);
    x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15;
    for (int tries = 0; tries < n; tries++) {
        int len = glyphs(names[(x + (uint32_t)tries) % (uint32_t)n], name);
        if (!len) continue;
        int same = 1;
        for (int k = 0; k < NAME_SLOTS; k++)
            if (now[k] != (k < len ? name[k] : 0xFFFFu)) same = 0;
        if (same && n > 1) continue;            /* another than the one shown */
        for (int k = 0; k < NAME_SLOTS; k++) MEM_W16(dest + 2u * k, k < len ? name[k] : 0xFFFFu);
        MEM_W16(NAME_LEN, (uint16_t)len);
        MEM_W32(NAME_TYPED, 1);
        LOGI("names: %s %s", list_names[list], names[(x + (uint32_t)tries) % (uint32_t)n]);
        play_sound(c, 0);
        return;
    }
}
