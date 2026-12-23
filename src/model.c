#include "model.h"

#include "hot.h"

#include <stddef.h>
#include <string.h>

#define REC_MODEL 0x3CU
#define REC_MODEL_LEN 20U

// What follows "HDS2" on each board, before the optional S and the "_1" ("HDS2-25-2S_1", "HDS242S_1")
static const struct {
    const char *tail, *digits;
} boards[] = {{"-25-2", "25"}, {"-25", "25"}, {"42", "242"}, {"52", "252"}, {"72", "272"}};

static void set_name(struct model *m, const char *digits) {
    char *p = m->name;
    memcpy(p, "HDS", 3);
    p += 3;
    while (*digits) *p++ = *digits++;
    if (m->gen) *p++ = 'S';
    *p = 0;
}

SLOW void model_parse(const uint8_t *rec, struct model *m) {
    char s[REC_MODEL_LEN + 1];
    memcpy(s, rec + REC_MODEL, REC_MODEL_LEN);
    s[REC_MODEL_LEN] = 0;
    if (memcmp(s, "HDS2", 4) == 0) {
        for (size_t i = 0; i < sizeof boards / sizeof boards[0]; i++) {
            size_t n = strlen(boards[i].tail);
            if (strncmp(s + 4, boards[i].tail, n) != 0) continue;
            const char *rest = s + 4 + n;
            bool gen = *rest == 'S';
            if (strcmp(rest + gen, "_1") != 0) continue;
            m->known = true;
            m->gen = gen;
            set_name(m, boards[i].digits);
            return;
        }
    }
    m->known = false;
    m->gen = true;
    set_name(m, "25");
}
