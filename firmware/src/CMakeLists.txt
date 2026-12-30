idf_component_register(
    SRCS "main.c" "ble_manager.c" "light_store.c" "console.c" "device.c" "wifi_manager.c" "http_api.c"
         "mdns_service.c" "hue_ssdp.c" "usb_tunnel.c"
    INCLUDE_DIRS "."
    EMBED_FILES "../assets/index.html.gz")
