#include "light_store.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"

#define NS "lights"
#define KEY "list_v2" /* bump when stored_light_t changes */
#define KEY_V1 "list_v1"

/* Written by firmware up to 0.1, for product 0x27 only. Left in place, so going back to that firmware works. */
typedef struct {
    uint8_t addr[6];
    uint8_t addr_type;
    char name[NAME_LEN];
    uint16_t product_id;
    uint8_t ble_version, fw_version, led_version;
} stored_v1_t;

static int read_list(nvs_handle_t h, const char *key, void *out, size_t item)
{
    size_t len = item * MAX_LIGHTS;
    return nvs_get_blob(h, key, out, &len) == ESP_OK ? (int)(len / item) : -1;
}

int light_store_load(stored_light_t out[MAX_LIGHTS])
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return 0;
    int n = read_list(h, KEY, out, sizeof(*out));
    if (n < 0) {
        stored_v1_t old[MAX_LIGHTS];
        n = read_list(h, KEY_V1, old, sizeof(*old));
        for (int i = 0; i < n; i++) {
            memset(&out[i], 0, sizeof(out[i]));
            memcpy(out[i].addr, old[i].addr, 6);
            out[i].addr_type = old[i].addr_type;
            memcpy(out[i].name, old[i].name, NAME_LEN);
            out[i].dev = (lw_dev_t){.product_id = old[i].product_id, .ble_version = old[i].ble_version,
                                    .fw_version = old[i].fw_version, .led_version = old[i].led_version,
                                    .flags = LW_DEV_VERSION_KNOWN};
        }
    }
    nvs_close(h);
    if (n < 0) n = 0;
    for (int i = 0; i < n; i++) out[i].name[NAME_LEN - 1] = '\0';
    return n;
}

esp_err_t light_store_save(const stored_light_t *lights, int count)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    /* An empty list is stored too, as one byte: without it the old list would come back. */
    err = nvs_set_blob(h, KEY, lights, count ? sizeof(*lights) * count : 1);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGE("store", "saving lights failed: %s", esp_err_to_name(err));
    return err;
}
