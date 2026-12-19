// Host test of src/model.c: the model string of the unit's record, as Owon's packages and units carry it.
#include <stdio.h>
#include <string.h>

#include "model.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

#define BLANK "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff"  // an erased record

static struct model of(const char *s) {
    uint8_t rec[0x50];
    struct model m;
    memset(rec, 0, sizeof rec);
    memcpy(rec + 0x3C, s, strlen(s));
    model_parse(rec, &m);
    return m;
}

int main(void) {
    static const struct {
        const char *rec, *name;
        bool gen;
    } ours[] = {{"HDS2-25-2S_1", "HDS25S", true}, {"HDS2-25-2_1", "HDS25", false}, {"HDS242S_1", "HDS242S", true},
                {"HDS242_1", "HDS242", false},    {"HDS252S_1", "HDS252S", true},  {"HDS272S_1", "HDS272S", true},
                {"HDS272_1", "HDS272", false}};
    for (size_t i = 0; i < sizeof ours / sizeof ours[0]; i++) {
        struct model m = of(ours[i].rec);
        CHECK(m.known && m.gen == ours[i].gen && strcmp(m.name, ours[i].name) == 0);
    }
    // Other boards and damaged records: the HDS25S, as before this check, and not known
    static const char *const other[] = {"HDS2102S_1", "HDS2102S_LS", "HDS2202S_LS", "HDS272S_LS", "HDS272SE_1", "HDS272S",
                                        "HDS2", "", "HDS242S_12", BLANK};
    for (size_t i = 0; i < sizeof other / sizeof other[0]; i++) {
        struct model m = of(other[i]);
        CHECK(!m.known && m.gen && strcmp(m.name, "HDS25S") == 0);
    }
    printf(fails ? "%d failures\n" : "model: all passed\n", fails);
    return fails != 0;
}
