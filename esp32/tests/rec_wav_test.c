/*
 * The recorder's WAV (components/muse/muse_rec_wav.h), checked against ffmpeg:
 * writes 10 s of a voice-like signal the way muse_recorder.c does (blocks of
 * MUSE_REC_SPB samples, the last one padded with silence), then the caller
 * decodes it with ffmpeg and compares.
 *
 *   cc -I components/muse tests/rec_wav_test.c components/muse/muse_adpcm.c -lm -o /tmp/rec_wav_test
 *   /tmp/rec_wav_test /tmp/rec.wav /tmp/rec.raw
 *   ffmpeg -v error -i /tmp/rec.wav -f s16le -ac 1 -ar 16000 /tmp/dec.raw
 *   /tmp/rec_wav_test --compare /tmp/rec.raw /tmp/dec.raw
 * Or any 16 kHz mono s16le file, encoded as the recorder would:
 *   /tmp/rec_wav_test --encode IN.raw OUT.wav
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "muse_rec_wav.h"

#define SECONDS 10

static int compare(const char *a, const char *b)
{
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    if (!fa || !fb) {
        fprintf(stderr, "can't open the files\n");
        return 1;
    }
    double sig = 0, err = 0;
    long n = 0;
    int16_t x, y;
    while (fread(&x, 2, 1, fa) == 1 && fread(&y, 2, 1, fb) == 1) {
        sig += (double)x * x;
        err += (double)(x - y) * (x - y);
        n++;
    }
    double snr = 10 * log10(sig / (err > 0 ? err : 1));
    printf("rec_wav: %ld samples compared, SNR %.1f dB\n", n, snr);
    if (n < (long)SECONDS * MUSE_REC_RATE) {
        printf("rec_wav: FAIL, ffmpeg decoded too few samples\n");
        return 1;
    }
    if (snr < 20) {
        printf("rec_wav: FAIL, SNR under 20 dB\n");
        return 1;
    }
    printf("rec_wav: all checks passed\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--compare")) {
        return compare(argv[2], argv[3]);
    }
    if (argc == 4 && !strcmp(argv[1], "--encode")) {   /* a 16 kHz mono s16le file, as the recorder would write it */
        FILE *in = fopen(argv[2], "rb"), *f = fopen(argv[3], "wb");
        if (!in || !f) {
            fprintf(stderr, "can't open the files\n");
            return 1;
        }
        uint8_t h[MUSE_REC_HDR], block[MUSE_REC_BLOCK];
        fwrite(h, 1, MUSE_REC_HDR, f);
        muse_adpcm_t s = {0};
        uint32_t blocks = 0;
        int16_t part[MUSE_REC_SPB];
        size_t n;
        while ((n = fread(part, sizeof(int16_t), MUSE_REC_SPB, in)) > 0) {
            memset(part + n, 0, (MUSE_REC_SPB - n) * sizeof(int16_t));
            muse_rec_wav_block(&s, part, block);
            fwrite(block, 1, MUSE_REC_BLOCK, f);
            blocks++;
        }
        muse_rec_wav_header(h, blocks * MUSE_REC_BLOCK, blocks * MUSE_REC_SPB);
        fseek(f, 0, SEEK_SET);
        fwrite(h, 1, MUSE_REC_HDR, f);
        fclose(f);
        fclose(in);
        printf("rec_wav: %u blocks written\n", blocks);
        return 0;
    }
    if (argc != 3) {
        fprintf(stderr, "usage: %s OUT.wav OUT.raw | --compare A.raw B.raw\n", argv[0]);
        return 2;
    }
    size_t total = (size_t)SECONDS * MUSE_REC_RATE;
    int16_t *pcm = calloc(total + MUSE_REC_SPB, sizeof(int16_t));
    /* A voice-like signal: a gliding fundamental with harmonics, syllable by syllable. */
    double phase = 0;
    for (size_t i = 0; i < total; i++) {
        double t = (double)i / MUSE_REC_RATE;
        double f0 = 140 + 60 * sin(2 * M_PI * 0.7 * t);
        phase += 2 * M_PI * f0 / MUSE_REC_RATE;
        double env = 0.5 + 0.5 * sin(2 * M_PI * 3 * t);
        double v = 0;
        for (int h = 1; h <= 8; h++) {
            v += sin(h * phase) / h;
        }
        pcm[i] = (int16_t)(v * env * 6000);
    }
    FILE *raw = fopen(argv[2], "wb");
    fwrite(pcm, sizeof(int16_t), total, raw);
    fclose(raw);

    FILE *f = fopen(argv[1], "wb");
    uint8_t h[MUSE_REC_HDR], block[MUSE_REC_BLOCK];
    fwrite(h, 1, MUSE_REC_HDR, f);   /* written for real at the end, as the recorder does */
    muse_adpcm_t s = {0};
    uint32_t blocks = 0;
    for (size_t at = 0; at < total; at += MUSE_REC_SPB) {
        int16_t part[MUSE_REC_SPB] = {0};   /* the last block padded with silence */
        size_t n = total - at < MUSE_REC_SPB ? total - at : MUSE_REC_SPB;
        memcpy(part, pcm + at, n * sizeof(int16_t));
        muse_rec_wav_block(&s, part, block);
        fwrite(block, 1, MUSE_REC_BLOCK, f);
        blocks++;
    }
    muse_rec_wav_header(h, blocks * MUSE_REC_BLOCK, blocks * MUSE_REC_SPB);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, MUSE_REC_HDR, f);
    fclose(f);
    printf("rec_wav: %u blocks, %u bytes\n", blocks, MUSE_REC_HDR + blocks * MUSE_REC_BLOCK);
    free(pcm);
    return 0;
}
