// Tests the firmware's srt.c on the computer. Usage: srt_test <file.srt>
#include <stdio.h>
#include <stdlib.h>
#include "../srt.h"
int main(int argc, char **argv) {
    if (argc < 2) { printf("Usage: srt_test <file.srt>\n"); return 1; }
    FILE *f = fopen(argv[1], "rb"); if (!f) return 1;
    static uint8_t buf[200000]; size_t n = fread(buf, 1, sizeof buf, f); fclose(f);
    srt_info_t i;
    int r = srt_check(buf, n, &i);
    printf("%s: result %d, %u captions, %s, %u-%u ms, first: [%s]\n", argv[1], r, i.captions,
           srt_encoding_name(i.encoding), i.first_ms, i.last_ms, i.first_text);
    return r != 0;
}
