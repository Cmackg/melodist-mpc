/* Prints the screen's live values after playing a chord for a while, for tools/preview_demo.py:
 *   demo_dump > values.txt        (key=value lines) */
#include "engine.h"
#include "seq_out.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void sink(int p, int c, int n, int v) { (void)p; (void)c; (void)n; (void)v; }
int main(int argc, char **argv) {
    const mpc_engine_t *e = mpc_engine();
    seq_out_set_sink(sink);
    void *s = e->create(NULL);
    e->set_param(s, "state", argc > 1 ? argv[1] : "seed_a=1;");
    int blocks = argc > 2 ? atoi(argv[2]) : 700;
    uint8_t on[3] = {0x90, 41, 100};   /* pad 6: Am7 */
    e->midi(s, on, 3);
    int16_t b[256];
    for (int i = 0; i < blocks; i++) { e->song_pos(s, 0, 120, 0, 128); e->render(s, b, 128); }
    const char *keys[] = {"now", "output", "status", "version", "pad_base_name", "prog_len_name", "prog_name_1", "prog_name_2",
                          "prog_name_3", "prog_name_4", "prog_name_5", "prog_name_6", "prog_name_7", "prog_name_8", NULL};
    char v[128], k[32];
    for (int i = 0; keys[i]; i++) { e->get_param(s, keys[i], v, sizeof v); printf("%s=%s\n", keys[i], v); }
    for (int i = 1; i <= 8; i++) { snprintf(k, sizeof k, "chord_%d", i); e->get_param(s, k, v, sizeof v); printf("%s=%s\n", k, v);
                                   snprintf(k, sizeof k, "chord_%d_on", i); e->get_param(s, k, v, sizeof v); printf("%s=%s\n", k, v); }
    for (int i = 1; i <= 4; i++) { snprintf(k, sizeof k, "phr_%d", i); e->get_param(s, k, v, sizeof v); printf("%s=%s\n", k, v);
                                   snprintf(k, sizeof k, "phr_%d_on", i); e->get_param(s, k, v, sizeof v); printf("%s=%s\n", k, v); }
    for (int i = 1; i <= 16; i++) { snprintf(k, sizeof k, "roll_%d", i); e->get_param(s, k, v, sizeof v); printf("%s=%s\n", k, v);
                                    snprintf(k, sizeof k, "head_%d", i); e->get_param(s, k, v, sizeof v); printf("%s=%s\n", k, v); }
    e->destroy(s);
    return 0;
}
