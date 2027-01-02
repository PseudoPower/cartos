#include "host_main.h"
#include "ref_apps.h"

int main(int argc, char **argv)
{
    const host_product_t product = {
        .apps = &cart_ref_apps, .player_apps = &cart_ref_player_apps,
        .disk_apps = &cart_ref_player_disk_apps, .weread_apps = &cart_ref_weread_apps,
        .weread_keys_apps = &cart_ref_weread_keys_apps,
        .wifi_apps = &cart_ref_wifi_apps, .home = "launcher", .reader = "inkbook_reader"
    };
    return cartos_host_main(argc, argv, &product);
}
