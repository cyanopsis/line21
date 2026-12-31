// Test of magic.c on the computer: the same set-up as magic_sync_sim.py (150 random starts,
// a search every 10th second). Usage: magic_test cc-log.srt text.srt shift_s [fingerprint 0/1]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../magic.h"

typedef struct { uint32_t t; char row[2][128]; int count; } caption_t;
static caption_t cc[6000]; static int ccn;
static uint8_t buf[600000];

static uint32_t time_text(const char *p) { int h,m,s,f; sscanf(p,"%d:%d:%d,%d",&h,&m,&s,&f); return ((h*60+m)*60+s)*1000+f; }

static void read_cc(const char *fn) {
    FILE *f = fopen(fn,"rb"); size_t n = fread(buf,1,sizeof buf-1,f); fclose(f); buf[n]=0;
    char *p = (char*)buf;
    while ((p = strstr(p, " --> "))) {
        char *ls = p; while (ls > (char*)buf && ls[-1] != '\n') ls--;
        caption_t *r = &cc[ccn]; r->t = time_text(ls); r->count = 0;
        char *q = strchr(p,'\n'); if (!q) break; q++;
        while (*q && *q != '\r' && *q != '\n' && r->count < 2) {
            char *e = strpbrk(q,"\r\n"); int L = e ? (int)(e-q) : (int)strlen(q); if (L>127) L=127;
            memcpy(r->row[r->count], q, L); r->row[r->count][L]=0; r->count++;
            q = e ? e : q+L; while (*q=='\r') q++; if (*q=='\n') q++;
        }
        ccn++; p = q;
    }
}

static int cmp(const void *a, const void *b) { return *(int*)a - *(int*)b; }

// The fingerprint is saved (here: in one of two arrays, as the box writes a new post beside the old one) when
// the new captions in RAM fill up, as when the box saves at a pause, and read again where it lies
static uint32_t saved_t[2][MAGIC_FP_MAX]; static uint16_t saved_s[2][MAGIC_FP_MAX]; static int saved_k, saves;
static void save_fp(void) {
    int n = magic_fp_count(); saved_k ^= 1;
    for (int k = 0; k < n; k++) magic_fp_item(k, &saved_t[saved_k][k], &saved_s[saved_k][k]);
    for (int k = 1; k < n; k++) if (saved_t[saved_k][k] < saved_t[saved_k][k - 1]) { printf("FAIL the merge is out of order\n"); exit(1); }
    magic_fp_load(saved_t[saved_k], saved_s[saved_k], n);
    saves++;
}

int main(int argc, char **argv) {
    read_cc(argv[1]);
    FILE *f = fopen(argv[2],"rb"); size_t n = fread(buf,1,sizeof buf,f); fclose(f);
    double off = atof(argv[3]);
    int fingerprint = argc > 4 && atoi(argv[4]);
    // Shifting the SRT file: rewriting the times is awkward, so the shift is put on the live side instead:
    static uint32_t srt_times[MAGIC_SRT_MAX];       // the box keeps them in flash with the file
    magic_load_srt_into(buf, n, srt_times, MAGIC_SRT_MAX);
    printf("SRT: %d start times, CC: %d captions (%u-%u)\n", magic_srt_count(), ccn, cc[0].t, cc[ccn-1].t);
    srand(2);
    int times[200], tn = 0, error = 0, never = 0;
    uint32_t first = cc[0].t, last = cc[ccn-1].t;
    if (fingerprint) {                                   // the fingerprint from an earlier showing (locked right)
        magic_fp_reset();
        for (int i = 0; i < ccn; i++) {
            if (magic_fp_room() == 0 && magic_fp_count() < MAGIC_FP_MAX) save_fp();
            magic_fp_add((uint32_t)((int64_t)cc[i].t + (int64_t)(off*1000)), magic_checksum(cc[i].row, cc[i].count));
        }
        save_fp();
        printf("Fingerprint: %d captions, saved %d times\n", magic_fp_count(), saves);
    }
    for (int tr = 0; tr < 150; tr++) {
        double P = (double)first - 30000 + (double)rand()/RAND_MAX * ((double)last - 400000 - first + 30000);
        uint32_t clock0 = 100000000;                 // the clock shows something arbitrary (wrong) at P
        int32_t right = (int32_t)((int64_t)P + (int64_t)(off*1000) - (int64_t)clock0);
        magic_live_reset(clock0);
        int i = 0; while (i < ccn && cc[i].t < P) i++;
        int first_i = i, locked = 0; int32_t d = 0; int now_last = 0; int prev_last = 0; int32_t prev_d = 0;
        for (int now = 1000; now < 900000 && !locked; now += 1000) {
            while (i < ccn && cc[i].t <= P + now) {
                uint32_t t = clock0 + (uint32_t)(cc[i].t - P);
                magic_live_add2(t, cc[i].row, cc[i].count, false);
                if (fingerprint && magic_fp_match(t, magic_checksum(cc[i].row, cc[i].count), &d, NULL)) { locked = 1; now_last = now; break; }
                i++;
            }
            if (!locked && !fingerprint && now % 10000 == 0) {
                magic_answer_t s = magic_search(-2000000000, 2000000000, clock0 + now);
                // TWO set: a lock only counts when two searches in a row agree
                if (s.locked && getenv("TWO") && !(prev_last && abs(s.d - prev_d) < 500)) { prev_last = 1; prev_d = s.d; } else if (s.locked) { locked = 1; d = s.d; now_last = now; if (abs(d-right)>1000) printf("  best %.1f second %.1f, right d gives %.1f, captions %d\n", s.best, s.second, magic_score(right, clock0+now), s.captions); }
            }
        }
        if (!locked) { never++; continue; }
        int from_first = now_last - (int)(cc[first_i].t - P);
        if (abs(d - right) > 1000) { error++; if (!fingerprint) printf("  wrong: P=%.0f s now=%d s off by %+.1f s\n", P/1000, now_last/1000, (d-right)/1000.0); }
        times[tn++] = from_first;
    }
    qsort(times, tn, sizeof times[0], cmp);
    printf("Locked %d/150, never %d, WRONG %d | median %.0f s, 90 %% %.0f s, max %.0f s\n", tn, never, error,
           times[tn/2]/1000.0, times[(int)(tn*0.9)]/1000.0, times[tn-1]/1000.0);
    // A return code. A wrong lock is always an error, and every start must lock. With the fingerprint
    // too, as it holds the whole film (up to MAGIC_FP_MAX captions; before B2 it held 1200 and later starts could not lock).
    if (fingerprint && never) printf("  (%d starts did not lock: the fingerprint holds %d of %d captions)\n", never, magic_fp_count(), ccn);
    return error != 0 || never != 0;
}
