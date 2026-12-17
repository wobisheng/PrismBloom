#pragma once

#include "esp_http_server.h"
#include "esp_netif.h"

bool control_receive_packet(httpd_req_t *req, void *buffer, size_t size);
esp_err_t remote_start(esp_netif_t *station);
esp_err_t remote_network_get(httpd_req_t *req);
esp_err_t remote_network_put(httpd_req_t *req);
