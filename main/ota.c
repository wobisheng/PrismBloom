#include "ota.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/sha256.h"
#include "nvs.h"

enum { IDLE, WRITING, REBOOTING, UPDATED, FAILED, ROLLED_BACK };
enum { OTA_OFFER = 4, OTA_CHUNK = 5, OTA_CANCEL = 6 };
enum { SHA256_BYTES = 32 };
typedef struct {
    uint32_t job, target, total;
} ota_handover_t;

static const char *TAG = "prism_ota";
static const esp_partition_t *target;
static uint32_t capacity, job, offset, total;
static uint8_t status;
static int64_t previous_poll, last_chunk, reboot_at, verify_by;
static atomic_bool screen_ready;
static esp_ota_handle_t writer;
static bool writing;
static mbedtls_sha256_context sha;
static uint8_t expected[SHA256_BYTES];

static void put32(uint8_t *out, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        out[i] = value >> (24 - 8 * i);
}

static uint32_t get32(const uint8_t *data)
{
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i)
        value = (value << 8) | data[i];
    return value;
}

static esp_err_t save_handover(const ota_handover_t *data)
{
    nvs_handle_t nvs;
    esp_err_t result = nvs_open("prism_ota", NVS_READWRITE, &nvs);
    if (result != ESP_OK)
        return result;
    result = data ? nvs_set_blob(nvs, "handover", data, sizeof(*data)) : nvs_erase_key(nvs, "handover");
    if (result == ESP_OK)
        result = nvs_commit(nvs);
    nvs_close(nvs);
    return result;
}

static void fail(const char *reason)
{
    if (writing) {
        esp_ota_abort(writer);
        mbedtls_sha256_free(&sha);
        writing = false;
    }
    status = FAILED;
    ESP_LOGW(TAG, "OTA failed: %s", reason);
}

void firmware_ota_init(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    target = esp_ota_get_next_update_partition(NULL);
    if (target && running && target->address != running->address && esp_ota_get_app_partition_count() >= 2) {
        capacity = target->size;
    }
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        verify_by = esp_timer_get_time() + INT64_C(180000000);
    }
    nvs_handle_t nvs;
    if (nvs_open("prism_ota", NVS_READONLY, &nvs) == ESP_OK) {
        ota_handover_t saved;
        size_t length = sizeof(saved);
        if (nvs_get_blob(nvs, "handover", &saved, &length) == ESP_OK && length == sizeof(saved) &&
            saved.job) {
            job = saved.job;
            offset = total = saved.total;
            status = running->address != saved.target ? ROLLED_BACK : verify_by ? REBOOTING : UPDATED;
        }
        nvs_close(nvs);
    }
}

void firmware_ota_screen_ready(void)
{
    atomic_store(&screen_ready, true);
}

void firmware_ota_control_failed(void)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

bool firmware_ota_poll_due(int64_t now)
{
    if (!capacity)
        return false;
    const int64_t period = status == WRITING ? 25000 : status == REBOOTING ? 250000 : 3000000;
    if (previous_poll && now - previous_poll < period)
        return false;
    previous_poll = now;
    return true;
}

void firmware_ota_report(uint8_t packet[OTA_REPORT_BYTES])
{
    packet[0] = 0x80;
    packet[1] = status;
    put32(packet + 2, job);
    put32(packet + 6, offset);
    put32(packet + 10, capacity);
}

static esp_err_t select_current_if_unrecorded(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    const esp_err_t result = esp_ota_get_state_partition(running, &state);
    if (result == ESP_OK && (state == ESP_OTA_IMG_VALID || state == ESP_OTA_IMG_UNDEFINED))
        return ESP_OK;
    if (result != ESP_OK && result != ESP_ERR_NOT_FOUND)
        return result;
    const esp_err_t select = esp_ota_set_boot_partition(running);
    return select == ESP_OK ? esp_ota_mark_app_valid_cancel_rollback() : select;
}

static void start_offer(const uint8_t *packet)
{
    const uint32_t offered = get32(packet + 1);
    if (status == WRITING || status == REBOOTING || verify_by || !offered || offered == job)
        return;
    job = offered;
    total = get32(packet + 5);
    offset = 0;
    if (total < 4096 || total > capacity || select_current_if_unrecorded() != ESP_OK) {
        fail("invalid offer or current slot unavailable for rollback");
        return;
    }
    if (esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &writer) != ESP_OK) {
        fail("could not open target slot");
        return;
    }
    writing = true;
    mbedtls_sha256_init(&sha);
    if (mbedtls_sha256_starts(&sha, 0) != 0) {
        fail("could not start SHA-256");
        return;
    }
    memcpy(expected, packet + 9, sizeof(expected));
    status = WRITING;
    last_chunk = esp_timer_get_time();
}

static void finish_image(void)
{
    uint8_t digest[SHA256_BYTES];
    if (mbedtls_sha256_finish(&sha, digest) != 0 ||
        mbedtls_ct_memcmp(digest, expected, sizeof(expected)) != 0) {
        fail("SHA-256 mismatch");
        return;
    }
    mbedtls_sha256_free(&sha);
    writing = false;
    if (esp_ota_end(writer) != ESP_OK) {
        fail("ESP32-C6 image or firmware signature validation failed");
        return;
    }
    const ota_handover_t handover = {job, target->address, total};
    if (save_handover(&handover) != ESP_OK) {
        fail("could not record the pending boot");
        return;
    }
    if (esp_ota_set_boot_partition(target) != ESP_OK) {
        save_handover(NULL);
        fail("could not select the target slot");
        return;
    }
    status = REBOOTING;
    reboot_at = esp_timer_get_time() + INT64_C(5000000);
}

static void write_chunk(const uint8_t *packet, size_t length)
{
    if (!writing || get32(packet + 1) != job)
        return;
    const size_t count = length - 9;
    if (get32(packet + 5) != offset || count > total - offset) {
        fail("incorrect firmware offset or length");
        return;
    }
    if (esp_ota_write(writer, packet + 9, count) != ESP_OK ||
        mbedtls_sha256_update(&sha, packet + 9, count) != 0) {
        fail("could not write image bytes");
        return;
    }
    offset += count;
    last_chunk = esp_timer_get_time();
    if (offset == total)
        finish_image();
}

void firmware_ota_reply(const uint8_t *packet, size_t length)
{
    if (!length)
        return;
    if (reboot_at && length == 1 && packet[0] == 0)
        esp_restart();
    if (verify_by && atomic_load(&screen_ready) && length == 1 && packet[0] == 0) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            verify_by = 0;
            status = UPDATED;
        }
    }
    if (packet[0] == OTA_OFFER && length == 9 + SHA256_BYTES)
        start_offer(packet);
    else if (packet[0] == OTA_CHUNK && length > 9 && length <= OTA_REPLY_BYTES)
        write_chunk(packet, length);
    else if (packet[0] == OTA_CANCEL && length == 1)
        firmware_ota_cancel_download();
}

void firmware_ota_cancel_download(void)
{
    if (writing)
        fail("download cancelled");
}

void firmware_ota_tick(int64_t now)
{
    if (reboot_at && now >= reboot_at)
        esp_restart();
    if (verify_by && now >= verify_by) {
        ESP_LOGE(TAG, "New application did not pass startup checks");
        esp_ota_mark_app_invalid_rollback_and_reboot();
        esp_restart();
    }
    if (writing && now - last_chunk >= INT64_C(300000000))
        fail("download timed out");
}
