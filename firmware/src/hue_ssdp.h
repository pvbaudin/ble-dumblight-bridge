/* Answers the "is there a Hue bridge?" broadcasts of an Echo while Hue emulation is on. */
#pragma once

#include "esp_err.h"

/* Call at startup and whenever g_device.hue has changed. Costs memory only while it is on. */
esp_err_t hue_ssdp_update(void);
