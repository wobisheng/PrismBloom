#include "remote.h"
#include "studio.h"
#include "control.h"
#include "community.h"
#include "ota.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/md.h"
#include "nvs.h"

enum {
    VERSION = DISPLAY_OFFSET_PROTOCOL,
    FIREWORKS_VERSION = 8,
    RAIN_VERSION = 6,
    PLAY_VERSION = 5,
    CITY_VERSION = 4,
    LANDSCAPE_VERSION = 3,
    SKY_VERSION = 2,
    LEGACY_VERSION = 1,
    ACK_HEADER = 6,
    NONCE_BYTES = 16,
    TAG_BYTES = 32,
    SIGN_PREFIX = 1 + 2 * NONCE_BYTES,
    REQUEST_PREFIX = SIGN_PREFIX + 2,
    MAX_REQUEST = ACK_HEADER + sizeof(aquarium_settings_t) + sizeof(fireworks_settings_t) +
                  LANDSCAPE_COUNT * sizeof(landscape_settings_t) + 2 + COMMUNITY_STATUS_BYTES +
                  sizeof(community_options_t) + sizeof(display_offset_t) +
                  AQUARIUM_ASSET_SLOTS * sizeof(aquarium_sprite_t),
    MAX_CONTROL_REPLY = 6 + STUDIO_PACKET,
    NO_COMMAND = 0,
    COMMAND = 1,
    NEED_ASSETS = 2,
    INVALID_SYNC = 3,
    STUDIO_CLOCK = 4,
};
typedef struct {
    char ssid[33], password[65], url[192], token[65];
} network_settings_t;

typedef struct {
    size_t length;
    const uint8_t *bytes;
} command_reply_t;

static const char *TAG = "prism_remote";
static const char *const statuses[] = {"disabled", "wifi", "connecting", "online", "auth", "error"};
enum { DISABLED, NO_WIFI, CONNECTING, ONLINE, AUTH_FAILED, UNREACHABLE };
static network_settings_t configured;
static esp_netif_t *station_netif;
static StaticSemaphore_t lock_storage;
static SemaphoreHandle_t config_lock;
static nvs_handle_t config_store;
static bool router_connected;
static int relay_state;

static bool valid_url(const char *url)
{
    if (!url[0])
        return true;
    const unsigned char *host = (const unsigned char *)url;
    const unsigned char *end = host;
    while (isalnum(*end) || *end == '.' || *end == '-')
        ++end;
    if (end == host)
        return false;
    if (*end != ':' || !isdigit(end[1]))
        return false;
    char *tail;
    const unsigned long port = strtoul((const char *)end + 1, &tail, 10);
    return *tail == '\0' && port > 0 && port <= 65535;
}

static bool valid_token(const char *token)
{
    if (!token[0])
        return true;
    if (strlen(token) < 32)
        return false;
    for (const unsigned char *c = (const unsigned char *)token; *c; ++c) {
        if (!isalnum(*c) && *c != '-' && *c != '_')
            return false;
    }
    return true;
}

static bool valid_config(const network_settings_t *value)
{
    if (!memchr(value->ssid, 0, sizeof(value->ssid)) ||
        !memchr(value->password, 0, sizeof(value->password)) || !memchr(value->url, 0, sizeof(value->url)) ||
        !memchr(value->token, 0, sizeof(value->token)))
        return false;
    const size_t len = strlen(value->password);
    if (len && len < 8)
        return false;
    if (len == 64 && strspn(value->password, "0123456789abcdefABCDEF") != 64)
        return false;
    return valid_token(value->token);
}

esp_err_t remote_network_get(httpd_req_t *req)
{
    if (!config_lock)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Network unavailable");
    xSemaphoreTake(config_lock, portMAX_DELAY);
    cJSON *json = cJSON_CreateObject();
    if (json) {
        cJSON_AddStringToObject(json, "ssid", configured.ssid);
        cJSON_AddStringToObject(json, "url", configured.url);
        cJSON_AddBoolToObject(json, "has_password", configured.password[0]);
        cJSON_AddBoolToObject(json, "has_token", configured.token[0]);
        cJSON_AddBoolToObject(json, "sta", router_connected);
        cJSON_AddStringToObject(json, "relay", statuses[relay_state]);
    }
    xSemaphoreGive(config_lock);
    char *response = json ? cJSON_PrintUnformatted(json) : NULL;
    cJSON_Delete(json);
    if (!response)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Network unavailable");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t result = httpd_resp_sendstr(req, response);
    free(response);
    return result;
}

esp_err_t remote_network_put(httpd_req_t *req)
{
    if (!config_lock)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Network unavailable");
    network_settings_t next;
    if (!control_receive_packet(req, &next, sizeof(next)))
        return ESP_FAIL;
    if (!valid_config(&next) || !valid_url(next.url)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid Wi-Fi or TCP server settings");
    }
    xSemaphoreTake(config_lock, portMAX_DELAY);
    if (!next.password[0] && next.ssid[0] && strcmp(next.ssid, configured.ssid) == 0) {
        memcpy(next.password, configured.password, sizeof(next.password));
    }
    if (!next.token[0] && next.url[0] && strcmp(next.url, configured.url) == 0) {
        memcpy(next.token, configured.token, sizeof(next.token));
    }
    esp_err_t result = nvs_set_blob(config_store, "network1", &next, sizeof(next));
    if (result == ESP_OK)
        result = nvs_commit(config_store);
    if (result == ESP_OK)
        configured = next;
    xSemaphoreGive(config_lock);
    if (result != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not save network");
    return httpd_resp_sendstr(req, "OK");
}

static int connect_tcp(const char *endpoint)
{
    const char *port = strchr(endpoint, ':');
    char host[sizeof(configured.url)];
    const size_t host_length = port - endpoint;
    memcpy(host, endpoint, host_length);
    host[host_length] = '\0';
    const struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    struct addrinfo *addresses = NULL;
    if (getaddrinfo(host, port + 1, &hints, &addresses) != 0)
        return -1;
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        freeaddrinfo(addresses);
        return -1;
    }
    struct timeval timeout = {.tv_sec = 2, .tv_usec = 500000};
    bool connected = false;
    if (fcntl(fd, F_SETFL, O_NONBLOCK) == 0) {
        connected = connect(fd, addresses->ai_addr, addresses->ai_addrlen) == 0;
        if (!connected && errno == EINPROGRESS) {
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(fd, &writable);
            int error = 0;
            socklen_t size = sizeof(error);
            connected = select(fd + 1, NULL, &writable, NULL, &timeout) > 0 &&
                        getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
        }
    }
    freeaddrinfo(addresses);
    timeout = (struct timeval){.tv_sec = 2, .tv_usec = 500000};
    if (!connected || fcntl(fd, F_SETFL, 0) != 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool transfer(int fd, uint8_t *bytes, size_t length, bool sending)
{
    while (length) {
        const int count = sending ? send(fd, bytes, length, 0) : recv(fd, bytes, length, 0);
        if (count <= 0)
            return false;
        bytes += count;
        length -= count;
    }
    return true;
}

static bool sign_message(const char *secret, const uint8_t *data, size_t length, uint8_t tag[TAG_BYTES])
{
    const mbedtls_md_info_t *sha256 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return mbedtls_md_hmac(sha256, (const uint8_t *)secret, strlen(secret), data, length, tag) == 0;
}

static int exchange(int fd, const char *secret, uint8_t *frame, size_t length, size_t limit,
                    command_reply_t *reply)
{
    uint8_t tag[TAG_BYTES];
    if (!transfer(fd, frame + 1, NONCE_BYTES, false))
        return UNREACHABLE;
    frame[0] = 'D';
    esp_fill_random(frame + 1 + NONCE_BYTES, NONCE_BYTES);
    frame[SIGN_PREFIX] = length >> 8;
    frame[SIGN_PREFIX + 1] = length;
    if (!sign_message(secret, frame, REQUEST_PREFIX + length, frame + REQUEST_PREFIX + length) ||
        !transfer(fd, frame + 1 + NONCE_BYTES, NONCE_BYTES + 2 + length + TAG_BYTES, true))
        return UNREACHABLE;

    frame[0] = 'S';
    if (!transfer(fd, frame + SIGN_PREFIX, 2, false))
        return UNREACHABLE;
    const size_t received = ((size_t)frame[SIGN_PREFIX] << 8) | frame[SIGN_PREFIX + 1];
    if (!received || received > limit || !transfer(fd, frame + REQUEST_PREFIX, received + TAG_BYTES, false))
        return UNREACHABLE;
    if (!sign_message(secret, frame, REQUEST_PREFIX + received, tag) ||
        mbedtls_ct_memcmp(tag, frame + REQUEST_PREFIX + received, TAG_BYTES) != 0)
        return AUTH_FAILED;
    reply->length = received;
    reply->bytes = frame + REQUEST_PREFIX;
    return ONLINE;
}

static bool station_online(void)
{
    wifi_ap_record_t ap;
    esp_netif_ip_info_t ip;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK && esp_netif_get_ip_info(station_netif, &ip) == ESP_OK &&
           ip.ip.addr != 0;
}

static void relay_task(void *arg)
{
    network_settings_t active = {0};
    static aquarium_sprite_t sprites[AQUARIUM_ASSET_SLOTS];
    _Static_assert((int)OTA_REPLY_BYTES >= (int)MAX_REQUEST, "The shared buffer must fit control requests");
    static uint8_t frame[REQUEST_PREFIX + OTA_REPLY_BYTES + TAG_BYTES];
    static uint8_t studio_result[1 + STUDIO_CHUNK];
    uint8_t *const packet = frame + REQUEST_PREFIX;
    uint32_t revision = 0, acknowledged = 0;
    uint32_t studio_id = 0;
    size_t studio_size = 0;
    bool studio_pending = false;
    bool applied = false, force_assets = true, was_connected = false;
    bool interactive = false;
    bool station_dirty = false;
    unsigned protocol = VERSION;
    TickType_t last_attempt = 0, last_upgrade_probe = 0;
    int64_t last_control = 0, studio_fast_until = 0;
    command_reply_t reply;

    for (;;) {
        const int64_t now_us = esp_timer_get_time();
        firmware_ota_tick(now_us);
        network_settings_t desired;
        xSemaphoreTake(config_lock, portMAX_DELAY);
        desired = configured;
        xSemaphoreGive(config_lock);
        if (strcmp(desired.ssid, active.ssid) || strcmp(desired.password, active.password)) {
            esp_wifi_disconnect();
            station_dirty = desired.ssid[0] != '\0';
        }
        if (station_dirty) {
            wifi_config_t wifi = {0};
            memcpy(wifi.sta.ssid, desired.ssid, strlen(desired.ssid));
            memcpy(wifi.sta.password, desired.password, strlen(desired.password));
            if (esp_wifi_set_config(WIFI_IF_STA, &wifi) == ESP_OK) {
                station_dirty = false;
                esp_wifi_connect();
                last_attempt = xTaskGetTickCount();
            }
        }
        const bool connected = desired.ssid[0] && !station_dirty && station_online();
        if (!connected && desired.ssid[0] && !station_dirty &&
            xTaskGetTickCount() - last_attempt >= pdMS_TO_TICKS(12000)) {
            esp_wifi_connect();
            last_attempt = xTaskGetTickCount();
        }
        if (strcmp(desired.url, active.url) || strcmp(desired.token, active.token)) {
            firmware_ota_cancel_download();
            acknowledged = 0;
            studio_id = 0;
            studio_pending = false;
            force_assets = true;
            protocol = VERSION;
            last_control = 0;
        }
        active = desired;
        if (connected && !was_connected)
            ESP_LOGI(TAG, "Router Wi-Fi connected");
        was_connected = connected;

        int state = relay_state;
        if (!active.url[0] || !active.token[0])
            state = DISABLED;
        else if (!connected)
            state = NO_WIFI;
        if (active.url[0] && active.token[0]) {
            if (connected && studio_pending && (!last_control || now_us - last_control >= INT64_C(350000))) {
                last_control = now_us;
                const int fd = connect_tcp(active.url);
                if (fd >= 0) {
                    memset(packet, 0, STUDIO_REPLY_BYTES);
                    packet[0] = STUDIO_REPLY;
                    for (int i = 0; i < 4; ++i)
                        packet[1 + i] = studio_id >> (24 - 8 * i);
                    packet[5] = studio_size >> 8;
                    packet[6] = studio_size;
                    memcpy(packet + STUDIO_REPLY_HEADER, studio_result, studio_size);
                    const int outcome = exchange(fd, active.token, frame, STUDIO_REPLY_BYTES, 1, &reply);
                    close(fd);
                    if (outcome == ONLINE && reply.bytes[0] == NO_COMMAND) {
                        studio_pending = false;
                        last_control = 0;
                    }
                }
            }
            const int64_t interval = now_us < studio_fast_until ? 200000 : interactive ? 350000 : 1800000;
            if (connected && !studio_pending && (!last_control || now_us - last_control >= interval)) {
                last_control = now_us;
                state = UNREACHABLE;
                const int fd = connect_tcp(active.url);
                if (fd >= 0) {
                    aquarium_settings_t settings;
                    fireworks_settings_t fireworks;
                    landscape_settings_t landscapes[LANDSCAPE_COUNT];
                    uint8_t clouds_hidden, day_cycle;
                    display_offset_t offset;
                    force_assets |= control_snapshot(&settings, sprites, &revision, NULL, &fireworks,
                                                     landscapes, &clouds_hidden, &day_cycle, &offset);
                    const TickType_t now = xTaskGetTickCount();
                    unsigned attempt = protocol;
                    if (protocol < VERSION && now - last_upgrade_probe >= pdMS_TO_TICKS(30000)) {
                        attempt = VERSION;
                    }
                    if (attempt == VERSION)
                        last_upgrade_probe = now;
                    interactive = (attempt >= FIREWORKS_VERSION && settings.scene == SCENE_FIREWORKS) ||
                                  (attempt >= LANDSCAPE_PROTOCOL && settings.scene >= LANDSCAPE_FIRST &&
                                   settings.scene < LANDSCAPE_END);
                    const size_t field_bytes = attempt >= CITY_VERSION ? sizeof(settings)
                                               : attempt == LANDSCAPE_VERSION
                                                   ? AQUARIUM_LANDSCAPE_SETTINGS_BYTES
                                               : attempt == SKY_VERSION ? AQUARIUM_SKY_SETTINGS_BYTES
                                                                        : AQUARIUM_LEGACY_SETTINGS_BYTES;
                    const size_t sprite_bytes =
                        attempt >= PLAY_VERSION
                            ? sizeof(sprites)
                            : (attempt >= SKY_VERSION ? AQUARIUM_SIGN_SLOT : AQUARIUM_BIRD_SLOT) *
                                  sizeof(aquarium_sprite_t);
                    if (attempt < STUDIO_PROTOCOL && settings.scene == SCENE_CUSTOM)
                        settings.scene = SCENE_AQUARIUM;
                    if (attempt < COMMUNITY_RELAY_PROTOCOL && settings.scene == SCENE_COMMUNITY)
                        settings.scene = SCENE_AQUARIUM;
                    if (attempt < LANDSCAPE_PROTOCOL && settings.scene >= LANDSCAPE_FIRST)
                        settings.scene = SCENE_SKY;
                    if (attempt < FIREWORKS_VERSION && settings.scene == SCENE_FIREWORKS)
                        settings.scene = SCENE_LANTERNS;
                    if (attempt < DAY_CYCLE_PROTOCOL) {
                        if (settings.grass == SKY_SUNRISE)
                            settings.grass = SKY_SUNSET;
                        if (settings.city == CITY_NIGHT)
                            settings.city = CITY_HAZE;
                    }
                    if (attempt < RAIN_VERSION) {
                        if (settings.sky == SKY_RAIN)
                            settings.sky = SKY_DAY;
                        if (settings.grass == SKY_RAIN)
                            settings.grass = SKY_DAY;
                        if (settings.city == CITY_RAIN)
                            settings.city = CITY_HAZE;
                    }
                    if (attempt < CITY_VERSION && settings.scene >= SCENE_CITY)
                        settings.scene = SCENE_SKY;
                    if (attempt == SKY_VERSION) {
                        if (settings.scene > SCENE_SKY)
                            settings.scene = SCENE_SKY;
                        if (settings.sky > SKY_NIGHT)
                            settings.sky = SKY_SUNRISE;
                    }
                    const bool send_assets = force_assets || attempt != protocol;
                    packet[0] = attempt;
                    for (int i = 0; i < 4; ++i)
                        packet[1 + i] = acknowledged >> (24 - 8 * i);
                    packet[5] = applied;
                    memcpy(packet + ACK_HEADER, &settings, field_bytes);
                    size_t header = ACK_HEADER + field_bytes;
                    if (attempt >= FIREWORKS_VERSION) {
                        if (attempt < SCENERY_PROTOCOL) {
                            if (fireworks.kind == FIREWORKS_PRISM)
                                fireworks.kind = FIREWORKS_CHRYSANTHEMUM;
                            if (fireworks.palette == FIREWORKS_PRISM_COLOR)
                                fireworks.palette = 0;
                        }
                        memcpy(packet + header, &fireworks, sizeof(fireworks));
                        header += sizeof(fireworks);
                    }
                    if (attempt >= LANDSCAPE_PROTOCOL) {
                        if (attempt < SCENERY_PROTOCOL) {
                            for (unsigned i = 0; i < LANDSCAPE_COUNT; ++i)
                                landscapes[i].flags &= 3;
                        } else if (attempt < DAY_CYCLE_PROTOCOL) {
                            for (uint8_t scene = SCENE_TRAIN; scene <= SCENE_AUTUMN; ++scene) {
                                uint8_t *flags = &landscapes[scene - LANDSCAPE_FIRST].flags;
                                const uint8_t time = *flags & LANDSCAPE_TIME_MASK;
                                if (time == LANDSCAPE_SUNRISE ||
                                    (time == LANDSCAPE_SUNSET &&
                                     (attempt < LANDSCAPE_SUNSET_PROTOCOL || scene == SCENE_AUTUMN))) {
                                    *flags = (*flags & ~LANDSCAPE_TIME_MASK) | LANDSCAPE_DAY;
                                }
                            }
                        }
                        memcpy(packet + header, landscapes, sizeof(landscapes));
                        header += sizeof(landscapes);
                    }
                    if (attempt >= CLOUDS_PROTOCOL)
                        packet[header++] = clouds_hidden;
                    if (attempt >= DAY_CYCLE_PROTOCOL)
                        packet[header++] = day_cycle;
                    if (attempt >= COMMUNITY_PROTOCOL) {
                        packet[header++] = community_count();
                        packet[header++] = community_status();
                        if (attempt >= COMMUNITY_OPTIONS_PROTOCOL) {
                            const community_options_t options = community_options();
                            memcpy(packet + header, &options, sizeof(options));
                            header += sizeof(options);
                        }
                    } else if (attempt >= COMMUNITY_RELAY_PROTOCOL) {
                        memset(packet + header, 0, COMMUNITY_RELAY_CURSOR_BYTES);
                        header += COMMUNITY_RELAY_CURSOR_BYTES;
                    }
                    if (attempt >= DISPLAY_OFFSET_PROTOCOL) {
                        memcpy(packet + header, &offset, sizeof(offset));
                        header += sizeof(offset);
                    }
                    if (send_assets)
                        memcpy(packet + header, sprites, sprite_bytes);
                    state = exchange(fd, active.token, frame, header + (send_assets ? sprite_bytes : 0),
                                     MAX_CONTROL_REPLY, &reply);
                    close(fd);
                    if (state == ONLINE && reply.length == 1 && reply.bytes[0] == INVALID_SYNC)
                        state = UNREACHABLE;
                    if (state == UNREACHABLE && attempt > LEGACY_VERSION) {
                        if (protocol == attempt) {
                            --protocol;
                            force_assets = true;
                            state = CONNECTING;
                        } else {
                            state = ONLINE;
                        }
                    } else if (state == ONLINE) {
                        protocol = attempt;
                        const uint8_t status = reply.bytes[0];
                        if (status == COMMAND && reply.length >= 6) {
                            force_assets = false;
                            uint32_t id = 0;
                            for (int i = 1; i < 5; ++i)
                                id = (id << 8) | reply.bytes[i];
                            if (id && reply.bytes[5] == STUDIO_COMMAND && attempt >= STUDIO_PROTOCOL) {
                                if (id != studio_id) {
                                    studio_size =
                                        studio_request(reply.bytes + 6, reply.length - 6, studio_result);
                                    studio_id = id;
                                }
                                studio_pending = true;
                                studio_fast_until = now_us + INT64_C(2500000);
                                last_control = 0;
                            } else if (id && id != acknowledged) {
                                applied = control_apply(reply.bytes[5], reply.bytes + 6, reply.length - 6) ==
                                          ESP_OK;
                                acknowledged = id;
                            }
                        } else if (status == NO_COMMAND && reply.length == 1) {
                            force_assets = false;
                        } else if (status == STUDIO_CLOCK && attempt >= STUDIO_PROTOCOL &&
                                   reply.length == 5) {
                            uint32_t seconds = 0;
                            for (int i = 1; i < 5; ++i)
                                seconds = (seconds << 8) | reply.bytes[i];
                            studio_relay_clock(seconds);
                            force_assets = false;
                        } else if (status == NEED_ASSETS && reply.length == 1) {
                            force_assets = true;
                            state = CONNECTING;
                        } else {
                            state = UNREACHABLE;
                        }
                    }
                }
            }
            if (connected && state == ONLINE && protocol >= SKY_VERSION &&
                firmware_ota_poll_due(esp_timer_get_time())) {
                const int fd = connect_tcp(active.url);
                if (fd >= 0) {
                    firmware_ota_report(packet);
                    const int outcome =
                        exchange(fd, active.token, frame, OTA_REPORT_BYTES, OTA_REPLY_BYTES, &reply);
                    close(fd);
                    if (outcome == ONLINE)
                        firmware_ota_reply(reply.bytes, reply.length);
                }
            }
        }
        xSemaphoreTake(config_lock, portMAX_DELAY);
        const int previous = relay_state;
        router_connected = connected;
        relay_state = state;
        xSemaphoreGive(config_lock);
        if (state != previous)
            ESP_LOGI(TAG, "Relay status: %s", statuses[state]);
        vTaskDelay(pdMS_TO_TICKS(45));
    }
}

esp_err_t remote_start(esp_netif_t *station)
{
    esp_err_t result = nvs_open("prism_network", NVS_READWRITE, &config_store);
    if (result != ESP_OK)
        return result;
    network_settings_t saved;
    size_t length = sizeof(saved);
    if (nvs_get_blob(config_store, "network1", &saved, &length) == ESP_OK && length == sizeof(saved) &&
        valid_config(&saved)) {
        if (saved.url[0] && !valid_url(saved.url)) {
            memset(saved.url, 0, sizeof(saved.url));
            memset(saved.token, 0, sizeof(saved.token));
        }
        configured = saved;
    }

    station_netif = station;
    config_lock = xSemaphoreCreateMutexStatic(&lock_storage);
    return xTaskCreate(relay_task, "prism_relay", 8192, NULL, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
