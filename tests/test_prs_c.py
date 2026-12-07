#!/usr/bin/env python3
"""Host test for port/common/prs.c against all 128 PRS archives and error cases."""
import glob
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PRS_C = os.path.join(ROOT, "port", "common", "prs.c")
PRS_INC = os.path.join(ROOT, "port", "common")

HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "prs.h"

static uint8_t *read_all(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_len = (size_t)n;
    return buf;
}

static int test_error_cases(void)
{
    uint8_t dst[64];
    size_t sz = 0;

    /* Empty input */
    if (prs_decompressed_size(dst, 0, &sz) != PRS_ERR_TRUNCATED) return 1;
    if (prs_decompress(dst, 0, dst, sizeof(dst), &sz) != PRS_ERR_TRUNCATED) return 2;

    /* Valid empty stream: bit0=0, bit1=1 (long match), word=0x0000 */
    const uint8_t empty_stream[] = { 0x02, 0x00, 0x00 };
    if (prs_decompressed_size(empty_stream, sizeof(empty_stream), &sz) != PRS_OK || sz != 0) return 3;
    if (prs_decompress(empty_stream, sizeof(empty_stream), NULL, 0, &sz) != PRS_OK || sz != 0) return 4;

    /* Truncated literal */
    const uint8_t trunc_lit[] = { 0x01 };
    if (prs_decompressed_size(trunc_lit, sizeof(trunc_lit), &sz) != PRS_ERR_TRUNCATED) return 5;
    if (prs_decompress(trunc_lit, sizeof(trunc_lit), dst, sizeof(dst), &sz) != PRS_ERR_TRUNCATED) return 6;

    /* Truncated long match header */
    const uint8_t trunc_long[] = { 0x02, 0x00 };
    if (prs_decompress(trunc_long, sizeof(trunc_long), dst, sizeof(dst), &sz) != PRS_ERR_TRUNCATED) return 7;

    /* Truncated extended long-match size byte (word = 0xFFF8 -> dist=1, size=0 -> needs ext byte) */
    const uint8_t trunc_ext[] = { 0x05, 0x41, 0xF8, 0xFF };
    if (prs_decompress(trunc_ext, sizeof(trunc_ext), dst, sizeof(dst), &sz) != PRS_ERR_TRUNCATED) return 8;

    /* Truncated short match offset byte */
    const uint8_t trunc_short[] = { 0x00 };
    if (prs_decompress(trunc_short, sizeof(trunc_short), dst, sizeof(dst), &sz) != PRS_ERR_TRUNCATED) return 9;

    /* Back-reference before start of output (short match at output 0) */
    const uint8_t bad_off_short[] = { 0x00, 0xFF };
    if (prs_decompressed_size(bad_off_short, sizeof(bad_off_short), &sz) != PRS_ERR_BAD_OFFSET) return 10;
    if (prs_decompress(bad_off_short, sizeof(bad_off_short), dst, sizeof(dst), &sz) != PRS_ERR_BAD_OFFSET) return 11;

    /* Back-reference before start of output (long match: dist=2 at output 1) */
    const uint8_t bad_off_long[] = { 0x05, 0x41, 0xF1, 0xFF, 0x00, 0x00 };
    if (prs_decompressed_size(bad_off_long, sizeof(bad_off_long), &sz) != PRS_ERR_BAD_OFFSET) return 12;
    if (prs_decompress(bad_off_long, sizeof(bad_off_long), dst, sizeof(dst), &sz) != PRS_ERR_BAD_OFFSET) return 13;

    /* Output buffer overflow (1 literal + RLE repeat of 5 bytes = 6 bytes, cap = 5) */
    const uint8_t rle6[] = { 0x15, 0x41, 0xFB, 0xFF, 0x00, 0x00 };
    if (prs_decompressed_size(rle6, sizeof(rle6), &sz) != PRS_OK || sz != 6) return 14;
    memset(dst, 0xCC, sizeof(dst));
    if (prs_decompress(rle6, sizeof(rle6), dst, 5, &sz) != PRS_ERR_OVERFLOW) return 15;
    if (dst[5] != 0xCC) return 16; /* must not write past dst_cap */
    if (prs_decompress(rle6, sizeof(rle6), dst, 6, &sz) != PRS_OK || sz != 6) return 17;
    if (memcmp(dst, "AAAAAA", 6) != 0) return 18;

    /* Invalid arguments */
    if (prs_decompressed_size(NULL, 1, &sz) != PRS_ERR_INVALID_ARG) return 19;
    if (prs_decompressed_size(empty_stream, sizeof(empty_stream), NULL) != PRS_ERR_INVALID_ARG) return 20;
    if (prs_decompress(NULL, 1, dst, sizeof(dst), &sz) != PRS_ERR_INVALID_ARG) return 21;
    if (prs_decompress(empty_stream, sizeof(empty_stream), NULL, 1, &sz) != PRS_ERR_INVALID_ARG) return 22;

    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--selftest") == 0) {
        int rc = test_error_cases();
        if (rc != 0) {
            fprintf(stderr, "selftest failed at case %d\n", rc);
            return 1;
        }
        return 0;
    }
    if (argc != 3) {
        fprintf(stderr, "usage: %s <in.prs> <expected.bin>\n", argv[0]);
        return 2;
    }

    size_t in_len = 0, exp_len = 0;
    uint8_t *in = read_all(argv[1], &in_len);
    uint8_t *exp = read_all(argv[2], &exp_len);
    if (!in || !exp) {
        fprintf(stderr, "failed to read %s or %s\n", argv[1], argv[2]);
        free(in);
        free(exp);
        return 1;
    }

    size_t sz = 0;
    prs_status_t st = prs_decompressed_size(in, in_len, &sz);
    if (st != PRS_OK || sz != exp_len) {
        fprintf(stderr, "%s: size mismatch (status=%d got=%zu exp=%zu)\n", argv[1], st, sz, exp_len);
        free(in); free(exp);
        return 1;
    }

    /* Sentinel byte after buffer to catch overruns */
    uint8_t *out = malloc(exp_len + 1);
    if (!out) { free(in); free(exp); return 1; }
    out[exp_len] = 0xA5;

    size_t written = 0;
    st = prs_decompress(in, in_len, out, exp_len, &written);
    if (st != PRS_OK || written != exp_len || out[exp_len] != 0xA5 || memcmp(out, exp, exp_len) != 0) {
        fprintf(stderr, "%s: decompress mismatch (status=%d written=%zu exp=%zu)\n", argv[1], st, written, exp_len);
        free(out); free(in); free(exp);
        return 1;
    }

    /* Truncated input at multiple cut points must fail cleanly */
    if (in_len > 1) {
        size_t cuts[] = { 1, in_len / 2, in_len - 1 };
        for (size_t i = 0; i < 3; i++) {
            prs_status_t ts = prs_decompress(in, cuts[i], out, exp_len, NULL);
            if (ts == PRS_OK) {
                fprintf(stderr, "%s: truncated input (%zu/%zu) unexpectedly succeeded\n", argv[1], cuts[i], in_len);
                free(out); free(in); free(exp);
                return 1;
            }
        }
    }

    /* Too-small output buffer must return PRS_ERR_OVERFLOW without overrunning */
    if (exp_len > 0) {
        out[exp_len - 1] = 0x5A;
        if (prs_decompress(in, in_len, out, exp_len - 1, NULL) != PRS_ERR_OVERFLOW || out[exp_len - 1] != 0x5A) {
            fprintf(stderr, "%s: overflow check failed\n", argv[1]);
            free(out); free(in); free(exp);
            return 1;
        }
    }

    free(out);
    free(in);
    free(exp);
    return 0;
}
"""


def main():
    prs_files = sorted(glob.glob(os.path.join(ROOT, "extracted", "usa", "files", "*.PRS")))
    if not prs_files:
        print("FAIL: no extracted/usa/files/*.PRS found (run `make setup` first)", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        harness_c = os.path.join(tmp, "harness.c")
        harness_bin = os.path.join(tmp, "harness")
        with open(harness_c, "w") as f:
            f.write(HARNESS)

        subprocess.run(
            ["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic",
             "-I", PRS_INC, harness_c, PRS_C, "-o", harness_bin],
            check=True,
        )

        subprocess.run([harness_bin, "--selftest"], check=True)

        prs_dir = os.path.join(ROOT, "extracted", "usa", "prs")
        for prs_path in prs_files:
            stem = os.path.splitext(os.path.basename(prs_path))[0]
            exp_path = os.path.join(prs_dir, stem + ".BIN")
            if not os.path.exists(exp_path):
                print("FAIL: missing expected file %s" % exp_path, file=sys.stderr)
                return 1
            subprocess.run([harness_bin, prs_path, exp_path], check=True)

    print("test_prs_c: OK (%d PRS archives + error cases)" % len(prs_files))
    return 0


if __name__ == "__main__":
    sys.exit(main())
