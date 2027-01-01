#include "board.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <stdio.h>

static nvs_handle_t store;
static bool         ready;

void adv_store_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) { /* of another firmware */
        err = nvs_flash_erase();
        if (err == ESP_OK) err = nvs_flash_init();
    }
    if (err == ESP_OK) err = nvs_open("cartos", NVS_READWRITE, &store);
    ready = err == ESP_OK;
    if (!ready) ESP_LOGE("store", "settings will not be kept: %s", esp_err_to_name(err));
}

static const char *name_of(uint32_t id)
{
    static char name[12];
    (void)snprintf(name, sizeof(name), "s%u", (unsigned)id);
    return name;
}

bool adv_store_load(uint32_t id, uint32_t *out) { return ready && nvs_get_u32(store, name_of(id), out) == ESP_OK; }

void adv_store_save(uint32_t id, uint32_t value)
{
    if (!ready) return;
    esp_err_t err = nvs_set_u32(store, name_of(id), value);
    if (err == ESP_OK) err = nvs_commit(store);
    if (err != ESP_OK) ESP_LOGE("store", "not kept: %s", esp_err_to_name(err));
}
