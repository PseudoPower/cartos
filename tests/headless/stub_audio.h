#ifndef CARTOS_STUB_AUDIO_H
#define CARTOS_STUB_AUDIO_H

/* audio v1 double: a player whose clock the test turns. */
#include "cart_audio_v1.h"
#include "hl_env.h"

typedef struct {
    cart_service_t     svc;
    uint16_t           svc_id;
    cart_audio_state_t state;
    char               uri[CART_AUDIO_URI_MAX + 1u];
} stub_audio_t;

void stub_audio_init(stub_audio_t *a);
/* Finish LOADING: PLAYING for err == CART_OK, else ERROR. Posts the change. */
void stub_audio_opened(stub_audio_t *a, hl_env_t *env, cart_err_t err, uint32_t duration_ms);
/* Posts progress, or ENDED at the end. Does nothing unless PLAYING. */
void stub_audio_advance(stub_audio_t *a, hl_env_t *env, uint32_t ms);

#endif
