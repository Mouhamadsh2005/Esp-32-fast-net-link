#include <string.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "storage.h"

static const char *TAG = "storage";
#define NVS_NS "router_cfg"

static router_config_t s_cfg;

static void load_str(nvs_handle_t h, const char *key, char *out, size_t out_len, const char *def)
{
    size_t len = out_len;
    esp_err_t err = nvs_get_str(h, key, out, &len);
    if (err != ESP_OK) {
        strncpy(out, def, out_len - 1);
        out[out_len - 1] = '\0';
    }
}

esp_err_t storage_init(router_config_t *cfg)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    nvs_handle_t h;
    ret = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "فشل فتح NVS: %s", esp_err_to_name(ret));
        return ret;
    }

    load_str(h, "sta_ssid", s_cfg.sta_ssid, sizeof(s_cfg.sta_ssid), "");
    load_str(h, "sta_pass", s_cfg.sta_pass, sizeof(s_cfg.sta_pass), "");
    load_str(h, "ap_ssid",  s_cfg.ap_ssid,  sizeof(s_cfg.ap_ssid),  "ESP32-FastRouter");
    load_str(h, "ap_pass",  s_cfg.ap_pass,  sizeof(s_cfg.ap_pass),  "12345678");

    nvs_close(h);

    if (cfg) *cfg = s_cfg;
    return ESP_OK;
}

esp_err_t storage_save_sta(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t ret = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (ret != ESP_OK) return ret;

    strncpy(s_cfg.sta_ssid, ssid, sizeof(s_cfg.sta_ssid) - 1);
    s_cfg.sta_ssid[sizeof(s_cfg.sta_ssid) - 1] = '\0';
    strncpy(s_cfg.sta_pass, pass, sizeof(s_cfg.sta_pass) - 1);
    s_cfg.sta_pass[sizeof(s_cfg.sta_pass) - 1] = '\0';

    nvs_set_str(h, "sta_ssid", s_cfg.sta_ssid);
    nvs_set_str(h, "sta_pass", s_cfg.sta_pass);
    ret = nvs_commit(h);
    nvs_close(h);
    return ret;
}

esp_err_t storage_save_ap(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t ret = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (ret != ESP_OK) return ret;

    strncpy(s_cfg.ap_ssid, ssid, sizeof(s_cfg.ap_ssid) - 1);
    s_cfg.ap_ssid[sizeof(s_cfg.ap_ssid) - 1] = '\0';
    strncpy(s_cfg.ap_pass, pass, sizeof(s_cfg.ap_pass) - 1);
    s_cfg.ap_pass[sizeof(s_cfg.ap_pass) - 1] = '\0';

    nvs_set_str(h, "ap_ssid", s_cfg.ap_ssid);
    nvs_set_str(h, "ap_pass", s_cfg.ap_pass);
    ret = nvs_commit(h);
    nvs_close(h);
    return ret;
}

esp_err_t storage_forget_sta(void)
{
    nvs_handle_t h;
    esp_err_t ret = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (ret != ESP_OK) return ret;

    /* erase_key يفشل بهدوء (ESP_ERR_NVS_NOT_FOUND) إن لم يكن المفتاح موجوداً أصلاً، وهذا مقبول */
    nvs_erase_key(h, "sta_ssid");
    nvs_erase_key(h, "sta_pass");
    ret = nvs_commit(h);
    nvs_close(h);

    s_cfg.sta_ssid[0] = '\0';
    s_cfg.sta_pass[0] = '\0';
    return ret;
}

const router_config_t *storage_get(void)
{
    return &s_cfg;
}
