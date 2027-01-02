#ifndef SETTINGS_WIFI_PAGE_H
#define SETTINGS_WIFI_PAGE_H

/* The pages for Wi-Fi: what there is, and the key of one. Each is a Screen that
 * takes the place of the one before. */
#include "cart_ui.h"
#include "cart_wifi_v1.h"

#define WIFI_ROWS 7u

typedef struct {
    uint16_t         svc;  /* 0 = this device has none */
    uint8_t          page; /* 0 = neither is open */
    cart_wifi_info_t now;
    uint32_t         req;  /* under way, 0 = nothing */
    uint16_t         op;
    cart_err_t       err;  /* of the last one */
    bool             looked; /* there has been a list */
    uint32_t         count, first;
    char             name[CART_WIFI_NAME_MAX + 1u]; /* of the network chosen */
    bool             kept;
    uint32_t         screen, sw, line, list, row[WIFI_ROWS], again; /* nodes */
    uint32_t         sheet, join, forget, close;
    uint32_t         input, go;
    char             text[96];
    char             key[CART_UI_TEXT_MAX + 1u];
} wifi_page_t;

/* For the line of the settings: "已连接 name" and the like. */
const char *wifi_page_line(wifi_page_t *p);
cart_err_t  wifi_page_look(wifi_page_t *p);
/* In place of the Screen old. */
cart_err_t  wifi_page_open(wifi_page_t *p, cart_ui_t *ui, uint32_t old);
/* out_done: back to the settings, in place of p->screen. */
cart_err_t  wifi_page_event(wifi_page_t *p, cart_ui_t *ui, const cart_event_t *ev, bool *out_done);

#endif /* SETTINGS_WIFI_PAGE_H */
