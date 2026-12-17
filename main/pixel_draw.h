#pragma once

#include "aquarium.h"

#define RGB(r, g, b) ((uint16_t)((((r) & 248) << 8) | (((g) & 252) << 3) | ((b) >> 3)))
typedef struct {
    int x, y;
} point_t;

static inline int wave(unsigned phase)
{
    static const int8_t quarter[] = {0, 3, 6, 9, 12, 15, 18, 20, 23, 25, 27, 28, 30, 31, 31, 32, 32};
    const unsigned p = phase & 63;
    const unsigned x = p & 31;
    const int magnitude = quarter[x <= 16 ? x : 32 - x];
    return p < 32 ? magnitude : -magnitude;
}

static inline int magnitude(int value)
{
    return value < 0 ? -value : value;
}
static inline int min_int(int a, int b)
{
    return a < b ? a : b;
}
static inline int max_int(int a, int b)
{
    return a > b ? a : b;
}

static inline uint16_t blend(uint16_t base, uint16_t light, unsigned weight)
{
    const unsigned inv = 16 - weight;
    const unsigned r = (((base >> 11) * inv + (light >> 11) * weight) >> 4) << 11;
    const unsigned g = ((((base >> 5) & 63) * inv + ((light >> 5) & 63) * weight) >> 4) << 5;
    const unsigned b = ((base & 31) * inv + (light & 31) * weight) >> 4;
    return (uint16_t)(r | g | b);
}

static inline uint16_t terrain_light(uint16_t color, unsigned amount)
{
    return color ? blend(color, RGB(228, 239, 248), amount) : 0;
}

static inline void put(uint16_t dst[][AQUARIUM_WIDTH], int x, int y, uint16_t color)
{
    if ((unsigned)x < AQUARIUM_WIDTH && (unsigned)y < AQUARIUM_HEIGHT)
        dst[y][x] = color;
}

static inline void span(uint16_t dst[][AQUARIUM_WIDTH], int x0, int x1, int y, uint16_t color)
{
    if ((unsigned)y >= AQUARIUM_HEIGHT)
        return;
    x0 = max_int(x0, 0);
    x1 = min_int(x1, AQUARIUM_WIDTH - 1);
    for (int x = x0; x <= x1; ++x)
        dst[y][x] = color;
}

static inline void line(uint16_t dst[][AQUARIUM_WIDTH], point_t a, point_t b, uint16_t color)
{
    const int dx = magnitude(b.x - a.x), dy = -magnitude(b.y - a.y);
    const int sx = a.x < b.x ? 1 : -1, sy = a.y < b.y ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        put(dst, a.x, a.y, color);
        if (a.x == b.x && a.y == b.y)
            return;
        const int doubled = 2 * error;
        if (doubled >= dy) {
            error += dy;
            a.x += sx;
        }
        if (doubled <= dx) {
            error += dx;
            a.y += sy;
        }
    }
}

static inline int cross(point_t a, point_t b, point_t p)
{
    return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

static inline void triangle(uint16_t dst[][AQUARIUM_WIDTH], point_t a, point_t b, point_t c, uint16_t color)
{
    const int x0 = max_int(0, min_int(a.x, min_int(b.x, c.x)));
    const int x1 = min_int(AQUARIUM_WIDTH - 1, max_int(a.x, max_int(b.x, c.x)));
    const int y0 = max_int(0, min_int(a.y, min_int(b.y, c.y)));
    const int y1 = min_int(AQUARIUM_HEIGHT - 1, max_int(a.y, max_int(b.y, c.y)));
    const int area = cross(a, b, c);
    if (area == 0)
        return;
    const int sign = area > 0 ? 1 : -1;
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const point_t p = {x, y};
            if (sign * cross(a, b, p) >= 0 && sign * cross(b, c, p) >= 0 && sign * cross(c, a, p) >= 0) {
                dst[y][x] = color;
            }
        }
    }
}

static inline void ellipse(uint16_t dst[][AQUARIUM_WIDTH], int x, int y, int rx, int ry, uint16_t color)
{
    int edge = rx;
    const int h2 = ry * ry, w2 = rx * rx;
    for (int dy = 0; dy <= ry; ++dy) {
        while (edge > 0 && edge * edge * h2 + dy * dy * w2 > w2 * h2)
            --edge;
        span(dst, x - edge, x + edge, y - dy, color);
        if (dy != 0)
            span(dst, x - edge, x + edge, y + dy, color);
    }
}

static inline void crescent(uint16_t dst[][AQUARIUM_WIDTH], point_t center, point_t radius, point_t cut,
                            point_t cut_radius, uint16_t color)
{
    const int outer_x2 = radius.x * radius.x, outer_y2 = radius.y * radius.y;
    const int inner_x2 = cut_radius.x * cut_radius.x, inner_y2 = cut_radius.y * cut_radius.y;
    for (int dy = -radius.y; dy <= radius.y; ++dy) {
        for (int dx = -radius.x; dx <= radius.x; ++dx) {
            if (dx * dx * outer_y2 + dy * dy * outer_x2 > outer_x2 * outer_y2)
                continue;
            const int x = center.x + dx, y = center.y + dy;
            const int ix = x - cut.x, iy = y - cut.y;
            if (ix * ix * inner_y2 + iy * iy * inner_x2 > inner_x2 * inner_y2)
                put(dst, x, y, color);
        }
    }
}
