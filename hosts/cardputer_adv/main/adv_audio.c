/* The interrupt moves sound from a ring into the DMA buffer that has just been
 * played, so what is queued is known to the frame and pausing takes effect after
 * the 20 ms in those buffers. Always 16-bit stereo on the wire. */
#include "board.h"

#include "driver/i2s_std.h"
#include "esp_log.h"

#include <stdatomic.h>
#include <string.h>

#define PIN_BCLK 41
#define PIN_WS   43
#define PIN_DATA 42
#define ADDRESS  0x18
#define BUFFERS  4u
#define FRAMES   240u  /* per buffer */
#define RING     5120u /* frames, over 100 ms at 48 kHz */

static i2c_master_dev_handle_t codec;
static i2s_chan_handle_t       tx;
static portMUX_TYPE            mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t                ring[RING]; /* left and right */
static uint32_t                head, fill; /* under mux, like the next ones */
static uint32_t                in_dma[BUFFERS], oldest;
static bool                    paused, dry;
static atomic_uint             gaps;
static uint32_t                rate; /* audio task, like the rest */
static uint16_t                channels;
static bool                    is_open;

static bool IRAM_ATTR played(i2s_chan_handle_t c, i2s_event_data_t *e, void *ctx)
{
    (void)c;
    (void)ctx;
    uint32_t *out = (uint32_t *)e->dma_buf;
    portENTER_CRITICAL_ISR(&mux);
    const uint32_t n = paused ? 0u : fill < FRAMES ? fill : FRAMES;
    for (uint32_t i = 0u; i < n; ++i) {
        out[i] = ring[head];
        head = head + 1u == RING ? 0u : head + 1u;
    }
    fill -= n;
    for (uint32_t i = n; i < FRAMES; ++i) out[i] = 0u;
    if (n != 0u && fill == 0u) dry = true;
    in_dma[oldest] = n;
    oldest = (oldest + 1u) % BUFFERS;
    portEXIT_CRITICAL_ISR(&mux);
    return false;
}

static bool set(uint8_t reg, uint8_t value)
{
    return i2c_master_transmit(codec, (const uint8_t[]){reg, value}, 2u, 50) == ESP_OK;
}

static bool start_codec(void)
{
    /* Clocked by the bit clock times 8, which is 256 times any sample rate. */
    return set(0x00, 0x80) && set(0x01, 0xB5) && set(0x02, 0x18) && set(0x09, 0x0C) && /* 16 bit */
           set(0x0D, 0x01) && set(0x12, 0x00) && set(0x13, 0x10) && set(0x32, 0xBF) && set(0x37, 0x08);
}

void adv_audio_sleep(bool on)
{
    /* Silent first, then the converter and the references off. */
    const bool ok = on ? set(0x32, 0x00) && set(0x12, 0x02) && set(0x0D, 0xFA) : start_codec();
    if (!ok) ESP_LOGE("audio", "no answer");
}

bool adv_audio_init(i2c_master_bus_handle_t bus)
{
    const i2c_device_config_t dev = {.device_address = ADDRESS, .scl_speed_hz = 400000u};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev, &codec));
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    chan.dma_desc_num = BUFFERS;
    chan.dma_frame_num = FRAMES;
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &tx, NULL));
    const i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(44100),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = PIN_BCLK, .ws = PIN_WS, .dout = PIN_DATA, .din = I2S_GPIO_UNUSED}
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &std));
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(tx, &(i2s_event_callbacks_t){.on_sent = played}, NULL));
    const bool ok = start_codec();
    if (!ok) ESP_LOGE("audio", "no answer");
    return ok;
}

uint32_t adv_audio_gaps(void) { return atomic_load(&gaps); }

static void pcm_clear(void *ctx)
{
    (void)ctx;
    portENTER_CRITICAL(&mux);
    head = fill = 0u;
    dry = false;
    portEXIT_CRITICAL(&mux);
}

static cart_err_t pcm_open(void *ctx, uint32_t hz, uint16_t n)
{
    if (is_open) return CART_ERR_BUSY;
    if (hz < 8000u || hz > 48000u || n < 1u || n > 2u) return CART_ERR_VERSION;
    pcm_clear(ctx);
    if (hz != rate) {
        if (rate != 0u) (void)i2s_channel_disable(tx);
        rate = 0u;
        const i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(hz);
        if (i2s_channel_reconfig_std_clock(tx, &clk) != ESP_OK) return CART_ERR_IO;
        static const uint8_t silence[FRAMES * 4u];
        for (unsigned i = 0; i < BUFFERS; ++i) {
            size_t loaded;
            (void)i2s_channel_preload_data(tx, silence, sizeof(silence), &loaded);
        }
        memset(in_dma, 0, sizeof(in_dma));
        oldest = 0u;
        if (i2s_channel_enable(tx) != ESP_OK) return CART_ERR_IO;
        rate = hz; /* keeps running, silent between tracks: stopping the clock clicks */
    }
    channels = n;
    paused = false;
    is_open = true;
    return CART_OK;
}

static void pcm_close(void *ctx)
{
    pcm_clear(ctx);
    is_open = false;
}

static cart_err_t pcm_write(void *ctx, const int16_t *s, size_t frames)
{
    (void)ctx;
    portENTER_CRITICAL(&mux);
    const bool fits = frames <= RING - fill;
    uint32_t at = (head + fill) % RING;
    portEXIT_CRITICAL(&mux);
    if (!fits) return CART_ERR_BUSY;
    /* Only this task adds, and the interrupt does not look beyond fill. */
    for (size_t i = 0u; i < frames; ++i) {
        const int16_t left = s[i * channels], right = s[i * channels + channels - 1u];
        ring[at] = (uint32_t)(uint16_t)left | (uint32_t)(uint16_t)right << 16;
        at = at + 1u == RING ? 0u : at + 1u;
    }
    portENTER_CRITICAL(&mux);
    const bool gap = dry;
    dry = false;
    fill += (uint32_t)frames;
    portEXIT_CRITICAL(&mux);
    if (gap) atomic_fetch_add(&gaps, 1u);
    return CART_OK;
}

static size_t pcm_queued(void *ctx)
{
    (void)ctx;
    portENTER_CRITICAL(&mux);
    size_t n = fill;
    for (unsigned i = 0; i < BUFFERS; ++i) n += in_dma[i];
    portEXIT_CRITICAL(&mux);
    return n;
}

static void pcm_pause(void *ctx, bool on)
{
    (void)ctx;
    portENTER_CRITICAL(&mux);
    paused = on;
    portEXIT_CRITICAL(&mux);
}

/* Main task. What is next in the ring is heard 20 ms from now. */
static bool listen_read(void *ctx, int16_t *mono, size_t n, uint32_t *hz)
{
    (void)ctx;
    portENTER_CRITICAL(&mux);
    uint32_t at = head;
    const uint32_t there = paused ? 0u : fill;
    portEXIT_CRITICAL(&mux);
    if (there == 0u) return false;
    /* Copied without the lock: the worst that can happen is a wrong picture. */
    for (size_t i = 0u; i < n; ++i) {
        const uint32_t both = ring[at];
        mono[i] = i < there ? (int16_t)(((int16_t)(both & 0xFFFFu) + (int16_t)(both >> 16)) / 2) : 0;
        at = at + 1u == RING ? 0u : at + 1u;
    }
    *hz = rate;
    return true;
}

cart_listen_t adv_audio_listen(void) { return (cart_listen_t){.read = listen_read}; }

cart_pcm_api_t adv_audio_pcm(void)
{
    return (cart_pcm_api_t){
        .open = pcm_open, .close = pcm_close, .write = pcm_write, .queued = pcm_queued,
        .pause = pcm_pause, .clear = pcm_clear
    };
}
