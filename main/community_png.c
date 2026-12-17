#include "community_png.h"
#include "pixel_draw.h"

#include <stdlib.h>
#include <string.h>

#include "esp_rom_crc.h"
#include "miniz.h"

enum { MAX_SIDE = 800, MAX_CHUNK = 192 * 1024, GRID_W = 40, GRID_H = 28 };

typedef struct {
    uint32_t alpha, red, green, blue;
} sample_t;

typedef struct {
    tinfl_decompressor inflater;
    uint8_t *window;
    uint8_t *rows;
    sample_t strip[GRID_W];
    uint16_t grid[GRID_H][GRID_W];
    unsigned width, height, channels, row, column, window_pos;
    bool done;
} png_t;

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int paeth(int a, int b, int c)
{
    const int p = a + b - c, da = magnitude(p - a), db = magnitude(p - b), dc = magnitude(p - c);
    return da <= db && da <= dc ? a : db <= dc ? b : c;
}

static void finish_strip(png_t *png, unsigned y)
{
    const unsigned ny =
        ((y + 1) * png->height + GRID_H - 1) / GRID_H - (y * png->height + GRID_H - 1) / GRID_H;
    for (unsigned x = 0; x < GRID_W; ++x) {
        const sample_t *s = &png->strip[x];
        const unsigned nx =
            ((x + 1) * png->width + GRID_W - 1) / GRID_W - (x * png->width + GRID_W - 1) / GRID_W;
        if (!s->alpha || s->alpha < nx * ny * 32)
            continue;
        uint16_t ink = RGB(s->red / s->alpha, s->green / s->alpha, s->blue / s->alpha);
        if ((ink >> 11) < 4 && ((ink >> 5) & 63) < 8 && (ink & 31) < 4)
            ink = RGB(55, 55, 55);
        png->grid[y][x] = ink;
    }
    memset(png->strip, 0, sizeof(png->strip));
}

static bool consume_pixels(png_t *png, const uint8_t *bytes, size_t size)
{
    const unsigned row_bytes = png->width * png->channels;
    while (size) {
        if (png->row == png->height)
            return false;
        uint8_t *current = png->rows + (png->row & 1) * (row_bytes + 1);
        const uint8_t *above = png->rows + ((png->row + 1) & 1) * (row_bytes + 1);
        const size_t take = size < row_bytes + 1 - png->column ? size : row_bytes + 1 - png->column;
        memcpy(current + png->column, bytes, take);
        png->column += take;
        bytes += take;
        size -= take;
        if (png->column != row_bytes + 1)
            continue;

        const unsigned filter = current[0];
        if (filter > 4)
            return false;
        for (unsigned i = 1; i <= row_bytes; ++i) {
            const int a = i > png->channels ? current[i - png->channels] : 0;
            const int b = above[i], c = i > png->channels ? above[i - png->channels] : 0;
            const int correction = filter == 0   ? 0
                                   : filter == 1 ? a
                                   : filter == 2 ? b
                                   : filter == 3 ? (a + b) / 2
                                                 : paeth(a, b, c);
            current[i] += correction;
        }
        for (unsigned x = 0; x < png->width; ++x) {
            const uint8_t *pixel = current + 1 + x * png->channels;
            const unsigned alpha = png->channels == 4 ? pixel[3] : 255;
            sample_t *bin = &png->strip[x * GRID_W / png->width];
            bin->alpha += alpha;
            bin->red += pixel[0] * alpha;
            bin->green += pixel[1] * alpha;
            bin->blue += pixel[2] * alpha;
        }
        const unsigned y = png->row * GRID_H / png->height;
        png->column = 0;
        ++png->row;
        if (png->row * GRID_H / png->height != y)
            finish_strip(png, y);
    }
    return true;
}

static bool inflate_idat(png_t *png, const uint8_t *input, size_t length)
{
    tinfl_status status = TINFL_STATUS_NEEDS_MORE_INPUT;
    do {
        if (png->done)
            return !length;
        size_t used = length, written = TINFL_LZ_DICT_SIZE - png->window_pos;
        uint8_t *output = png->window + png->window_pos;
        status = tinfl_decompress(&png->inflater, input, &used, png->window, output, &written,
                                  TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT);
        if (status < 0 || !consume_pixels(png, output, written))
            return false;
        if (!used && !written && status != TINFL_STATUS_DONE) {
            return !length && status == TINFL_STATUS_NEEDS_MORE_INPUT;
        }
        png->window_pos = (png->window_pos + written) & (TINFL_LZ_DICT_SIZE - 1);
        input += used;
        length -= used;
        png->done = status == TINFL_STATUS_DONE;
    } while (length || status == TINFL_STATUS_HAS_MORE_OUTPUT);
    return true;
}

static const char *read_chunks(FILE *file, png_t *png)
{
    const uint8_t png_signature[] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
    uint8_t header[8], data[512];
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, png_signature, sizeof(header))) {
        return "missing PNG signature";
    }
    while (fread(header, 1, sizeof(header), file) == sizeof(header)) {
        uint32_t length = be32(header);
        const bool ihdr = !memcmp(header + 4, "IHDR", 4), idat = !memcmp(header + 4, "IDAT", 4);
        const bool iend = !memcmp(header + 4, "IEND", 4);
        if (length > MAX_CHUNK || (!png->width && !ihdr))
            return "invalid PNG chunk header";
        uint32_t crc = esp_rom_crc32_le(0, header + 4, 4);
        if (ihdr) {
            if (png->width || length != 13 || fread(data, 1, 13, file) != 13)
                return "invalid IHDR";
            png->width = be32(data);
            png->height = be32(data + 4);
            if (!png->width || !png->height || png->width > MAX_SIDE || png->height > MAX_SIDE ||
                data[8] != 8 || (data[9] != 2 && data[9] != 6) || data[10] || data[11] || data[12]) {
                return "unsupported PNG dimensions, color type or interlace";
            }
            png->channels = data[9] == 6 ? 4 : 3;
            png->rows = calloc(2, 1 + png->width * png->channels);
            if (!png->rows)
                return "no memory for PNG rows";
            crc = esp_rom_crc32_le(crc, data, 13);
            length = 0;
        }
        if (iend && length != 0)
            return "invalid IEND";
        while (length) {
            const size_t take = length < sizeof(data) ? length : sizeof(data);
            if (fread(data, 1, take, file) != take)
                return "truncated PNG chunk";
            if (idat && !inflate_idat(png, data, take))
                return "invalid PNG compressed data or filters";
            crc = esp_rom_crc32_le(crc, data, take);
            length -= take;
        }
        if (fread(data, 1, 4, file) != 4 || be32(data) != crc)
            return "PNG chunk CRC mismatch";
        if (iend)
            return png->done && png->row == png->height ? NULL : "incomplete PNG pixel data";
    }
    return "missing PNG end";
}

static unsigned distance(uint16_t a, uint16_t b)
{
    const int red = (a >> 11) - (b >> 11);
    const int green = ((a >> 5) & 63) - ((b >> 5) & 63);
    const int blue = (a & 31) - (b & 31);
    return 3 * red * red + green * green + 2 * blue * blue;
}

static void pack_pixels(community_fish_t *fish, const uint16_t *pixels)
{
    enum { SIZE = AQUARIUM_SPRITE_WIDTH * AQUARIUM_SPRITE_HEIGHT };
    unsigned usage[SIZE] = {0};
    uint16_t colors[SIZE];
    unsigned count = 0, swatches = 1;
    memset(fish->palette, 0, sizeof(fish->palette));
    memset(fish->pixels, 0, sizeof(fish->pixels));
    for (unsigned p = 0; p < SIZE; ++p) {
        if (!pixels[p])
            continue;
        unsigned i = 0;
        while (i < count && colors[i] != pixels[p])
            ++i;
        if (i == count)
            colors[count++] = pixels[p];
        ++usage[i];
    }
    while (swatches < AQUARIUM_PALETTE && swatches <= count) {
        unsigned score = 0, best = 0;
        for (unsigned i = 0; i < count; ++i) {
            unsigned error = 8000;
            for (unsigned j = 1; j < swatches; ++j) {
                const unsigned delta = distance(colors[i], fish->palette[j]);
                if (delta < error)
                    error = delta;
            }
            if (error * usage[i] > score) {
                score = error * usage[i];
                best = i;
            }
        }
        if (!score)
            break;
        fish->palette[swatches++] = colors[best];
    }
    for (unsigned p = 0; p < SIZE; ++p) {
        if (!pixels[p])
            continue;
        unsigned best = 1;
        for (unsigned i = 2; i < swatches; ++i) {
            if (distance(pixels[p], fish->palette[i]) < distance(pixels[p], fish->palette[best]))
                best = i;
        }
        fish->pixels[p / 2] |= best << ((p & 1) * 4);
    }
}

static bool to_sprite(const png_t *png, bool left_facing, community_fish_t *fish)
{
    int left = GRID_W, right = -1, top = GRID_H, bottom = -1;
    for (int y = 0; y < GRID_H; ++y) {
        for (int x = 0; x < GRID_W; ++x) {
            if (!png->grid[y][x])
                continue;
            left = min_int(left, x);
            right = max_int(right, x);
            top = min_int(top, y);
            bottom = max_int(bottom, y);
        }
    }
    if (right < left)
        return false;
    const int cw = right - left + 1, ch = bottom - top + 1;
    const unsigned real_w = cw * png->width * GRID_H, real_h = ch * png->height * GRID_W;
    const int w = max_int(1, min_int(AQUARIUM_SPRITE_WIDTH, real_w * AQUARIUM_SPRITE_HEIGHT / real_h));
    const int h = max_int(1, min_int(AQUARIUM_SPRITE_HEIGHT, real_h * AQUARIUM_SPRITE_WIDTH / real_w));
    const int ox = (AQUARIUM_SPRITE_WIDTH - w) / 2, oy = (AQUARIUM_SPRITE_HEIGHT - h) / 2;
    uint16_t pixels[AQUARIUM_SPRITE_WIDTH * AQUARIUM_SPRITE_HEIGHT] = {0};
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int sx = (2 * x + 1) * cw / (2 * w);
            pixels[(oy + y) * AQUARIUM_SPRITE_WIDTH + ox + x] =
                png->grid[top + (2 * y + 1) * ch / (2 * h)][left + (left_facing ? cw - 1 - sx : sx)];
        }
    }
    pack_pixels(fish, pixels);
    for (unsigned i = 0; i < COMMUNITY_PIXELS; ++i) {
        if (fish->pixels[i])
            return true;
    }
    return false;
}

const char *community_png_read(FILE *file, bool left_facing, community_fish_t *fish)
{
    uint8_t *window = malloc(TINFL_LZ_DICT_SIZE);
    if (!window)
        return "no contiguous memory for 32 KiB PNG window";
    png_t *png = calloc(1, sizeof(*png));
    if (!png) {
        free(window);
        return "no memory for PNG decoder";
    }
    png->window = window;
    tinfl_init(&png->inflater);
    const char *error = read_chunks(file, png);
    if (!error && !to_sprite(png, left_facing, fish))
        error = "PNG has no visible sprite";
    free(png->rows);
    free(window);
    free(png);
    return error;
}
