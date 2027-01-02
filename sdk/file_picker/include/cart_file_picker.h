#ifndef CARTOS_SDK_FILE_PICKER_H
#define CARTOS_SDK_FILE_PICKER_H

#include "cart_files_v1.h"
#include "cart_ui.h"

/* Folders and files in a list, for choosing one. The same on a touch screen and
 * with keys. An application says which endings it can use and gets a path, which
 * the service that reads such files takes.
 *
 * Lives in the app's state, zeroed at first. Either the list alone inside a page
 * of the application, cart_picker_list(), or a whole page with a title and what
 * leads back, cart_picker_page(). Functions that take ui add to its pending
 * batch, and only cart_picker_event() commits. */
#define CART_PICKER_ROWS 14u
#define CART_PICKER_KEYS 5u
#define CART_PICKER_PATH_CAP (CART_FILES_URI_MAX + 1u)

typedef enum {
    CART_PICKER_NONE = 0,   /* not for the picker */
    CART_PICKER_DONE = 1,   /* dealt with */
    CART_PICKER_MOVED = 2,  /* in another folder, not committed yet */
    CART_PICKER_PICKED = 3, /* a file: path */
    CART_PICKER_FAILED = 4  /* the interface did not take it: err */
} cart_picker_result_t;

typedef struct {
    uint32_t node;  /* 0 = not needed for so few */
    uint32_t index; /* in the folder, UINT32_MAX = nothing in this row */
    bool     is_dir;
} cart_picker_row_t;

typedef struct {
    uint16_t          svc_id;  /* 0 = no service, and nothing below works */
    bool              endings; /* files say what they are, set by the application */
    bool              truncated;
    bool              try_top; /* fall back to "" if the initial dir fails */
    const char       *types;
    const char       *top;     /* name of the topmost folder, on a page */
    const char       *marked;  /* path of the file in use, NULL = none */
    cart_err_t        err;     /* of the folder, or after FAILED */
    uint32_t          req_id;  /* in-flight async OPEN, 0 = none */
    uint32_t          count;   /* of entries in dir */
    uint32_t          at;      /* the list opens here */
    uint32_t          current; /* entry that is marked, UINT32_MAX = not here */
    uint32_t          parent, list, rows;
    uint32_t          page, title, key[CART_PICKER_KEYS]; /* 0 = list alone */
    cart_picker_row_t row[CART_PICKER_ROWS];
    char              dir[CART_PICKER_PATH_CAP];  /* shown, "" = the top */
    char              path[CART_PICKER_PATH_CAP]; /* picked last */
    char              target[CART_FILES_NAME_MAX + 1u];
    uint8_t           io[CART_FILES_OPEN_MAX];
} cart_picker_t;

/* types as in cart_files_v1.h, kept by reference. rows: at a time, at most.
 * False if this host has no files service or does not grant it. */
bool cart_picker_init(cart_picker_t *p, const char *types, uint32_t rows);

/* Reads the folder path is in, to open at path. The top if that is gone. */
void cart_picker_open(cart_picker_t *p, const char *path);

void cart_picker_list(cart_picker_t *p, cart_ui_t *ui, uint32_t parent);
void cart_picker_page(cart_picker_t *p, cart_ui_t *ui, uint32_t parent, const char *top);
void cart_picker_remove(cart_picker_t *p, cart_ui_t *ui);

/* What is in use, shown as such. path is kept by reference: call again when what
 * it holds has changed. */
void cart_picker_mark(cart_picker_t *p, cart_ui_t *ui, const char *path);

cart_picker_result_t cart_picker_event(cart_picker_t *p, cart_ui_t *ui, const cart_event_t *ev);
/* To the folder above. False at the top. */
bool cart_picker_up(cart_picker_t *p, cart_ui_t *ui);
/* The first file of the folder, to path. */
bool cart_picker_first(cart_picker_t *p);
/* Why there is nothing to choose, or not everything. NULL if all is well. */
const char *cart_picker_problem(const cart_picker_t *p);

/* Of a path: the length up to the last '/', and what follows it. */
size_t      cart_path_parent(const char *path);
const char *cart_path_name(const char *path);
/* A name without its ending. */
size_t      cart_path_stem(const char *name);

#endif /* CARTOS_SDK_FILE_PICKER_H */
