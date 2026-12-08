#pragma once
#include "esp_err.h"
#include <stddef.h>

#ifndef ROUTER_MAX_SSID_LEN
#define ROUTER_MAX_SSID_LEN 33
#endif

#ifndef ROUTER_MAX_PASS_LEN
#define ROUTER_MAX_PASS_LEN 65
#endif

typedef struct {
    char sta_ssid[ROUTER_MAX_SSID_LEN];
    char sta_pass[ROUTER_MAX_PASS_LEN];
    char ap_ssid[ROUTER_MAX_SSID_LEN];
    char ap_pass[ROUTER_MAX_PASS_LEN];
} router_config_t;

esp_err_t storage_init(router_config_t *cfg);
esp_err_t storage_save_sta(const char *ssid, const char *pass);
esp_err_t storage_save_ap(const char *ssid, const char *pass);
esp_err_t storage_forget_sta(void);
const router_config_t *storage_get(void);
