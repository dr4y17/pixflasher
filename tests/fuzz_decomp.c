#include "../src/decomp.h"
#include <stdio.h>
#include <signal.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
typedef struct { uint8_t *p; uint64_t n, pos; } Mem;
static int64_t rd(void *c, void *b, int64_t n) { Mem *m = c; if (m->pos >= m->n) return 0; if ((uint64_t)n > m->n - m->pos) n = m->n - m->pos; memcpy(b, m->p + m->pos, n); m->pos += n; return n; }
static int sk(void *c, uint64_t o) { Mem *m = c; if (o > m->n) return -1; m->pos = o; return 0; }
static uint64_t outn, cap;
static int sink(void *c, const uint8_t *p, size_t n) { (void)c; (void)p; outn += n; return outn > cap ? 1 : 0; }
static uint32_t rs = 1; static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
int main(int argc, char **argv) {
    int iters = atoi(argv[1]); rs = atoi(argv[2]); int stats[5] = {0};
    for (int f = 3; f < argc; f++) {
        FILE *fp = fopen(argv[f], "rb"); fseek(fp, 0, SEEK_END); long n = ftell(fp); rewind(fp);
        uint8_t *orig = malloc(n); if (fread(orig, 1, n, fp) != (size_t)n) return 2; fclose(fp);
        uint8_t *buf = malloc(n);
        for (int it = 0; it < iters; it++) {
            memcpy(buf, orig, n); long len = n;
            int kind = rnd() % 4;
            if (kind == 0) { int k = 1 + rnd() % 8; while (k--) buf[rnd() % n] ^= 1 << (rnd() % 8); }
            else if (kind == 1) { int k = 1 + rnd() % 4; while (k--) buf[rnd() % n] = rnd(); }
            else if (kind == 2) len = 1 + rnd() % n;
            else { long a = rnd() % n, l = 1 + rnd() % 64; for (long i = a; i < a + l && i < n; i++) buf[i] = (kind & 1) ? 0xff : 0; }
            pid_t pid = fork();
            if (pid) {
                int st; waitpid(pid, &st, 0);
                if (WIFSIGNALED(st) || (WIFEXITED(st) && WEXITSTATUS(st) >= 10)) {
                    char nm[256]; snprintf(nm, sizeof nm, "crash_%s_%d_%s", WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM ? "hang" : "crash", it, strrchr(argv[f], '/') + 1);
                    FILE *o = fopen(nm, "wb"); fwrite(buf, 1, len, o); fclose(o);
                    printf("%s (status %d)\n", nm, st); fflush(stdout); stats[4]++;
                } else stats[WEXITSTATUS(st) < 5 ? WEXITSTATUS(st) : 0]++;
                continue;
            }
            alarm(5);
            Mem m = {buf, len, 0}; DReader r = {rd, sk, &m}; ImgInfo ii; memset(&ii, 0, sizeof ii); char err[256] = "";
            if (img_probe(&r, len, &ii, err) != 0) _exit(0);
            m.pos = 0; outn = 0; cap = (uint64_t)1 << 28; volatile uint64_t cons = 0;
            int e = img_decode(&r, &ii, sink, 0, 0, &cons, err);
            _exit(1 + (e & 3));
        }
        free(orig); free(buf);
    }
    printf("probe-rejected %d  decode ok %d err %d other %d  CRASH/HANG %d\n", stats[0], stats[1], stats[2], stats[3], stats[4]);
    return stats[4] ? 1 : 0;
}
