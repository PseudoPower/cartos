#ifndef CARTOS_STUB_UI_H
#define CARTOS_STUB_UI_H

/* ui.tree v1 double: keeps the tree, draws nothing. */
#include "cart_ui_v1.h"
#include "hl_env.h"

#define STUB_UI_NODES          48u
#define STUB_UI_TEXT           64u
#define STUB_UI_TOP_BAR_HEIGHT 48u

typedef struct {
    uint32_t                   id;
    uint32_t                   parent;
    uint32_t                   kind;
    uint32_t                   value[CART_UI_PROP_FONT_PX + 1];   /* numbers, by property */
    char                       text[STUB_UI_TEXT];            /* PROP_TEXT, cut to fit */
    const cart_surface_desc_t *surface;                       /* one reference held */
} stub_ui_node_t;

typedef struct {
    stub_ui_node_t node[STUB_UI_NODES]; /* siblings keep their display order */
    uint32_t       count;
} stub_ui_tree_t;

typedef struct {
    cart_sys_hal_t      sys;
    cart_service_t      svc;
    uint16_t            svc_id; /* learned from the first call */
    cart_ui_metrics_t   metrics;
    stub_ui_tree_t      tree;
    stub_ui_tree_t      next;
    uint32_t            commits;
    cart_refresh_hint_t hint;
} stub_ui_t;

void stub_ui_init(stub_ui_t *ui, const cart_sys_hal_t *sys);
const stub_ui_node_t *stub_ui_find(const stub_ui_t *ui, uint32_t id);
/* nth child (from 0) or NULL. */
const stub_ui_node_t *stub_ui_child(const stub_ui_t *ui, uint32_t parent, uint32_t nth);
/* What a user or the list widget would cause, aimed at the running app. */
void stub_ui_emit(const stub_ui_t *ui, hl_env_t *env, const cart_ui_event_t *ev);

#endif
