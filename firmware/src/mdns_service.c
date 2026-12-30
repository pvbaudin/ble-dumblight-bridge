#include "mdns_service.h"

#include "device.h"
#include "mdns.h"

#define TYPE "_dumblight"

esp_err_t mdns_service_start(void)
{
    esp_err_t err = mdns_init();
    if (err != ESP_OK) return err;
    mdns_hostname_set(g_device.hostname);
    mdns_instance_name_set(g_device.name);
    mdns_txt_item_t txt[] = {
        {"id", g_device.id}, {"name", g_device.name}, {"version", device_version()}, {"api", "1"}};
    return mdns_service_add(NULL, TYPE, "_tcp", 80, txt, 4);
}

void mdns_service_update(void)
{
    mdns_instance_name_set(g_device.name);
    mdns_service_txt_item_set(TYPE, "_tcp", "name", g_device.name);
}
