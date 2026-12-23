/* The decoder's API, as the rest of Rockbox calls it, rather than as a
 * fuzz target: jpeg_test.c feeds it damaged files through read_jpeg_fd()
 * alone, which leaves the entry points, the format flags, the custom
 * output format, the progress callback, the buffer-size query and the
 * headers it refuses on purpose untested. This covers them, each against
 * the answer it should give, under the same sanitizers.
 *
 *   api_test            run from tools/jpeg_test (reads seeds/)
 *
 * The files it needs beyond the seeds are made from them here: a seed
 * with its Huffman tables taken out, one with impossible sampling, one
 * too wide, one behind 100 bytes of something else, so nothing new is
 * committed and nothing depends on an encoder.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

#include "jpeg_load.h"

#define BUF_SIZE (512 * 1024)

static int checks, failed;

#define CHECK(cond, ...) do {                                           \
    checks++;                                                           \
    if (!(cond)) {                                                      \
        failed++;                                                       \
        printf("  FAIL %s:%d: ", __func__, __LINE__);                   \
        printf(__VA_ARGS__);                                            \
        printf("\n");                                                   \
    }                                                                   \
} while (0)

/* ---- what jpeg_load.c needs from the rest of Rockbox -------------- */

off_t filesize(int fd)
{
    struct stat st;
    return fstat(fd, &st) ? -1 : st.st_size;
}

void yield(void)
{
}

/* apps/recorder/resize.c, as in jpeg_test.c */
int recalc_dimension(struct dim *dst, struct dim *src)
{
    int sw = src->width * LCD_PIXEL_ASPECT_HEIGHT;
    int sh = src->height * LCD_PIXEL_ASPECT_WIDTH;
    int tmp;
    if (dst->width <= 0)
        dst->width = LCD_WIDTH;
    if (dst->height <= 0)
        dst->height = LCD_HEIGHT;
    tmp = (sw * dst->height + (sh >> 1)) / sh;
    if (tmp > dst->width)
        dst->height = (sh * dst->width + (sw >> 1)) / sw;
    else
        dst->width = tmp;
    return src->width == dst->width && src->height == dst->height;
}

/* Pulls every row, the way the scaler does; records the dither flag and
 * how much buffer it was left. */
static bool saw_dither;
static unsigned int scaler_len;
static unsigned long rows_sum;

int resize_on_load(struct bitmap *bm, bool dither, struct dim *src,
                   struct rowset *rset, unsigned char *buf, unsigned int len,
                   const struct custom_format *cformat, int format_index,
                   struct img_part *(*store_part)(void *args), void *args)
{
    int row, x;
    (void)bm; (void)rset; (void)buf; (void)cformat; (void)format_index;
    saw_dither = dither;
    scaler_len = len;
    rows_sum = 0;
    for (row = 0; row < src->height; row++)
    {
        struct img_part *part = store_part(args);
        if (!part)
            return 0;
        for (x = 0; x < src->width; x++)
            rows_sum = rows_sum * 31 + (part->buf[x].red << 16 |
                       part->buf[x].green << 8 | part->buf[x].blue);
    }
    return 1;
}

/* Full-size output: RGB565 into the bitmap, as the native format does. */
static int native_rows;

void output_row_8_native(uint32_t row, void *row_in,
                         struct scaler_context *ctx)
{
    struct bitmap *bm = ctx->bm;
    struct uint8_rgb *in = row_in;
    fb_data *out = (fb_data *)bm->data + row * bm->width;
    int x;

    for (x = 0; x < bm->width; x++)
        out[x] = ((in[x].red >> 3) << 11) | ((in[x].green >> 2) << 5)
                 | (in[x].blue >> 3);
    native_rows++;
}

/* ---- files -------------------------------------------------------- */

static unsigned char *slurp(const char *path, long *len)
{
    FILE *f = fopen(path, "rb");
    unsigned char *d;
    if (!f)
    {
        printf("cannot open %s (run from tools/jpeg_test)\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    *len = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = malloc(*len);
    if (fread(d, 1, *len, f) != (size_t)*len)
        exit(2);
    fclose(f);
    return d;
}

static char tmpdir[] = "/tmp/jpeg_api_XXXXXX";

static const char *spill(const char *name, const unsigned char *d, long len,
                         long pad)
{
    static char path[256];
    FILE *f;
    long i;
    snprintf(path, sizeof path, "%s/%s", tmpdir, name);
    f = fopen(path, "wb");
    for (i = 0; i < pad; i++)
        fputc(0xA5, f);
    fwrite(d, 1, len, f);
    fclose(f);
    return path;
}

/* Offset of the first marker m before the scan, or -1. */
static long find_marker(const unsigned char *d, long len, int m)
{
    long i = 2;
    while (i + 4 <= len && d[i] == 0xFF)
    {
        if (d[i + 1] == m)
            return i;
        if (d[i + 1] == 0xDA)
            break;
        i += 2 + ((d[i + 2] << 8) | d[i + 3]);
    }
    return -1;
}

/* The same file with every DHT segment cut out. */
static unsigned char *strip_dht(const unsigned char *d, long len, long *out_len)
{
    unsigned char *o = malloc(len);
    long i = 2, n = 2;
    memcpy(o, d, 2);
    while (i + 4 <= len && d[i] == 0xFF && d[i + 1] != 0xDA)
    {
        long seg = 2 + ((d[i + 2] << 8) | d[i + 3]);
        if (d[i + 1] != 0xC4)
        {
            memcpy(o + n, d + i, seg);
            n += seg;
        }
        i += seg;
    }
    memcpy(o + n, d + i, len - i);
    *out_len = n + len - i;
    return o;
}

/* ---- decoding ----------------------------------------------------- */

static unsigned char *buf;

static int decode_fd(int fd, int w, int h, int maxsize, int format,
                     const struct custom_format *cf,
                     bool (*cb)(int, int), struct bitmap *bm)
{
    memset(bm, 0, sizeof *bm);
    bm->width = w;
    bm->height = h;
    bm->data = buf;
    native_rows = 0;
    lseek(fd, 0, SEEK_SET);
    return read_jpeg_fd(fd, 0, bm, maxsize, format, cf, cb);
}

static int decode_path(const char *path, int maxsize, int format,
                       const struct custom_format *cf, bool (*cb)(int, int),
                       struct bitmap *bm)
{
    int fd = open(path, O_RDONLY), ret;
    ret = decode_fd(fd, 0, 0, maxsize, format, cf, cb, bm);
    close(fd);
    return ret;
}

/* ---- tests -------------------------------------------------------- */

static void test_file_entry_points(const unsigned char *seed, long len)
{
    struct bitmap a, b;
    int ra, rb;
    fb_data *pa;
    const char *path;

    printf("- read_jpeg_file and clip_jpeg_file decode what read_jpeg_fd does\n");
    path = spill("plain.jpg", seed, len, 0);
    ra = decode_path(path, BUF_SIZE, FORMAT_NATIVE, NULL, NULL, &a);
    pa = malloc((size_t)a.width * a.height * sizeof(fb_data));
    memcpy(pa, a.data, (size_t)a.width * a.height * sizeof(fb_data));

    memset(&b, 0, sizeof b);
    b.data = buf;
    rb = read_jpeg_file(path, &b, BUF_SIZE, FORMAT_NATIVE, NULL);
    CHECK(ra > 0 && rb == ra, "read_jpeg_file gave %d, read_jpeg_fd %d", rb, ra);
    CHECK(b.width == a.width && b.height == a.height &&
          !memcmp(b.data, pa, (size_t)a.width * a.height * sizeof(fb_data)),
          "read_jpeg_file decoded different pixels");

    /* Album art inside a tag: the picture starts at an offset and has a
     * length, and nothing either side of it may matter. */
    path = spill("embedded.jpg", seed, len, 100);
    memset(&b, 0, sizeof b);
    b.data = buf;
    rb = clip_jpeg_file(path, 100, len, &b, BUF_SIZE, FORMAT_NATIVE, NULL);
    CHECK(rb == ra, "an embedded picture gave %d, the bare file %d", rb, ra);
    CHECK(b.width == a.width && b.height == a.height &&
          !memcmp(b.data, pa, (size_t)a.width * a.height * sizeof(fb_data)),
          "an embedded picture decoded different pixels");

    printf("- a file that is not there is an error, not a crash\n");
    memset(&b, 0, sizeof b);
    b.data = buf;
    snprintf((char *)buf, 256, "%s/no-such-file.jpg", tmpdir);
    rb = clip_jpeg_file((char *)buf, 0, 0, &b, BUF_SIZE, FORMAT_NATIVE, NULL);
    CHECK(rb < 0, "a missing file returned %d", rb);
    free(pa);
}

static void test_buffer_too_small_for_state(const unsigned char *seed, long len)
{
    struct bitmap bm;
    int fd, ret;

    printf("- a buffer smaller than the decoder's own state is refused\n");
    fd = open(spill("small.jpg", seed, len, 0), O_RDONLY);
    ret = decode_fd(fd, 0, 0, 64, FORMAT_NATIVE, NULL, NULL, &bm);
    CHECK(ret == -1, "a 64-byte buffer gave %d", ret);
    close(fd);
}

static void test_return_size_is_exact(const unsigned char *seed, long len)
{
    struct bitmap bm;
    int fd, need, ret, lines;

    printf("- FORMAT_RETURN_SIZE is exactly enough, and one byte less is not\n");
    fd = open(spill("size.jpg", seed, len, 0), O_RDONLY);
    need = decode_fd(fd, 0, 0, BUF_SIZE, FORMAT_NATIVE | FORMAT_RETURN_SIZE,
                     NULL, NULL, &bm);
    CHECK(need > 0 && need < BUF_SIZE, "size query gave %d", need);
    ret = decode_fd(fd, 0, 0, need, FORMAT_NATIVE, NULL, NULL, &bm);
    CHECK(ret > 0, "the size it asked for was not enough: %d", ret);
    CHECK(native_rows == bm.height, "%d of %d rows", native_rows, bm.height);
    ret = decode_fd(fd, 0, 0, need - 1, FORMAT_NATIVE, NULL, NULL, &bm);
    CHECK(ret == -1, "one byte short still decoded: %d", ret);

    /* Resized, the query also covers the scaler's three line buffers, of
     * the width the picture is going to: decoding into exactly that much
     * has to leave the scaler exactly that much. */
    printf("- resized, the size query leaves the scaler exactly its three lines\n");
    need = decode_fd(fd, 20, 20, BUF_SIZE,
                     FORMAT_NATIVE | FORMAT_RESIZE | FORMAT_RETURN_SIZE,
                     NULL, NULL, &bm);
    lines = (int)sizeof(struct uint32_argb) * 3 * bm.width;
    CHECK(bm.width > 0 && bm.width <= 20, "resized width %d", bm.width);
    scaler_len = 0;
    ret = decode_fd(fd, 20, 20, need, FORMAT_NATIVE | FORMAT_RESIZE, NULL,
                    NULL, &bm);
    CHECK(ret > 0, "the resized size was not enough: %d", ret);
    CHECK((int)scaler_len == lines, "the scaler was left %u bytes, it needs %d",
          scaler_len, lines);
    ret = decode_fd(fd, 20, 20, need - lines - 1, FORMAT_NATIVE | FORMAT_RESIZE,
                    NULL, NULL, &bm);
    CHECK(ret == -1, "short of the decoder's own share still decoded: %d", ret);
    close(fd);
}

static int progress_calls, progress_stop, progress_total;

static bool progress(int current, int total)
{
    progress_calls++;
    progress_total = total;
    return current < progress_stop;
}

static void test_progress_callback(const unsigned char *seed, long len)
{
    struct bitmap bm;
    int fd, ret;

    printf("- the progress callback sees every row, and can cancel\n");
    fd = open(spill("progress.jpg", seed, len, 0), O_RDONLY);
    progress_calls = 0;
    progress_stop = 1 << 30;
    ret = decode_fd(fd, 0, 0, BUF_SIZE, FORMAT_NATIVE, NULL, progress, &bm);
    CHECK(ret > 0, "decode with a callback failed: %d", ret);
    CHECK(progress_calls == bm.height && progress_total == bm.height,
          "callback ran %d times for %d rows (total %d)",
          progress_calls, bm.height, progress_total);

    progress_calls = 0;
    progress_stop = 5;
    ret = decode_fd(fd, 0, 0, BUF_SIZE, FORMAT_NATIVE, NULL, progress, &bm);
    CHECK(ret == -1, "a cancelled decode returned %d", ret);
    CHECK(progress_calls == 5, "it kept going after the cancel: %d calls",
          progress_calls);
    close(fd);
}

static int custom_rows;

static void custom_row(uint32_t row, void *row_in, struct scaler_context *ctx)
{
    (void)row_in;
    if ((int)row == custom_rows && (int)row < ctx->bm->height)
        custom_rows++;
}

static unsigned int custom_size(struct bitmap *bm)
{
    return bm->width * bm->height * 3;
}

static void test_custom_format_and_dither(const unsigned char *seed, long len)
{
    struct custom_format cf;
    struct bitmap bm;
    int fd, ret;

    printf("- a custom format gets the rows and sizes the bitmap\n");
    memset(&cf, 0, sizeof cf);
    cf.output_row_8 = custom_row;
    cf.get_size = custom_size;
    fd = open(spill("custom.jpg", seed, len, 0), O_RDONLY);
    custom_rows = 0;
    ret = decode_fd(fd, 0, 0, BUF_SIZE, FORMAT_NATIVE, &cf, NULL, &bm);
    CHECK(ret == (int)custom_size(&bm), "returned %d, the format says %u",
          ret, custom_size(&bm));
    CHECK(custom_rows == bm.height && native_rows == 0,
          "rows went to the wrong format: custom %d native %d of %d",
          custom_rows, native_rows, bm.height);

    printf("- FORMAT_DITHER reaches the scaler\n");
    saw_dither = false;
    ret = decode_fd(fd, 40, 40, BUF_SIZE,
                    FORMAT_NATIVE | FORMAT_RESIZE | FORMAT_DITHER, NULL, NULL,
                    &bm);
    CHECK(ret > 0 && saw_dither, "dither lost: ret %d, saw %d", ret, saw_dither);
    close(fd);
}

static void test_default_huffman_tables(const unsigned char *seed, long len)
{
    struct bitmap a, b;
    unsigned char *nodht;
    long nlen;
    fb_data *pa;
    int ra, rb;

    printf("- a file with no Huffman tables decodes with the standard ones\n");
    ra = decode_path(spill("withdht.jpg", seed, len, 0), BUF_SIZE,
                     FORMAT_NATIVE, NULL, NULL, &a);
    pa = malloc((size_t)a.width * a.height * sizeof(fb_data));
    memcpy(pa, a.data, (size_t)a.width * a.height * sizeof(fb_data));

    nodht = strip_dht(seed, len, &nlen);
    CHECK(nlen < len, "no DHT was found to strip");
    rb = decode_path(spill("nodht.jpg", nodht, nlen, 0), BUF_SIZE,
                     FORMAT_NATIVE, NULL, NULL, &b);
    /* The seeds were written with the Annex K tables, so the defaults
     * have to give back the very same picture. */
    CHECK(ra > 0 && rb == ra, "without DHT: %d, with: %d", rb, ra);
    CHECK(!memcmp(b.data, pa, (size_t)a.width * a.height * sizeof(fb_data)),
          "the default tables decoded different pixels");
    free(nodht);
    free(pa);
}

static void test_refused_headers(const unsigned char *seed, long len)
{
    unsigned char *d = malloc(len);
    struct bitmap bm;
    long sof = find_marker(seed, len, 0xC0);
    int ret;

    CHECK(sof > 0, "no SOF0 in the seed");
    if (sof <= 0)
        return;

    /* SOF0: FF C0 len(2) precision(1) height(2) width(2) n(1), then per
     * component id(1) sampling(1) table(1). */
    printf("- more blocks per MCU than the decoder holds is refused\n");
    memcpy(d, seed, len);
    d[sof + 11] = 0x22;               /* luma 2x2 */
    d[sof + 14] = 0x21;               /* Cb 2x1  */
    d[sof + 17] = 0x21;               /* Cr 2x1: 4 + 2 + 2 = 8 blocks */
    ret = decode_path(spill("blocks.jpg", d, len, 0), BUF_SIZE,
                      FORMAT_NATIVE, NULL, NULL, &bm);
    CHECK(ret == -2, "8 blocks per MCU gave %d", ret);

    printf("- a picture wider than 32767 pixels is refused\n");
    memcpy(d, seed, len);
    d[sof + 7] = 40000 >> 8;
    d[sof + 8] = 40000 & 0xff;
    ret = decode_path(spill("wide.jpg", d, len, 0), BUF_SIZE,
                      FORMAT_NATIVE, NULL, NULL, &bm);
    CHECK(ret == -1, "a 40000 px wide picture gave %d", ret);
    free(d);
}

static void test_unseekable_skip(const unsigned char *seed, long len)
{
    /* An APP segment far bigger than the read buffer has to be skipped
     * with a seek; on a pipe the seek fails, and that must be a clean
     * refusal. */
    unsigned char app[4 + 1000];
    struct bitmap bm;
    int p[2], ret;

    printf("- a skip that cannot seek is refused cleanly\n");
    memset(app, 0, sizeof app);
    app[0] = 0xFF; app[1] = 0xE5;
    app[2] = (sizeof app - 2) >> 8; app[3] = (sizeof app - 2) & 0xff;
    if (pipe(p))
        return;
    if (write(p[1], seed, 2) != 2 ||
        write(p[1], app, sizeof app) != (ssize_t)sizeof app ||
        write(p[1], seed + 2, len - 2) != len - 2)
        return;
    close(p[1]);
    memset(&bm, 0, sizeof bm);
    bm.data = buf;
    ret = clip_jpeg_fd(p[0], 0, len + sizeof app, &bm, BUF_SIZE,
                       FORMAT_NATIVE, NULL, NULL);
    CHECK(ret < 0, "an unseekable skip returned %d", ret);
    close(p[0]);
}

/* ---- progressive files -------------------------------------------- */

/* Decode d at full size and shrunk; the pixels of the first go to *px, a
 * sum over the rows of the second to *small. */
static int decode_px(const unsigned char *d, long len, fb_data **px,
                     unsigned long *small)
{
    struct bitmap bm;
    const char *path = spill("px.jpg", d, len, 0);
    int fd, ret;

    fd = open(path, O_RDONLY);
    ret = decode_fd(fd, 25, 25, BUF_SIZE,
                    FORMAT_NATIVE | FORMAT_RESIZE | FORMAT_KEEP_ASPECT,
                    NULL, NULL, &bm);
    *small = rows_sum;
    if (ret > 0)
        ret = decode_fd(fd, 0, 0, BUF_SIZE, FORMAT_NATIVE, NULL, NULL, &bm);
    close(fd);
    *px = malloc(ret > 0 ? ret : 1);
    if (ret > 0)
        memcpy(*px, bm.data, ret);
    return ret;
}

static bool same_picture(const unsigned char *a, long alen,
                         const unsigned char *b, long blen)
{
    fb_data *pa, *pb;
    unsigned long sa, sb;
    int ra = decode_px(a, alen, &pa, &sa), rb = decode_px(b, blen, &pb, &sb);
    bool same = ra > 0 && ra == rb && sa == sb && !memcmp(pa, pb, ra);
    free(pa);
    free(pb);
    return same;
}

/* Offset just behind the header of scan number n, or -1. */
static long find_scan(const unsigned char *d, long len, int n)
{
    long i;
    for (i = 2; i + 4 <= len; i++)
        if (d[i] == 0xFF && d[i + 1] == 0xDA && n-- == 0)
            return i + 2 + (d[i + 2] << 8 | d[i + 3]);
    return -1;
}

static void test_progressive(void)
{
    /* the same coefficients, sent in another order */
    static const char *const pairs[][2] = {
        { "seeds/420.jpg", "seeds/progressive-420.jpg" },
        /* DC and AC split up more than encoders do, with restart markers */
        { "seeds/422.jpg", "seeds/progressive-422.jpg" },
        { "seeds/gray.jpg", "seeds/progressive-gray.jpg" },
    };
    unsigned char *a, *b, *c;
    unsigned long small;
    long alen, blen, clen, i, scan;
    unsigned n;
    fb_data *px;
    struct bitmap bm;
    const char *path;
    int ret, need;

    printf("- a progressive file gives the pixels of its baseline twin\n");
    for (n = 0; n < sizeof pairs / sizeof *pairs; n++)
    {
        a = slurp(pairs[n][0], &alen);
        b = slurp(pairs[n][1], &blen);
        CHECK(same_picture(a, alen, b, blen), "%s differs", pairs[n][1]);
        free(a);
        free(b);
    }

    a = slurp(pairs[0][0], &alen);
    b = slurp(pairs[0][1], &blen);

    printf("- its Huffman tables may be any of four\n");
    c = malloc(blen + alen);
    memcpy(c, b, blen);
    for (i = 2; i + 4 <= blen; i++)
    {
        int seg = c[i + 2] << 8 | c[i + 3], k;
        if (c[i] != 0xFF)
            continue;
        if (c[i + 1] == 0xC4)
            for (k = 4; k < seg; )
            {
                int j, codes = 0;
                for (j = 1; j <= 16; j++)
                    codes += c[i + k + j];
                c[i + k] += 2;
                k += 17 + codes;
            }
        else if (c[i + 1] == 0xDA)
            for (k = 0; k < c[i + 4]; k++)
                c[i + 6 + 2 * k] += 0x22;
    }
    CHECK(same_picture(a, alen, c, blen), "tables 2 and 3 differ");

    printf("- a picture that follows it in the same file is left alone\n");
    memcpy(c, b, blen);
    memcpy(c + blen, a, alen);
    CHECK(same_picture(a, alen, c, blen + alen), "the second one got in");

    printf("- cut short it still gives a picture, unless the first scan is\n");
    clen = find_scan(b, blen, 4);
    ret = decode_px(b, clen + 20, &px, &small);
    CHECK(ret > 0, "with four whole scans: %d", ret);
    free(px);
    ret = decode_px(b, find_scan(b, blen, 0) + 4, &px, &small);
    CHECK(ret == -1, "with 4 bytes of the first scan: %d", ret);
    free(px);

    printf("- a scan that makes no sense ends it, or refuses the file\n");
    for (n = 0; n < 6; n++)
    {
        /* from the end of the header: Ss, Se, Ah and Al; and before them
         * the component and tables of an AC scan, which has just one */
        static const struct { int scan, back, val, ok; } bad[] = {
            { 0, 3, 1, 0 },     /* AC for three components */
            { 0, 2, 5, 0 },     /* DC with some AC */
            { 0, 1, 0x0E, 0 },  /* shifted out of 16 bits */
            { 1, 2, 64, 1 },    /* past the last coefficient */
            { 1, 4, 0x04, 1 },  /* a fifth table */
            { 1, 5, 9, 1 },     /* a component there is not */
        };
        memcpy(c, b, blen);
        scan = find_scan(c, blen, bad[n].scan);
        c[scan - bad[n].back] = bad[n].val;
        ret = decode_px(c, blen, &px, &small);
        CHECK((ret > 0) == bad[n].ok, "case %u gave %d", n, ret);
        free(px);
    }

    printf("- it has to start with the DC of the first component\n");
    free(c);
    c = slurp(pairs[1][1], &clen);
    c[find_scan(c, clen, 0) - 5] = 2;
    ret = decode_px(c, clen, &px, &small);
    CHECK(ret == -1, "starting with another one gave %d", ret);
    free(px);

    printf("- it is refused without room for its scans\n");
    path = spill("prog.jpg", b, blen, 0);
    for (need = 0; need < BUF_SIZE; need += 512)
    {
        ret = decode_path(path, need, FORMAT_NATIVE, NULL, NULL, &bm);
        if (ret > 0)
            break;
        CHECK(ret == -1, "%d bytes gave %d", need, ret);
    }
    CHECK(need < BUF_SIZE, "no buffer was enough");

    printf("- the size query says no, for the image viewer's own decoder\n");
    ret = decode_path(path, BUF_SIZE, FORMAT_NATIVE | FORMAT_RETURN_SIZE,
                      NULL, NULL, &bm);
    CHECK(ret == -4, "size query gave %d", ret);

    free(a);
    free(b);
    free(c);
}

static void test_gray_sampling(void)
{
    /* With one component there is nothing to interleave, so the sampling
     * factors change nothing; some encoders write 2x2 all the same. */
    static const char *const files[] = {
        "seeds/gray.jpg", "seeds/progressive-gray.jpg"
    };
    unsigned i;

    printf("- the sampling factors of a grey picture mean nothing\n");
    for (i = 0; i < 2; i++)
    {
        long len, sof;
        unsigned char *a = slurp(files[i], &len), *b = malloc(len);
        memcpy(b, a, len);
        sof = find_marker(b, len, i ? 0xC2 : 0xC0);
        b[sof + 11] = 0x22;
        CHECK(same_picture(a, len, b, len), "%s differs at 2x2", files[i]);
        free(a);
        free(b);
    }
}

int main(void)
{
    long len;
    unsigned char *seed = slurp("seeds/420.jpg", &len);

    printf("JPEG decoder API tests\n\n");
    buf = malloc(BUF_SIZE);
    if (!mkdtemp(tmpdir))
        return 2;

    test_file_entry_points(seed, len);
    test_buffer_too_small_for_state(seed, len);
    test_return_size_is_exact(seed, len);
    test_progress_callback(seed, len);
    test_custom_format_and_dither(seed, len);
    test_default_huffman_tables(seed, len);
    test_refused_headers(seed, len);
    test_unseekable_skip(seed, len);
    test_progressive();
    test_gray_sampling();

    snprintf((char *)buf, 512, "rm -rf %s", tmpdir);
    if (system((char *)buf))
        printf("could not remove %s\n", tmpdir);
    free(buf);
    free(seed);
    printf("\n%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
