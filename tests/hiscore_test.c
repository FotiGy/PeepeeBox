/* Shared high scores without the emulator:
     cc -Isrc/include src/hiscore.c tests/hiscore_test.c -o hiscore
     ./hiscore export IMAGE            print the played scores
     ./hiscore import IMAGE < lines    merge (use a copy of the image) */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <86box/hiscore.h>
static FILE *lf;
static int lrd(uint32_t l, uint32_t n, uint8_t *b) { return fseek(lf, (long) l * 512, SEEK_SET) || fread(b, 512, n, lf) != n; }
static int lwr(uint32_t l, uint32_t n, uint8_t *b) { return fseek(lf, (long) l * 512, SEEK_SET) || fwrite(b, 512, n, lf) != n; }

int
main(int argc, char **argv)
{
    static char t[HISCORE_TEXT_MAX];
    if (argc == 3 && !strcmp(argv[1], "export")) {
        int n = hiscore_export(argv[2], t, sizeof(t));
        fputs(t, stdout);
        fprintf(stderr, "%d scores\n", n);
        return n < 0;
    }
    if (argc == 3 && !strcmp(argv[1], "import")) {
        t[fread(t, 1, sizeof(t) - 1, stdin)] = 0;
        int n = hiscore_import(argv[2], t);
        fprintf(stderr, "%d tables changed\n", n);
        return n < 0;
    }
    /* live IMAGE MEMORY < lines: as into a running cabinet, MEMORY a dump of its RAM */
    if (argc == 4 && !strcmp(argv[1], "live")) {
        static uint8_t mem[16 << 20];
        FILE *m = fopen(argv[3], "r+b");
        lf      = fopen(argv[2], "r+b");
        if (!m || !lf)
            return 1;
        const size_t sz = fread(mem, 1, sizeof(mem), m);
        t[fread(t, 1, sizeof(t) - 1, stdin)] = 0;
        hiscore_set_pending(t);
        int n = hiscore_apply_live(lrd, lwr, mem, sz);
        rewind(m);
        fwrite(mem, 1, sz, m);
        fclose(m);
        fclose(lf);
        fprintf(stderr, "%d tables changed\n", n);
        return n < 0;
    }
    return 2;
}
