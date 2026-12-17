#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { OTA_REPORT_BYTES = 14, OTA_CHUNK_BYTES = 4096, OTA_REPLY_BYTES = 9 + OTA_CHUNK_BYTES };

void firmware_ota_init(void);
void firmware_ota_screen_ready(void);
void firmware_ota_control_failed(void);
bool firmware_ota_poll_due(int64_t now);
void firmware_ota_report(uint8_t packet[OTA_REPORT_BYTES]);
void firmware_ota_reply(const uint8_t *packet, size_t length);
void firmware_ota_tick(int64_t now);
void firmware_ota_cancel_download(void);
