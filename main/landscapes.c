#include "landscapes.h"
#include "pixel_draw.h"

#include <string.h>

const landscape_settings_t landscape_defaults[LANDSCAPE_COUNT] = {
    {3, 3, 4, 5, 6, 5, 0, 3, 4, 4, {105, 246, 180}, {145, 105, 236}},
    {3, 3, 4, 6, 0, 5, 0, 0, 4, 4, {255, 178, 153}, {235, 47, 21}},
    {4, 4, 4, 5, 5, 4, 0, 3, 4, 4, {158, 89, 134}, {255, 201, 127}},
    {3, 1, 4, 5, 4, 4, 0, 3, 5, 3, {236, 208, 142}, {113, 190, 224}},
    {3, 7, 3, 6, 7, 4, 0, 3, 5, 6, {235, 119, 68}, {253, 199, 110}},
    {4, 6, 5, 5, 7, 4, 0, 3, 4, 4, {157, 145, 236}, {114, 222, 243}},
};

enum { ROUTE_TAP = 0, PRIMARY_ACTION, SECONDARY_ACTION, ROUTE_DRAW, UNIT = 16, EFFECTS = 4 };
typedef struct {
    point_t from, to;
    unsigned age;
    bool active;
} effect_t;
typedef struct {
    int front, velocity;
    bool active;
} train_t;

static struct {
    uint8_t scene;
    landscape_settings_t settings;
    unsigned tick, motion, next, hold, effect_index, route_time, gust_lease;
    int drift, wind, beam_x, beam_y;
    bool toggle, follow, route_active;
    point_t target, route_start, route_end;
    effect_t effects[EFFECTS];
    train_t trains[2];
} landscape_playback;
static aquarium_sprite_t sprites[LANDSCAPE_COUNT];
static bool has_sprite[LANDSCAPE_COUNT];

bool landscape_settings_valid(uint8_t scene, const landscape_settings_t *value)
{
    const uint8_t flag_limit = scene >= SCENE_TRAIN && scene <= SCENE_AUTUMN ? LANDSCAPE_TIME_MASK | 3 : 3;
    const bool flags = scene == SCENE_SPACE ? ((value->flags >> 2) & 3) <= 2 && (value->flags >> 4) <= 8
                                            : value->flags <= flag_limit;
    return value->speed >= 1 && value->speed <= 8 && value->amount <= 12 && value->size >= 1 &&
           value->size <= 8 && value->glow >= 1 && value->glow <= 8 && value->interval <= 15 &&
           value->detail <= 8 && value->style <= 2 && flags && value->extra <= 8 &&
           value->secondary_speed <= 8;
}

bool landscape_packet_valid(const uint8_t *packet, size_t length)
{
    if (length != 5 && length != 7)
        return false;
    const uint8_t scene = packet[1], action = packet[2];
    if (scene < LANDSCAPE_FIRST || scene >= LANDSCAPE_END || action > ROUTE_DRAW)
        return false;
    if (action == ROUTE_DRAW) {
        if (length != 7 || (scene != SCENE_AURORA && scene != SCENE_SPACE))
            return false;
    } else if (length != 5 || (scene == SCENE_TRAIN && action == ROUTE_TAP) ||
               (action == SECONDARY_ACTION && scene != SCENE_TRAIN && scene != SCENE_AUTUMN))
        return false;
    for (size_t i = 3; i < length; ++i)
        if (packet[i] >= AQUARIUM_WIDTH)
            return false;
    return true;
}

static void enter(uint8_t scene)
{
    if (landscape_playback.scene == scene)
        return;
    memset(&landscape_playback, 0, sizeof(landscape_playback));
    landscape_playback.scene = scene;
    if (scene >= LANDSCAPE_FIRST && scene < LANDSCAPE_END) {
        landscape_playback.settings = landscape_defaults[scene - LANDSCAPE_FIRST];
        landscape_playback.next = 12;
        landscape_playback.beam_x = 74;
        landscape_playback.beam_y = -32;
        landscape_playback.target = (point_t){60, 54};
    }
}

static unsigned hash(unsigned value)
{
    value ^= value >> 8;
    value *= 0x45d9f3b;
    return value ^ (value >> 16);
}

static point_t between(point_t a, point_t b, int progress, int total)
{
    return (point_t){a.x + (b.x - a.x) * progress / total, a.y + (b.y - a.y) * progress / total};
}

static void effect(point_t from, point_t to)
{
    effect_t *entry = &landscape_playback.effects[landscape_playback.effect_index++ % EFFECTS];
    *entry = (effect_t){.from = from, .to = to, .active = true};
}

static void meteor(point_t from)
{
    const int direction = from.x > 89 ? -1 : 1;
    effect(from, (point_t){from.x + direction * 34, from.y + 16});
}

static void depart(unsigned track)
{
    train_t *train = &landscape_playback.trains[track];
    if (!train->active)
        *train = (train_t){.front = -18 * UNIT, .velocity = 7, .active = true};
}

void landscape_play(const uint8_t *packet)
{
    const uint8_t scene = packet[1], action = packet[2];
    const point_t p = {packet[3], packet[4]};
    enter(scene);
    switch (scene) {
        case SCENE_AURORA:
            if (action == PRIMARY_ACTION)
                landscape_playback.hold = 60;
            else if (action == ROUTE_DRAW)
                effect(p, (point_t){packet[5], packet[6]});
            else
                meteor(p);
            break;
        case SCENE_JELLYFISH:
            if (action == PRIMARY_ACTION)
                landscape_playback.follow = !landscape_playback.follow;
            landscape_playback.target = p;
            landscape_playback.hold = 58;
            break;
        case SCENE_TRAIN:
            if (action == PRIMARY_ACTION)
                landscape_playback.toggle = !landscape_playback.toggle;
            else
                depart(1);
            break;
        case SCENE_LIGHTHOUSE:
            if (action == PRIMARY_ACTION)
                landscape_playback.toggle = !landscape_playback.toggle;
            else {
                landscape_playback.beam_x = p.x - 83;
                landscape_playback.beam_y = p.y - 50;
                landscape_playback.hold = 84;
            }
            break;
        case SCENE_AUTUMN:
            if (action == PRIMARY_ACTION)
                landscape_playback.gust_lease = 5 * AQUARIUM_FRAME_RATE;
            else if (action == SECONDARY_ACTION)
                landscape_playback.gust_lease = 0;
            else
                effect((point_t){p.x, max_int(91, p.y)}, p);
            break;
        case SCENE_SPACE:
            if (action == PRIMARY_ACTION)
                landscape_playback.hold = 30;
            else if (action == ROUTE_DRAW) {
                landscape_playback.route_active = true;
                landscape_playback.route_time = 0;
                landscape_playback.route_start = p;
                landscape_playback.route_end = (point_t){packet[5], packet[6]};
            } else
                meteor(p);
            break;
    }
}

void landscape_step(uint8_t scene, const landscape_settings_t settings[LANDSCAPE_COUNT])
{
    enter(scene);
    if (scene < LANDSCAPE_FIRST || scene >= LANDSCAPE_END)
        return;
    const landscape_settings_t *options = &settings[scene - LANDSCAPE_FIRST];
    if (landscape_playback.settings.interval != options->interval)
        landscape_playback.next = 12;
    landscape_playback.settings = *options;
    ++landscape_playback.tick;
    landscape_playback.motion += options->speed + (scene == SCENE_SPACE && landscape_playback.hold ? 7 : 0);
    if (landscape_playback.hold)
        --landscape_playback.hold;
    if (landscape_playback.next)
        --landscape_playback.next;
    if (!landscape_playback.next && options->interval) {
        landscape_playback.next = options->interval * AQUARIUM_FRAME_RATE;
        switch (scene) {
            case SCENE_AURORA:
            case SCENE_SPACE:
                meteor((point_t){15 + hash(landscape_playback.tick) % 87,
                                 7 + hash(landscape_playback.tick + 17) % 42});
                break;
            case SCENE_JELLYFISH:
                landscape_playback.target = (point_t){35 + hash(landscape_playback.tick) % 47,
                                                      36 + hash(landscape_playback.tick + 9) % 35};
                landscape_playback.hold = 42;
                break;
            case SCENE_TRAIN:
                depart(0);
                break;
            case SCENE_LIGHTHOUSE:
                landscape_playback.wind = 24;
                break;
            case SCENE_AUTUMN:
                landscape_playback.hold = 42;
                break;
        }
    }
    for (unsigned i = 0; i < EFFECTS; ++i) {
        effect_t *entry = &landscape_playback.effects[i];
        if (entry->active && ++entry->age > (scene == SCENE_AUTUMN ? 24 : 30))
            entry->active = false;
    }
    if (scene == SCENE_TRAIN) {
        const int stop = 65 * UNIT;
        for (unsigned i = 0; i < 2; ++i) {
            train_t *train = &landscape_playback.trains[i];
            if (!train->active)
                continue;
            const int cruise = 4 + options->speed * 4;
            const bool braking = landscape_playback.toggle && train->front <= stop;
            const int target =
                braking ? min_int(cruise, max_int(5, (stop - train->front) / (20 - options->secondary_speed)))
                        : cruise;
            if (train->velocity < target)
                ++train->velocity;
            if (train->velocity > target)
                train->velocity = max_int(target, train->velocity - 2);
            train->front += train->velocity;
            if (braking && train->front >= stop) {
                train->front = stop;
                train->velocity = 0;
            }
            if (train->front > (158 + 23 * options->amount) * UNIT)
                train->active = false;
        }
    } else if (scene == SCENE_LIGHTHOUSE) {
        if (landscape_playback.wind)
            --landscape_playback.wind;
    } else if (scene == SCENE_AUTUMN) {
        if (landscape_playback.gust_lease)
            --landscape_playback.gust_lease;
        const int strength =
            landscape_playback.gust_lease || landscape_playback.hold ? options->extra + 3 : 0;
        if (landscape_playback.wind < strength)
            ++landscape_playback.wind;
        if (landscape_playback.wind > strength)
            --landscape_playback.wind;
        landscape_playback.drift += (options->secondary_speed - 4) * (1 + landscape_playback.wind);
    } else if (scene == SCENE_SPACE && landscape_playback.route_active) {
        landscape_playback.route_time += options->speed + (landscape_playback.hold ? 8 : 0);
        if (landscape_playback.route_time > 160)
            landscape_playback.route_active = false;
    }
}

void landscape_set_sprite(uint8_t scene, const aquarium_sprite_t *sprite)
{
    if (scene < LANDSCAPE_FIRST || scene >= LANDSCAPE_END)
        return;
    const unsigned i = scene - LANDSCAPE_FIRST;
    has_sprite[i] = false;
    if (sprite) {
        for (unsigned y = 0; y < AQUARIUM_SPRITE_HEIGHT; ++y) {
            for (unsigned x = 0; x < AQUARIUM_SPRITE_WIDTH; ++x) {
                if (sprite->pixels[y][x]) {
                    sprites[i] = *sprite;
                    has_sprite[i] = true;
                    return;
                }
            }
        }
    }
}

static uint16_t rgb(const uint8_t triple[3])
{
    return RGB(triple[0], triple[1], triple[2]);
}

static bool stencil(aquarium_row_t *dst, uint8_t scene, point_t center, int width, int height, bool mirror)
{
    const unsigned i = scene - LANDSCAPE_FIRST;
    if (!has_sprite[i])
        return false;
    const aquarium_sprite_t *image = &sprites[i];
    uint16_t palette[16];
    for (unsigned c = 1; c < 16; ++c)
        palette[c] = rgb(image->palette[c]);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int sx = (mirror ? width - 1 - x : x) * AQUARIUM_SPRITE_WIDTH / width;
            const unsigned ink = image->pixels[y * AQUARIUM_SPRITE_HEIGHT / height][sx];
            if (ink)
                put(dst, center.x - width / 2 + x, center.y - height / 2 + y, palette[ink]);
        }
    }
    return true;
}

static void bank(aquarium_row_t *dst, const point_t *ridge, unsigned count, int bottom, uint16_t color)
{
    unsigned next = 1;
    for (int x = 0; x < AQUARIUM_WIDTH; ++x) {
        if (next + 1 < count && x > ridge[next].x)
            ++next;
        const point_t a = ridge[next - 1], b = ridge[next];
        const int top = a.y + (x - a.x) * (b.y - a.y) / (b.x - a.x);
        for (int y = top; y <= bottom; ++y)
            put(dst, x, y, color);
    }
}

static void stars(aquarium_row_t *dst, unsigned count, unsigned depth, unsigned seed)
{
    for (unsigned i = 0; i < count; ++i) {
        const unsigned p = hash(seed + i * 31);
        const int x = p % 120, y = (p >> 9) % depth;
        const unsigned light = 3 + (wave(landscape_playback.tick + i * 19) + 32) / 17 + (i % 13 == 0 ? 5 : 0);
        put(dst, x, y, blend(0, RGB(149, 174, 218), light));
    }
}

static void drifting_clouds(aquarium_row_t *dst, unsigned count, uint8_t time)
{
    const bool dawn = time == LANDSCAPE_SUNRISE, sunset = time == LANDSCAPE_SUNSET;
    const uint16_t top = dawn ? RGB(255, 222, 172) : sunset ? RGB(250, 185, 143) : RGB(248, 252, 255);
    const uint16_t shade = dawn ? RGB(171, 130, 168) : sunset ? RGB(168, 105, 145) : RGB(192, 220, 240);
    const uint16_t edge = dawn ? RGB(238, 167, 162) : sunset ? RGB(221, 139, 146) : RGB(229, 244, 252);
    for (unsigned i = 0; i < count; ++i) {
        const int run = 160;
        const int x = (int)((run + 16 + i * 36 - (landscape_playback.tick / (3 + i % 2)) % run) % run) - 19;
        const int y = 15 + i * 13 % 34, width = 8 + i % 3 * 3;
        ellipse(dst, x - width / 2, y + 1, width / 2 + 3, 3, shade);
        ellipse(dst, x + width / 2, y + 1, width / 2 + 4, 3, shade);
        ellipse(dst, x - 1, y - 2, width / 2 + 2, 5, top);
        ellipse(dst, x + 5, y - 1, 5, 4, top);
        span(dst, x - width + 2, x + width + 2, y + 2, edge);
    }
}

static void horizon_sun(aquarium_row_t *dst, point_t center, int radius, bool dawn)
{
    const int radius2 = radius * radius;
    const uint16_t base = dawn ? RGB(249, 156, 114) : RGB(245, 121, 102);
    const uint16_t crown = dawn ? RGB(255, 246, 196) : RGB(255, 239, 175);
    for (int dy = -radius; dy <= radius; ++dy) {
        int half = radius;
        while (half * half + dy * dy > radius2)
            --half;
        uint16_t color = blend(base, crown, 8 * (radius - dy) / radius);
        if (dy >= 2 && dy % 6 < 2)
            color = blend(color, RGB(178, 90, 133), 5);
        span(dst, center.x - half, center.x + half, center.y + dy, color);
    }
}

static void sun_reflection(aquarium_row_t *dst, point_t start, int rows, uint16_t water, bool dawn)
{
    for (int i = 0; i < rows; ++i) {
        const int half = 4 + i / 2 + i * 7 % 6;
        const int x = start.x + wave(landscape_playback.tick * 2 + i * 9) / 7;
        const uint16_t glint = blend(water, dawn ? RGB(255, 208, 154) : RGB(255, 174, 123), 5 + (i * 3 % 5));
        span(dst, x - half, x + half, start.y + i * 2, glint);
    }
}

static void meteors(aquarium_row_t *dst, const landscape_settings_t *o)
{
    const int duration = 25 - o->secondary_speed;
    for (unsigned i = 0; i < EFFECTS; ++i) {
        const effect_t *r = &landscape_playback.effects[i];
        if (!r->active || r->age >= (unsigned)duration)
            continue;
        const point_t tip = between(r->from, r->to, r->age, duration);
        const point_t tail = between(r->from, r->to, max_int(0, r->age - 8), duration);
        line(dst, tail, tip, RGB(110, 142, 183));
        put(dst, tip.x, tip.y, RGB(255, 237, 176));
    }
}

static void draw_aurora(aquarium_row_t *dst, const landscape_settings_t *o)
{
    const uint16_t a = rgb(o->primary), b = rgb(o->secondary);
    stars(dst, o->detail * 10, 87, 18);
    const int layers = min_int(6, o->amount);
    for (int l = 0; l < layers; ++l) {
        const uint16_t ink = blend(a, b, layers <= 1 ? 0 : (layers - 1 - l) * 16 / (layers - 1));
        for (int x = 0; x < 120; ++x) {
            const int curl = wave(x / 2 + landscape_playback.motion / 6 + l * (o->style == 1 ? 2 : 5)) / 3;
            const int bent = wave(x + l * 4 - landscape_playback.motion / 9) / (o->style == 2 ? 3 : 7);
            const int base = 40 + (l - layers / 2) * 5 + curl + bent;
            const int width = 4 + o->size * 2 + wave(x + l * 8 + landscape_playback.motion / 5) / 9;
            for (int dy = 0; dy < width; ++dy) {
                if (dy > 1 && ((x + dy * 3 + l) % 6) < 2)
                    continue;
                const int y = base - dy;
                const int strength = (o->glow + 5 + (landscape_playback.hold ? 3 : 0)) * (width - dy) / width;
                if ((unsigned)y < 120 && strength >= 2)
                    dst[y][x] = blend(dst[y][x], ink, strength);
            }
        }
    }
    if (o->flags & 1) {
        static const point_t skyline[] = {{0, 92},  {14, 79}, {27, 86},  {43, 69}, {56, 88},
                                          {66, 78}, {81, 87}, {101, 69}, {119, 90}};
        static const point_t shore[] = {{0, 107}, {20, 98},  {44, 99}, {55, 107},
                                        {79, 98}, {106, 95}, {119, 99}};
        if (!stencil(dst, SCENE_AURORA, (point_t){60, 85}, 120, 42, false)) {
            bank(dst, skyline, 9, 119, RGB(67, 87, 119));
            triangle(dst, (point_t){34, 79}, (point_t){43, 69}, (point_t){51, 82}, RGB(171, 199, 230));
            triangle(dst, (point_t){90, 79}, (point_t){101, 69}, (point_t){111, 81}, RGB(151, 185, 225));
            line(dst, (point_t){43, 70}, (point_t){44, 80}, RGB(185, 210, 232));
            line(dst, (point_t){100, 71}, (point_t){102, 79}, RGB(189, 215, 234));
        }
        bank(dst, shore, 7, 119, RGB(33, 56, 83));
    }
    if (o->flags & 2) {
        for (int i = 0; i < o->extra * 3; ++i) {
            const int y = 105 + i * 7 % 14, x = i * 19 % 118 + wave(landscape_playback.tick + i * 4) / 11;
            span(dst, x, x + 2 + i % 9, y, blend(RGB(34, 58, 86), i % 2 ? a : b, 4 + i % 4));
        }
    }
    meteors(dst, o);
}

static void jelly_tentacles(aquarium_row_t *dst, point_t base, int radius, int rest_radius, unsigned pulse,
                            const landscape_settings_t *o, uint16_t red, uint16_t rim, unsigned depth)
{
    const unsigned count = 3 + o->extra;
    const uint16_t shade = blend(0, red, 7 + depth / 2);
    const uint16_t thread = blend(shade, red, 5);
    const uint16_t fold = blend(red, rim, 3);
    for (unsigned i = 0; i < count; ++i) {
        const int offset = (int)(2 * i) - (int)count + 1;
        const bool ribbon = magnitude(offset) <= 3;
        const int length = max_int(5, rest_radius * (9 + o->detail) * (12 + (int)(i * 3 % 5)) / 96);
        const int root = base.x + offset * radius / ((int)count + 2);
        const int spread = offset * rest_radius / ((int)count + 1);
        const unsigned phase = pulse + i * 7;
        point_t previous = {root, base.y - 2};
        for (int down = 1; down <= length; ++down) {
            // Delaying the pulse down the strand makes the tips follow the bell.
            const int sway = wave(phase - down * 64 / length) * (rest_radius + 2) * down / (45 * length);
            const int fan = (spread * (36 + wave(pulse - down * 32 / length)) * down) / (48 * length);
            const point_t current = {root + sway + fan, base.y - 2 + down};
            if (ribbon && rest_radius >= 9) {
                const int curl = wave(phase + 6 - down * 78 / length);
                const int remaining = length - down;
                const int taper = remaining + min_int(remaining, length / 6);
                const int half = rest_radius * taper * (42 + curl) / (174 * length);
                const int from = min_int(previous.x, current.x) - half;
                const int to = max_int(previous.x, current.x) + half;
                span(dst, from, to, current.y, shade);
                span(dst, current.x - half / 2, current.x + half / 2, current.y, red);
                if (half > 1)
                    put(dst, current.x + (curl > 0 ? 1 : -1) * (half - 1), current.y, fold);
            } else {
                line(dst, previous, current, down < length * 3 / 4 ? thread : shade);
            }
            previous = current;
        }
    }
}

static void jelly_bell(aquarium_row_t *dst, point_t base, int radius, int height,
                       const landscape_settings_t *o, uint16_t pink, uint16_t red, uint16_t rim)
{
    const uint16_t shadow = blend(pink, RGB(104, 51, 74), 8);
    const uint16_t milk = blend(pink, rim, 6);
    const uint16_t petal = blend(red, pink, 4);
    const int scallops = o->style == 2 ? 7 : 5;
    for (int i = 0; i < scallops; ++i) {
        const int x = base.x + (2 * i + 1 - scallops) * radius / scallops;
        ellipse(dst, x, base.y, max_int(1, radius / scallops + 1), max_int(1, height / 5),
                i & 1 ? petal : blend(petal, shadow, 5));
    }
    const int height2 = height * height, radius2 = radius * radius;
    int half = 0;
    for (int dy = 0; dy <= height; ++dy) {
        const int rise = height - dy;
        const int limit = (height2 - rise * rise) * radius2;
        while ((half + 1) * (half + 1) * height2 <= limit)
            ++half;
        const int y = base.y - height + dy;
        const int light = 15 - dy * 6 / height;
        const uint16_t body = blend(shadow, milk, light);
        span(dst, base.x - half, base.x + half, y, body);
        if (half > 1) {
            const int highlight = half * (7 + dy * 4 / height) / 16;
            span(dst, base.x - half + 1, base.x - half + highlight, y, blend(body, rim, 7));
            put(dst, base.x - half, y, blend(pink, rim, 9));
            put(dst, base.x + half, y, blend(body, rim, 5));
            for (int rib = -2; rib <= 2 && half >= 4; ++rib) {
                const int x = base.x + half * (rib * 6 - 1) / 16;
                put(dst, x, y, blend(body, rim, rib == -1 ? 10 : 5));
            }
        } else {
            put(dst, base.x, y, rim);
        }
        if (dy == height && half > 1) {
            for (int x = -half; x <= half; ++x) {
                if ((x + half) % max_int(2, 2 * radius / scallops) < 2)
                    put(dst, base.x + x, y, petal);
            }
        }
    }
}

static void draw_jellyfish(aquarium_row_t *dst, const landscape_settings_t *o)
{
    const uint16_t a = rgb(o->primary), b = rgb(o->secondary);
    if (o->flags & 2) {
        for (unsigned i = 0; i < 38; ++i) {
            const unsigned p = hash(798 + i);
            put(dst, p % 120, 119 - ((p >> 8) + landscape_playback.motion / (3 + i % 3)) % 120,
                blend(0, RGB(104, 209, 195), 3 + i % 4));
        }
    }
    if (o->flags & 1) {
        for (int i = 0; i < 13; ++i) {
            const int x = i * 31 % 120, y = 119 - i * 7 % 21;
            const point_t tip = {x + wave(landscape_playback.motion / 7 + i * 8) / 8, y};
            line(dst, (point_t){x, 119}, tip, RGB(18, 54, 51));
        }
    }
    static const point_t anchors[] = {{45, 50}, {101, 24}, {108, 87}};
    static const int scales[] = {16, 9, 4};
    for (int j = (int)o->amount - 1; j >= 0; --j) {
        const unsigned drift = landscape_playback.motion / 6 + j * 23;
        const unsigned pulse = landscape_playback.tick * (2 + o->secondary_speed) / 6 + j * 19;
        const int scale = j < 3 ? scales[j] : 5 + j % 4;
        const point_t anchor = j < 3 ? anchors[j] : (point_t){14 + j * 34 % 93, 18 + j * 19 % 65};
        const int rest_radius = (13 + o->size * 2) * scale / 16;
        const int x0 = anchor.x + wave(drift) / 6;
        const int y0 = anchor.y + wave(drift + 13) / 10 - wave(pulse - 9) * scale / 145;
        const bool respond =
            (landscape_playback.hold || landscape_playback.follow) &&
            (landscape_playback.follow ||
             magnitude(x0 - landscape_playback.target.x) + magnitude(y0 - landscape_playback.target.y) < 54);
        const int follow = landscape_playback.follow ? 7 : 0;
        const int rise = min_int(landscape_playback.hold, 58 - landscape_playback.hold) / 2;
        const int compression = wave(pulse);
        const int radius = max_int(3, rest_radius + compression * rest_radius / 146);
        const int height =
            max_int(3, rest_radius * (o->style == 1 ? 6 : 5) / 5 - compression * rest_radius / 240);
        const point_t base = {
            x0 + (landscape_playback.target.x - x0) * follow / 16,
            y0 + (landscape_playback.target.y - y0) * follow / 19 - (respond ? rise : 0),
        };
        const unsigned light = min_int(16, 6 + scale / 5 + o->glow + (respond ? 2 : 0));
        const uint16_t pink = blend(0, a, light);
        const uint16_t red = blend(0, b, light);
        const uint16_t rim = blend(pink, blend(0, RGB(255, 244, 216), light), 5 + o->glow / 2);
        jelly_tentacles(dst, base, radius, rest_radius, pulse, o, red, rim, scale / 3);
        if (!stencil(dst, SCENE_JELLYFISH, (point_t){base.x, base.y - height / 2}, radius * 2 + 1, height + 3,
                     false)) {
            jelly_bell(dst, base, radius, height, o, pink, red, rim);
        }
    }
}

static void draw_train(aquarium_row_t *dst, const landscape_settings_t *o, bool show_clouds)
{
    const uint16_t metal = rgb(o->primary), lamp = rgb(o->secondary);
    const uint8_t time = o->flags & LANDSCAPE_TIME_MASK;
    const bool day = time == LANDSCAPE_DAY, dawn = time == LANDSCAPE_SUNRISE, night = !time;
    const bool twilight = dawn || time == LANDSCAPE_SUNSET;
    const uint16_t water = day        ? RGB(94, 155, 181)
                           : dawn     ? RGB(93, 123, 156)
                           : twilight ? RGB(106, 87, 132)
                                      : RGB(35, 54, 80);
    const uint16_t stone = day        ? RGB(167, 162, 146)
                           : dawn     ? RGB(166, 133, 134)
                           : twilight ? RGB(146, 104, 119)
                                      : RGB(89, 87, 116);
    const uint16_t edge = day        ? RGB(227, 215, 187)
                          : dawn     ? RGB(240, 200, 160)
                          : twilight ? RGB(235, 169, 148)
                                     : RGB(150, 136, 155);
    const uint16_t arch = day        ? RGB(91, 126, 137)
                          : dawn     ? RGB(97, 101, 129)
                          : twilight ? RGB(89, 73, 113)
                                     : RGB(42, 59, 85);
    const uint16_t facade = day        ? RGB(130, 163, 182)
                            : dawn     ? RGB(138, 106, 144)
                            : twilight ? RGB(117, 77, 120)
                                       : RGB(41, 52, 77);
    const uint16_t unlit = day ? RGB(141, 146, 174) : twilight ? RGB(117, 72, 105) : RGB(45, 43, 66);
    const point_t sun = dawn ? (point_t){34, 57} : (point_t){82, 63};
    if (twilight)
        horizon_sun(dst, sun, dawn ? 17 : 21, dawn);
    if (night)
        stars(dst, 26, 82, 74);
    else if (show_clouds)
        drifting_clouds(dst, 4, time);
    if (night && (o->flags & 1)) {
        crescent(dst, (point_t){94, 19}, (point_t){7, 7}, (point_t){97, 16}, (point_t){7, 6},
                 RGB(168, 193, 221));
    }
    for (int i = 0; i < o->extra * 2; ++i) {
        const int x = i * 9 - 5, top = 84 - i * 17 % 22;
        for (int y = top; y < 112; ++y)
            span(dst, x, x + 8, y, facade);
        for (int y = top + 3; y < 103; y += 5)
            put(dst, x + 3, y, day ? RGB(198, 219, 226) : blend(0, lamp, 5));
    }
    for (int y = 86; y < 120; ++y)
        span(dst, 0, 119, y, water);
    const int arches = max_int(2, 2 + o->detail / 2);
    const int bay = 120 / arches;
    for (int y = 89; y < 113; ++y)
        span(dst, 0, 119, y, stone);
    for (int i = 0; i < arches; ++i) {
        const int x = bay * i + bay / 2, radius = max_int(3, bay / 2 - 5);
        ellipse(dst, x, 105, radius + 1, 10, edge);
        ellipse(dst, x, 106, radius, 10, arch);
        for (int y = 106; y < 115; ++y)
            span(dst, x - radius, x + radius, y, arch);
    }
    span(dst, 0, 119, 86, edge);
    span(dst, 0, 119, 88, terrain_light(stone, 2));
    if (twilight)
        sun_reflection(dst, (point_t){sun.x, 115}, 3, water, dawn);
    for (int x = 1; x < 120; x += 8) {
        line(dst, (point_t){x, 76}, (point_t){x, 85}, blend(stone, arch, 5));
    }
    span(dst, 0, 119, 76, blend(stone, edge, 6));
    line(dst, (point_t){70, 70}, (point_t){70, 85}, RGB(98, 91, 112));
    put(dst, 70, 71, landscape_playback.toggle ? RGB(255, 74, 81) : RGB(95, 237, 158));
    if (landscape_playback.trains[1].active) {
        line(dst, (point_t){50, 60}, (point_t){50, 67}, RGB(98, 91, 112));
        put(dst, 50, 61, landscape_playback.toggle ? RGB(255, 74, 81) : RGB(95, 237, 158));
    }
    for (unsigned track = 0; track < 2; ++track) {
        const train_t *train = &landscape_playback.trains[track];
        if (!train->active)
            continue;
        const int width = 9 + o->size, y = track == 0 ? 76 : 66;
        for (int i = 0; i < o->amount; ++i) {
            const int x0 = train->front / UNIT - i * (width + 2);
            const int x = track == 0 ? x0 : 119 - x0;
            const uint16_t paint = blend(unlit, metal, track ? 7 : 11);
            if (!stencil(dst, SCENE_TRAIN, (point_t){x, y + 3}, width, 9, track != 0)) {
                for (int row = 0; row < 9; ++row) {
                    const int cut = row == 0 && o->style == 0                 ? 1
                                    : (row == 0 || row == 8) && o->style == 1 ? 2
                                                                              : 0;
                    span(dst, x - width / 2 + cut, x + width / 2 - cut, y + row, paint);
                }
                span(dst, x - width / 2 + 1, x + width / 2 - 1, y + 7, metal);
                for (int col = x - width / 2 + 2; col < x + width / 2 - 1; col += 4) {
                    const uint16_t glass = day ? blend(lamp, RGB(156, 217, 240), 7) : lamp;
                    span(dst, col, col + 2, y + 3, blend(day ? edge : 0, glass, 7 + o->glow));
                    span(dst, col, col + 2, y + 4, blend(paint, glass, 5 + o->glow));
                }
            }
            put(dst, x - 3, y + 9, RGB(109, 111, 137));
            put(dst, x + 3, y + 9, RGB(109, 111, 137));
            if (i == 0)
                put(dst, x + (track ? -1 : 1) * (width / 2 + 1), y + 5, lamp);
            if (o->flags & 2)
                span(dst, x - 3, x + 3, 115 + i % 4, blend(0, lamp, 4 + o->glow / 3));
        }
    }
}

static void draw_lighthouse(aquarium_row_t *dst, const landscape_settings_t *o, bool show_clouds)
{
    const uint16_t lamp = rgb(o->primary), sea = rgb(o->secondary);
    const point_t lens = {83, 50};
    const uint8_t time = o->flags & LANDSCAPE_TIME_MASK;
    const bool day = time == LANDSCAPE_DAY, dawn = time == LANDSCAPE_SUNRISE;
    const bool twilight = dawn || time == LANDSCAPE_SUNSET;
    const uint16_t water_base = day        ? RGB(42, 108, 146)
                                : dawn     ? RGB(77, 104, 139)
                                : twilight ? RGB(108, 75, 120)
                                           : RGB(31, 53, 82);
    const uint16_t water = blend(water_base, sea, day ? 6 : 3);
    const point_t sun = dawn ? (point_t){51, 72} : (point_t){32, 73};
    if (twilight)
        horizon_sun(dst, sun, dawn ? 15 : 18, dawn);
    if (!time)
        stars(dst, 28, 76, 38);
    else if (show_clouds)
        drifting_clouds(dst, 5, time);
    if (!landscape_playback.toggle) {
        int dx = landscape_playback.beam_x, dy = landscape_playback.beam_y;
        if ((o->flags & 1) && !landscape_playback.hold) {
            const unsigned phase = landscape_playback.motion / 12;
            dx = wave(phase + 16) * 3;
            dy = wave(phase) - 16;
        }
        const int norm = max_int(1, max_int(magnitude(dx), magnitude(dy)));
        const int reach = 33 + o->extra * 10;
        const int spread = 2 + o->size * 2;
        const int ambient = day ? 2 : twilight ? 1 : 0;
        for (int advance = 1; advance <= reach; ++advance) {
            const int cx = lens.x + dx * advance / norm, cy = lens.y + dy * advance / norm;
            const int width = advance * spread / reach;
            for (int w = -width; w <= width; ++w) {
                if ((advance + w * 3) % 4 == 0)
                    continue;
                const int x = cx - dy * w / norm, y = cy + dx * w / norm;
                if ((unsigned)x >= 120 || (unsigned)y >= 120)
                    continue;
                const int power =
                    max_int(2, (4 + o->glow - ambient) * (reach - advance / 2) / reach - magnitude(w) / 5);
                dst[y][x] = blend(dst[y][x], lamp, power);
            }
        }
    }
    for (int y = 91; y < 120; ++y)
        span(dst, 0, 119, y, water);
    for (unsigned i = 0; i < 64; ++i) {
        const unsigned p = hash(i * 83);
        const int x = (p + landscape_playback.motion / (6 + i % 4)) % 120;
        const int y = 92 + ((p >> 9) % 26) +
                      wave(landscape_playback.tick + i * 2) * (o->detail + landscape_playback.wind / 9) / 100;
        span(dst, x, x + 1 + i % 7, y, blend(water, day ? RGB(211, 241, 252) : sea, 4 + i % 5));
    }
    if (twilight)
        sun_reflection(dst, (point_t){sun.x, 92}, 13, water, dawn);
    static const point_t rock[] = {{0, 119}, {56, 119}, {69, 104}, {82, 91}, {94, 92}, {106, 98}, {119, 95}};
    const uint16_t shore = day        ? RGB(136, 145, 137)
                           : dawn     ? RGB(137, 115, 126)
                           : twilight ? RGB(130, 96, 123)
                                      : RGB(69, 87, 109);
    bank(dst, rock, 7, 116, shore);
    for (int y = 56; y < 95; ++y) {
        const int side = o->style == 1 ? 5 : 4 + (y - 56) / 13;
        const uint16_t paint = o->style != 2 && (y / 7) % 3 == 0 ? RGB(177, 97, 113) : RGB(158, 180, 193);
        const uint16_t wall =
            terrain_light(twilight ? blend(paint, RGB(255, 181, 136), 5) : paint, day ? 6 : 2);
        span(dst, 83 - side, 83 + side, y, wall);
        span(dst, 85, 83 + side, y, blend(0, wall, 10));
    }
    triangle(dst, (point_t){74, 47}, (point_t){83, 39}, (point_t){92, 47}, RGB(157, 91, 114));
    for (int y = 48; y <= 55; ++y)
        span(dst, 77, 89, y, RGB(58, 76, 92));
    for (int y = 49; y <= 53; ++y)
        span(dst, 80, 86, y, landscape_playback.toggle ? RGB(34, 46, 61) : lamp);
    if ((o->flags & 2) && !landscape_playback.toggle) {
        for (int i = 0; i < 7; ++i) {
            const int x = 80 + wave(landscape_playback.tick * 2 + i * 8) / 8;
            span(dst, x - i / 2, x + i / 2, 108 + i, blend(water, lamp, 6 - i / 2));
        }
    }
    for (int i = 0; i < o->amount; ++i) {
        const int x = 8 + (i * 26 + landscape_playback.motion * (o->secondary_speed + 2) / 38) % 61;
        const int y = 96 + i * 9 % 16 + wave(landscape_playback.tick * 2 + i * 13) / 15;
        if (stencil(dst, SCENE_LIGHTHOUSE, (point_t){x, y - 3}, 15, 10, false))
            continue;
        triangle(dst, (point_t){x, y - 9}, (point_t){x, y - 1}, (point_t){x + 5, y - 1}, RGB(153, 195, 216));
        span(dst, x - 5, x + 6, y, blend(RGB(107, 89, 79), lamp, 8));
    }
}

static void draw_autumn(aquarium_row_t *dst, const landscape_settings_t *o, bool show_clouds)
{
    const uint16_t palette = rgb(o->primary), lamp = rgb(o->secondary);
    const uint8_t time = o->flags & LANDSCAPE_TIME_MASK;
    const bool day = time == LANDSCAPE_DAY, dawn = time == LANDSCAPE_SUNRISE;
    const bool twilight = dawn || time == LANDSCAPE_SUNSET;
    const uint16_t pool = day        ? RGB(76, 145, 160)
                          : dawn     ? RGB(84, 125, 146)
                          : twilight ? RGB(100, 79, 122)
                                     : RGB(44, 75, 96);
    const uint16_t meadow = day        ? RGB(126, 151, 107)
                            : dawn     ? RGB(126, 128, 83)
                            : twilight ? RGB(116, 95, 78)
                                       : RGB(57, 70, 87);
    const uint16_t bark = day ? RGB(159, 108, 77) : twilight ? RGB(154, 99, 78) : RGB(118, 79, 77);
    static const point_t ridge[] = {{0, 93}, {18, 88}, {35, 96}, {51, 102}, {77, 104}, {91, 94}, {119, 90}};
    const point_t sun = dawn ? (point_t){93, 70} : (point_t){73, 77};
    if (twilight)
        horizon_sun(dst, sun, dawn ? 13 : 17, dawn);
    if (time && show_clouds)
        drifting_clouds(dst, 3, time);
    bank(dst, ridge, 7, 119, meadow);
    for (int y = 106; y < 120; ++y)
        span(dst, 0, 119, y, pool);
    for (unsigned i = 0; i < 13; ++i) {
        const int x = i * 27 % 119 + wave(landscape_playback.tick + i * 7) / 11;
        span(dst, x, x + 2 + i % 6, 108 + i * 5 % 12, terrain_light(pool, 3 + i % 3));
    }
    if (twilight)
        sun_reflection(dst, (point_t){sun.x, 107}, 6, pool, dawn);
    if (o->flags & 1) {
        line(dst, (point_t){13, 104}, (point_t){22, 38}, terrain_light(bark, 2));
        line(dst, (point_t){15, 104}, (point_t){22, 37}, bark);
        line(dst, (point_t){22, 45}, (point_t){45, 28}, bark);
        line(dst, (point_t){18, 62}, (point_t){65, 40}, bark);
        line(dst, (point_t){23, 45}, (point_t){8, 24}, bark);
        for (unsigned i = 0; i < 154; ++i) {
            const unsigned p = hash(3421 + i * 13);
            const int x = p % 81, arc = wave(x * 32 / 81) / 4 + 8;
            const int y =
                34 + (int)((p >> 11) % (2 * arc)) - arc + wave(x + landscape_playback.wind * 2) / 10;
            const uint16_t tone = o->style == 2 ? RGB(249, 191, 76) : palette;
            span(dst, x, x + i % 3, y, blend(day ? terrain_light(tone, 4) : tone, RGB(96, 46, 88), i % 10));
        }
    }
    if (o->flags & 2) {
        triangle(dst, (point_t){90, 91}, (point_t){101, 84}, (point_t){111, 91}, RGB(95, 105, 128));
        for (int y = 91; y < 100; ++y)
            span(dst, 94, 108, y, RGB(65, 70, 92));
        for (int y = 92; y < 97; ++y)
            span(dst, 98, 104, y, blend(0, lamp, 8 + o->glow));
        for (int y = 99; y < 107; ++y)
            span(dst, 99, 103, y, RGB(113, 106, 120));
        for (int y = 110; y < 118; y += 2)
            span(dst, 96 - (y - 110) / 2, 105 + (y - 110) / 2, y, blend(0, lamp, 4 + o->glow / 3));
    }
    for (int i = 0; i < o->amount * 3; ++i) {
        const unsigned p = hash(85 + i * 33);
        const int x = ((int)(p % 120) + (landscape_playback.drift / 14) % 120 + 120 +
                       wave(landscape_playback.motion / 7 + i * 3) / 7) %
                      120;
        const int y = ((p >> 9) + landscape_playback.motion / (12 + i % 6)) % 116;
        const uint16_t leaf = o->style == 2 || (o->style == 0 && (i & 1)) ? RGB(238, 170, 83) : palette;
        const int width = 1 + o->size / 3;
        if (stencil(dst, SCENE_AUTUMN, (point_t){x, y}, width * 2 + 2, width + 1, i & 1))
            continue;
        line(dst, (point_t){x, y},
             (point_t){x + width - 1, y + (wave(landscape_playback.motion + i * 4) > 0)}, leaf);
    }
    for (unsigned i = 0; i < EFFECTS; ++i) {
        const effect_t *r = &landscape_playback.effects[i];
        if (!r->active)
            continue;
        const int spread = 2 + r->age * (o->detail + 3) / 12;
        const uint16_t light = blend(pool, lamp, 9 - r->age / 3);
        for (unsigned p = 0; p < 64; p += 2) {
            put(dst, r->from.x + wave(p) * spread / 32, r->from.y + wave(p + 16) * spread / 80, light);
        }
    }
}

static void ring(aquarium_row_t *dst, point_t center, int radius, int tilt, bool front, uint16_t color)
{
    const unsigned start = front ? 0 : 32;
    for (int band = 0; band < 4; ++band) {
        const int wide = radius + 9 + band * 2;
        const uint16_t ink = blend(0, color, 8 + band + (front ? 3 : 0));
        point_t previous = {0};
        for (unsigned p = start; p <= start + 32; ++p) {
            const int x = wave(p + 16) * wide;
            const int y = wave(p) * (radius / 3 + band + 1);
            const int px = (x * wave(tilt + 16) - y * wave(tilt)) / 1024;
            const int py = (x * wave(tilt) + y * wave(tilt + 16)) / 1024;
            const point_t current = {center.x + px, center.y + py};
            if (p != start)
                line(dst, previous, current, ink);
            previous = current;
        }
    }
}

static void draw_space(aquarium_row_t *dst, const landscape_settings_t *o)
{
    const uint16_t fill = rgb(o->primary), exhaust = rgb(o->secondary);
    const int radius = 11 + o->size * 2, tilt = (int)o->detail * 2 - 10;
    const point_t planet = {43, 49};
    const int brightness = (o->flags >> 4) ? o->flags >> 4 : 5;
    const unsigned backdrop = (o->flags >> 2) & 3;
    stars(dst, o->amount * 10, 120, 109);
    if (backdrop) {
        const int height = 20 + wave(landscape_playback.tick / 2) / 16;
        ellipse(dst, 101, height, 7, 7, RGB(86, 103, 140));
        ellipse(dst, 99, height - 2, 5, 5, RGB(152, 167, 193));
        put(dst, 98, height + 1, RGB(120, 135, 168));
        if (backdrop == 2) {
            const point_t distant = {104, 79};
            ring(dst, distant, 10, -5, false, RGB(114, 118, 147));
            ellipse(dst, distant.x, distant.y, 10, 10, RGB(135, 87, 109));
            ellipse(dst, distant.x - 2, distant.y - 2, 7, 7, RGB(195, 137, 147));
            ring(dst, distant, 10, -5, true, RGB(147, 136, 168));
        }
    }
    const uint16_t ring_color = blend(0, fill, 8 + brightness);
    if (o->flags & 1)
        ring(dst, planet, radius, tilt, false, ring_color);
    ellipse(dst, planet.x, planet.y, radius, radius, blend(0, fill, 3 + brightness));
    ellipse(dst, planet.x - radius / 5, planet.y - radius / 6, radius * 4 / 5, radius * 4 / 5,
            blend(0, fill, 8 + brightness));
    for (int dy = -radius + 2; dy < radius; dy += 4 + o->style) {
        const int dx = radius - dy * dy / radius;
        const uint16_t stripe =
            blend(0, blend(fill, RGB(117, 145, 213), 3 + (dy + radius) % 5), 7 + brightness);
        line(dst, (point_t){planet.x - dx, planet.y + dy + dx / 6},
             (point_t){planet.x + dx, planet.y + dy - dx / 6}, stripe);
    }
    if (o->flags & 1)
        ring(dst, planet, radius, tilt, true, ring_color);
    point_t ship = {80, 87}, tail = {66, 91};
    const unsigned phase = landscape_playback.motion / 8;
    if (landscape_playback.route_active) {
        ship = between(landscape_playback.route_start, landscape_playback.route_end,
                       min_int(160, landscape_playback.route_time), 160);
        tail = between(landscape_playback.route_start, landscape_playback.route_end,
                       max_int(0, (int)landscape_playback.route_time - 26), 160);
    } else if (o->flags & 2) {
        ship = (point_t){57 + wave(phase + 16) * 37 / 32, 60 + wave(phase) * 33 / 32};
        tail = (point_t){57 + wave(phase + 10) * 37 / 32, 60 + wave(phase - 6) * 33 / 32};
    }
    const int direction = ship.x >= tail.x ? 1 : -1;
    const int trail = o->extra * 2 + (landscape_playback.hold ? 8 : 0);
    const point_t start = {ship.x - direction * trail, tail.y + 2};
    line(dst, start, ship, blend(0, exhaust, 4 + o->glow));
    if (landscape_playback.hold)
        line(dst, (point_t){start.x, start.y + 2}, (point_t){ship.x, ship.y + 2}, exhaust);
    if (!stencil(dst, SCENE_SPACE, ship, 22, 14, direction < 0)) {
        const point_t nose = {ship.x + 10 * direction, ship.y - 4};
        const point_t top = {ship.x - 5 * direction, ship.y - 4};
        const point_t bottom = {ship.x - 6 * direction, ship.y + 6};
        triangle(dst, nose, top, bottom, RGB(146, 170, 213));
        line(dst, nose, top, RGB(225, 233, 255));
        line(dst, (point_t){ship.x + 3 * direction, ship.y - 3}, ship, exhaust);
        put(dst, bottom.x, bottom.y, exhaust);
    }
    meteors(dst, o);
}

void landscape_draw(aquarium_row_t *pixels, uint8_t scene, bool show_clouds, int sky_override)
{
    if (scene < LANDSCAPE_FIRST || scene >= LANDSCAPE_END)
        return;
    const landscape_settings_t *o = scene == landscape_playback.scene
                                        ? &landscape_playback.settings
                                        : &landscape_defaults[scene - LANDSCAPE_FIRST];
    landscape_settings_t light;
    if (sky_override >= 0) {
        static const uint8_t times[] = {LANDSCAPE_SUNRISE, LANDSCAPE_SUNSET, 0, LANDSCAPE_DAY};
        light = *o;
        light.flags = (light.flags & ~LANDSCAPE_TIME_MASK) | times[sky_override];
        o = &light;
    }
    switch (scene) {
        case SCENE_AURORA:
            draw_aurora(pixels, o);
            break;
        case SCENE_JELLYFISH:
            draw_jellyfish(pixels, o);
            break;
        case SCENE_TRAIN:
            draw_train(pixels, o, show_clouds);
            break;
        case SCENE_LIGHTHOUSE:
            draw_lighthouse(pixels, o, show_clouds);
            break;
        case SCENE_AUTUMN:
            draw_autumn(pixels, o, show_clouds);
            break;
        case SCENE_SPACE:
            draw_space(pixels, o);
            break;
    }
}
