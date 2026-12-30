#include "light_store.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"

#define NS "lights"
#define KEY "list_v1" /* bump when stored_light_t changes */

int light_store_load(stored_light_t out[MAX_LIGHTS])
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return 0;
    size_t len = sizeof(stored_light_t) * MAX_LIGHTS;
    esp_err_t err = nvs_get_blob(h, KEY, out, &len);
    nvs_close(h);
    if (err != ESP_OK || len % sizeof(stored_light_t) != 0) return 0;
    int n = len / sizeof(stored_light_t);
    for (int i = 0; i < n; i++) out[i].name[NAME_LEN - 1] = '\0';
    return n;
}

esp_err_t light_store_save(const stored_light_t *lights, int count)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    if (count == 0) {
        err = nvs_erase_key(h, KEY);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    } else {
        err = nvs_set_blob(h, KEY, lights, sizeof(*lights) * count);
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGE("store", "saving lights failed: %s", esp_err_to_name(err));
    return err;
}
