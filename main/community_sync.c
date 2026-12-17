#include "community_png.h"
#include "studio.h"

#include <ctype.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_rom_crc.h"
#include "esp_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define CACHE_DIR "/tf/PRISM/LIVE"
#define CACHE_FILE CACHE_DIR "/SCHOOL.BIN"
#define CACHE_NEXT CACHE_DIR "/SCHOOL.NEW"
#define CACHE_PREV CACHE_DIR "/SCHOOL.BAK"
#define LIST_FILE CACHE_DIR "/LIST.TMP"
#define PNG_FILE CACHE_DIR "/FISH.TMP"

enum { CACHE_MAGIC = 0x31465250, POLL_SECONDS = 15 * 60, RETRY_SECONDS = 90, MAX_DOCUMENT = 8192 };
static const char *TAG = "public_fish";
static const char feed_url[] = "https://fishes-be-571679687712.northamerica-northeast1.run.app/api/fish"
                               "?limit=%u&order=desc&orderBy=CreatedAt&isVisible=true&deleted=false";
static const char image_prefix[] = "https://firebasestorage.googleapis.com/v0/b/";
static const char upload_url[] = "https://img.scdn.io/api/v1.php";
static const char image_cdn[] = "esaimg.cdn1.vip";
static community_fish_t staging[COMMUNITY_LIMIT];
static atomic_uint state;
static bool verified_primary;
static uint32_t published_crc;
static int published_count = -1;
static int64_t next_upload;

typedef struct {
    uint32_t magic, count, crc;
} cache_header_t;

unsigned community_status(void)
{
    return atomic_load(&state);
}

static void set_state(unsigned value)
{
    atomic_store(&state, value);
}

static uint32_t records_crc(unsigned count)
{
    return esp_rom_crc32_le(0, (const uint8_t *)staging, count * sizeof(*staging));
}

static bool read_cache(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    cache_header_t header;
    bool valid = fread(&header, sizeof(header), 1, file) == 1 && header.magic == CACHE_MAGIC &&
                 header.count <= COMMUNITY_LIMIT &&
                 fread(staging, sizeof(*staging), header.count, file) == header.count && fgetc(file) == EOF &&
                 !ferror(file) && records_crc(header.count) == header.crc;
    fclose(file);
    if (!valid)
        return false;
    for (unsigned i = 0; i < header.count; ++i) {
        if (!staging[i].id)
            return false;
        for (unsigned j = 0; j < i; ++j)
            if (staging[j].id == staging[i].id)
                return false;
    }
    published_crc = header.crc;
    published_count = header.count;
    community_publish(staging, header.count);
    return true;
}

static bool commit_cache(unsigned count)
{
    const cache_header_t header = {CACHE_MAGIC, count, records_crc(count)};
    if (verified_primary && published_count == (int)count && published_crc == header.crc) {
        community_publish(staging, count);
        return true;
    }
    FILE *file = fopen(CACHE_NEXT, "wb");
    if (!file)
        return false;
    const bool written = fwrite(&header, sizeof(header), 1, file) == 1 &&
                         fwrite(staging, sizeof(*staging), count, file) == count && fflush(file) == 0 &&
                         fsync(fileno(file)) == 0;
    const int closed = fclose(file);
    if (!written || closed) {
        unlink(CACHE_NEXT);
        return false;
    }
    if (verified_primary) {
        unlink(CACHE_PREV);
        if (rename(CACHE_FILE, CACHE_PREV))
            return false;
        verified_primary = false;
    } else if (unlink(CACHE_FILE) && errno != ENOENT) {
        return false;
    }
    if (rename(CACHE_NEXT, CACHE_FILE))
        return false;
    verified_primary = read_cache(CACHE_FILE);
    if (verified_primary) {
        unlink(CACHE_PREV);
    } else {
        read_cache(CACHE_PREV);
    }
    return verified_primary;
}

static esp_http_client_handle_t https_client(const char *url, esp_http_client_method_t method, int timeout)
{
    const esp_http_client_config_t config = {
        .url = url,
        .method = method,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = timeout,
        .disable_auto_redirect = true,
        .buffer_size = 2048,
        .user_agent = "LingjingWanhua/1.11 (public tank viewer)",
    };
    return esp_http_client_init(&config);
}

static bool fetch_file(const char *stage, const char *url, const char *path, size_t limit)
{
    esp_http_client_handle_t client = https_client(url, HTTP_METHOD_GET, 10000);
    if (!client) {
        ESP_LOGW(TAG, "%s: could not initialize HTTPS client", stage);
        return false;
    }
    const esp_err_t opened = esp_http_client_open(client, 0);
    const int64_t content_length = opened == ESP_OK ? esp_http_client_fetch_headers(client) : -1;
    const int status = esp_http_client_get_status_code(client);
    size_t total = 0;
    int read_result = 0, file_error = 0;
    bool good = false;
    if (content_length >= 0 && (uint64_t)content_length <= limit && status == 200) {
        FILE *file = fopen(path, "wb");
        if (file) {
            char buffer[1024];
            const int64_t deadline = esp_timer_get_time() + INT64_C(25000000);
            while (esp_timer_get_time() < deadline) {
                const int got = esp_http_client_read(client, buffer, sizeof(buffer));
                read_result = got;
                if (got == -ESP_ERR_HTTP_EAGAIN)
                    continue;
                if (got <= 0) {
                    good = got == 0 && total > 0 && esp_http_client_is_complete_data_received(client);
                    break;
                }
                total += got;
                if (total > limit)
                    break;
                if (fwrite(buffer, 1, got, file) != (size_t)got) {
                    file_error = errno;
                    break;
                }
            }
            if (fclose(file)) {
                file_error = errno;
                good = false;
            }
        } else {
            file_error = errno;
        }
    }
    esp_http_client_cleanup(client);
    if (!good) {
        ESP_LOGW(TAG, "%s: %s, HTTP %d, headers %lld, read %d, bytes %u, SD errno %d", stage,
                 esp_err_to_name(opened), status, (long long)content_length, read_result, (unsigned)total,
                 file_error);
        unlink(path);
    }
    return good;
}

static char *scdn_form(const char *source)
{
    const char prefix[] = "image_url=";
    const char options[] = "&outputFormat=png&cdn_domain=";
    const char hex[] = "0123456789ABCDEF";
    char *form = malloc(sizeof(prefix) - 1 + strlen(source) * 3 + sizeof(options) - 1 + sizeof(image_cdn));
    if (!form)
        return NULL;
    memcpy(form, prefix, sizeof(prefix) - 1);
    char *out = form + sizeof(prefix) - 1;
    for (const unsigned char *p = (const unsigned char *)source; *p; ++p) {
        const unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
            c == '_' || c == '.' || c == '~') {
            *out++ = c;
        } else {
            *out++ = '%';
            *out++ = hex[c >> 4];
            *out++ = hex[c & 15];
        }
    }
    memcpy(out, options, sizeof(options) - 1);
    memcpy(out + sizeof(options) - 1, image_cdn, sizeof(image_cdn));
    return form;
}

static bool scdn_link(const char *source, char *link, size_t capacity)
{
    char *form = scdn_form(source);
    if (!form) {
        ESP_LOGW(TAG, "SCDN upload: no memory for form");
        return false;
    }
    esp_http_client_handle_t client = https_client(upload_url, HTTP_METHOD_POST, 20000);
    if (!client) {
        ESP_LOGW(TAG, "SCDN upload: could not initialize HTTPS client");
        free(form);
        return false;
    }

    char response[3072];
    int status = 0;
    esp_err_t opened = ESP_FAIL;
    bool complete = false;
    const int length = strlen(form);
    if (esp_http_client_set_header(client, "Content-Type", "application/x-www-form-urlencoded") == ESP_OK &&
        esp_http_client_set_header(client, "Accept", "application/json") == ESP_OK &&
        (opened = esp_http_client_open(client, length)) == ESP_OK) {
        int sent = 0;
        while (sent < length) {
            const int wrote = esp_http_client_write(client, form + sent, length - sent);
            if (wrote <= 0)
                break;
            sent += wrote;
        }
        if (sent == length && esp_http_client_fetch_headers(client) >= 0) {
            status = esp_http_client_get_status_code(client);
            if (status == 200) {
                const int got = esp_http_client_read_response(client, response, sizeof(response) - 1);
                complete = got > 0 && (size_t)got < sizeof(response) - 1 &&
                           esp_http_client_is_complete_data_received(client);
                if (complete)
                    response[got] = '\0';
            }
        }
    }
    esp_http_client_cleanup(client);
    free(form);
    if (!complete) {
        ESP_LOGW(TAG, "SCDN upload: %s, HTTP %d, response unavailable", esp_err_to_name(opened), status);
        return false;
    }

    cJSON *json = cJSON_ParseWithOpts(response, NULL, true);
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(json, "data");
    const char *url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "url"));
    if (!url)
        url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "url"));
    const char prefix[] = "https://esaimg.cdn1.vip/";
    const bool valid = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "success")) && url &&
                       strlen(url) < capacity && !strncmp(url, prefix, sizeof(prefix) - 1) &&
                       url[sizeof(prefix) - 1] != '\0';
    if (valid)
        strcpy(link, url);
    cJSON_Delete(json);
    if (!valid)
        ESP_LOGW(TAG, "SCDN did not return the requested CDN image link");
    return valid;
}

static bool fetch_fish_image(const char *source, bool left, community_fish_t *fish)
{
    char link[512];
    if (!scdn_link(source, link, sizeof(link)) ||
        !fetch_file("SCDN image download", link, PNG_FILE, 192 * 1024))
        return false;
    FILE *file = fopen(PNG_FILE, "rb");
    bool valid = false;
    if (file) {
        const char *error = community_png_read(file, left, fish);
        valid = !error;
        fclose(file);
        if (error) {
            ESP_LOGW(TAG, "PNG decode failed: %s (free %lu, largest block %u)", error,
                     (unsigned long)esp_get_free_heap_size(),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT));
        }
    } else {
        ESP_LOGW(TAG, "PNG could not be opened on SD (errno %d)", errno);
    }
    unlink(PNG_FILE);
    return valid;
}

static int next_token(FILE *file)
{
    int ch;
    do {
        ch = fgetc(file);
    } while (ch != EOF && isspace((unsigned char)ch));
    return ch;
}

static bool find_array(FILE *file)
{
    if (next_token(file) != '{')
        return false;
    unsigned depth = 1;
    for (int ch; depth && (ch = fgetc(file)) != EOF;) {
        if (ch == '"') {
            bool matching = true, escaped = false;
            unsigned length = 0;
            while ((ch = fgetc(file)) != EOF) {
                if (!escaped && ch == '"')
                    break;
                if (length >= 4 || ch != "data"[length])
                    matching = false;
                ++length;
                if (escaped)
                    escaped = false;
                else if (ch == '\\')
                    escaped = true;
            }
            if (depth == 1 && matching && length == 4) {
                ch = next_token(file);
                if (ch == ':')
                    return next_token(file) == '[';
                if (ch != EOF)
                    ungetc(ch, file);
            }
        } else if (ch == '{' || ch == '[') {
            ++depth;
        } else if (ch == '}' || ch == ']') {
            --depth;
        }
    }
    return false;
}

static bool read_object(FILE *file, char *out)
{
    unsigned depth = 1, size = 1;
    bool quoted = false, escaped = false;
    out[0] = '{';
    for (int ch; size < MAX_DOCUMENT - 1 && (ch = fgetc(file)) != EOF;) {
        out[size++] = ch;
        if (quoted) {
            if (escaped)
                escaped = false;
            else if (ch == '\\')
                escaped = true;
            else if (ch == '"')
                quoted = false;
        } else if (ch == '"') {
            quoted = true;
        } else if (ch == '{') {
            ++depth;
        } else if (ch == '}' && --depth == 0) {
            out[size] = '\0';
            return true;
        }
    }
    return false;
}

static uint32_t hash_text(const char *value, uint32_t initial)
{
    const uint32_t hash = esp_rom_crc32_le(initial, (const uint8_t *)value, strlen(value));
    return hash ? hash : 1;
}

static const char *fish_url(const cJSON *data)
{
    const char *url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "image"));
    if (!url)
        url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "Image"));
    return url && strlen(url) <= 2048 && !strncmp(url, image_prefix, sizeof(image_prefix) - 1) ? url : NULL;
}

static const cJSON *fish_data(const cJSON *item)
{
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(item, "data");
    return cJSON_IsObject(data) ? data : item;
}

typedef struct {
    long offset;
    unsigned slot;
    bool left;
} fish_request_t;

static bool read_fish(const cJSON *item, unsigned loaded, long offset, fish_request_t *queue,
                      unsigned *requests)
{
    const cJSON *data = fish_data(item);
    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(data, "isVisible")) ||
        !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(data, "deleted")))
        return false;
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "id"));
    const char *url = fish_url(data);
    if (!name || !*name || !url)
        return false;
    const char *direction = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "Direction"));
    const bool left = direction && !strcasecmp(direction, "left");
    const char *image_hash = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "imageHash"));
    const uint32_t id = hash_text(name, 0),
                   source = hash_text(image_hash && *image_hash ? image_hash : url, left);
    for (unsigned i = 0; i < loaded; ++i)
        if (staging[i].id == id)
            return false;
    community_fish_t *fish = &staging[loaded];
    if (community_lookup(id, source, fish))
        return true;
    fish->id = id;
    fish->source = source;
    queue[(*requests)++] = (fish_request_t){.offset = offset, .slot = loaded, .left = left};
    return true;
}

static char *load_request_url(long offset)
{
    FILE *file = fopen(LIST_FILE, "rb");
    char *document = malloc(MAX_DOCUMENT);
    cJSON *object = NULL;
    if (file && document && !fseek(file, offset, SEEK_SET) && read_object(file, document)) {
        object = cJSON_Parse(document);
    }
    if (file)
        fclose(file);
    free(document);
    const char *url = fish_url(fish_data(object));
    char *copy = url ? strdup(url) : NULL;
    cJSON_Delete(object);
    return copy;
}

static bool router_ready(void);

static unsigned update_cache(unsigned limit)
{
    char url[sizeof(feed_url) + 2];
    snprintf(url, sizeof(url), feed_url, limit);
    if (!fetch_file("Draw a Fish list", url, LIST_FILE, 256 * 1024))
        return COMMUNITY_FAILED;
    FILE *file = fopen(LIST_FILE, "rb");
    char *document = malloc(MAX_DOCUMENT);
    fish_request_t queue[COMMUNITY_LIMIT];
    unsigned loaded = 0, requests = 0, entries = 0;
    bool missed = false, complete = false, malformed = false;
    if (file && document && find_array(file)) {
        int next = next_token(file);
        while (next == '{' && entries < limit) {
            const long offset = ftell(file);
            if (offset < 0 || !read_object(file, document))
                break;
            cJSON *object = cJSON_Parse(document);
            if (!object) {
                malformed = true;
                ESP_LOGW(TAG, "Draw a Fish list: record %u could not be parsed", entries + 1);
            } else if (read_fish(object, loaded, offset, queue, &requests)) {
                ++loaded;
            }
            cJSON_Delete(object);
            ++entries;
            next = next_token(file);
            if (next != ',')
                break;
            next = next_token(file);
        }
        complete = (next == ']' || (entries == limit && next == '{')) && !malformed;
    }
    free(document);
    if (file)
        fclose(file);
    unsigned downloads = 0;
    for (unsigned i = 0; i < requests; ++i) {
        if (community_options().fetch != limit || !router_ready()) {
            complete = false;
            for (; i < requests; ++i)
                staging[queue[i].slot].id = 0;
            break;
        }
        const fish_request_t *request = &queue[i];
        community_fish_t *fish = &staging[request->slot];
        bool decoded = false;
        char *source = load_request_url(request->offset);
        if (source) {
            const int64_t wait = next_upload - esp_timer_get_time();
            if (wait > 0)
                vTaskDelay(pdMS_TO_TICKS((wait + 999) / 1000) + 1);
            next_upload = esp_timer_get_time() + INT64_C(1200000);
            ++downloads;
            decoded = fetch_fish_image(source, request->left, fish);
        } else {
            ESP_LOGW(TAG, "Draw a Fish list: image URL unreadable at offset %ld", request->offset);
        }
        free(source);
        if (decoded) {
            const bool first = community_count() == 0;
            community_add(fish);
            if (first)
                ESP_LOGI(TAG, "First fish displayed before cache commit");
        } else {
            fish->id = 0;
            missed = true;
        }
    }
    unlink(LIST_FILE);
    unsigned valid = 0;
    for (unsigned i = 0; i < loaded; ++i) {
        if (staging[i].id)
            staging[valid++] = staging[i];
    }
    ESP_LOGI(TAG, "Draw a Fish list: %u records read, %u fish available, %u downloads, %s", entries, valid,
             downloads, complete ? "complete" : "incomplete");
    if (!complete || community_options().fetch != limit || (!valid && entries))
        return COMMUNITY_FAILED;
    if (missed)
        valid = community_keep_cached(staging, valid, limit);
    if (!commit_cache(valid)) {
        ESP_LOGW(TAG, "SD fish cache could not be committed (errno %d)", errno);
        return COMMUNITY_CARD_ERROR;
    }
    if (!valid)
        return COMMUNITY_EMPTY;
    ESP_LOGI(TAG, "Local fish cache: %u records", valid);
    return missed ? COMMUNITY_CACHED : COMMUNITY_READY;
}

static bool router_ready(void)
{
    esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    return station && esp_netif_is_netif_up(station) && esp_netif_get_ip_info(station, &ip) == ESP_OK &&
           ip.ip.addr;
}

static void sync_task(void *arg)
{
    if ((mkdir(CACHE_DIR, 0) && errno != EEXIST)) {
        ESP_LOGW(TAG, "SD fish cache directory unavailable (errno %d)", errno);
        set_state(COMMUNITY_CARD_ERROR);
        vTaskDelete(NULL);
        return;
    }
    verified_primary = read_cache(CACHE_FILE);
    if (!verified_primary && !read_cache(CACHE_PREV))
        read_cache(CACHE_NEXT);
    ESP_LOGI(TAG, "Started with %u cached fish", community_count());
    set_state(community_count() ? COMMUNITY_CACHED : COMMUNITY_WAITING);
    int64_t due = 0, clock_start = 0;
    unsigned last_limit = 0;
    bool started_clock = false, alternate_clock = false;
    for (;;) {
        if (community_active()) {
            const int64_t now = esp_timer_get_time();
            const unsigned limit = community_options().fetch;
            if (limit != last_limit)
                due = 0;
            if (!router_ready()) {
                set_state(COMMUNITY_NO_WIFI);
                due = 0;
            } else if (time(NULL) < 1700000000) {
                set_state(COMMUNITY_CLOCK);
                if (!started_clock || (!alternate_clock && now - clock_start >= INT64_C(15000000))) {
                    if (started_clock) {
                        esp_sntp_stop();
                        alternate_clock = true;
                    }
                    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
                    esp_sntp_setservername(0, alternate_clock ? "pool.ntp.org" : "ntp.aliyun.com");
                    esp_sntp_init();
                    started_clock = true;
                    clock_start = now;
                }
            } else if (now >= due) {
                set_state(COMMUNITY_SYNCING);
                last_limit = limit;
                const unsigned result = update_cache(limit);
                set_state(result == COMMUNITY_FAILED && published_count > 0 ? COMMUNITY_CACHED : result);
                due = now + (int64_t)(result == COMMUNITY_FAILED || result == COMMUNITY_CARD_ERROR
                                          ? RETRY_SECONDS
                                          : POLL_SECONDS) *
                                1000000;
                if (due < esp_timer_get_time())
                    due = esp_timer_get_time() + 1000000;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(700));
    }
}

void community_start(void)
{
    if (!studio_storage_ready()) {
        ESP_LOGW(TAG, "Live tank requires a mounted SD card");
        set_state(COMMUNITY_NO_CARD);
        return;
    }
    if (xTaskCreate(sync_task, "public_fish", 10496, NULL, 3, NULL) != pdPASS)
        set_state(COMMUNITY_FAILED);
}
