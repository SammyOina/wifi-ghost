#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include <unistd.h>

#define LED_PIN GPIO_NUM_15
#define LED_COUNT 150
#define LED_BRIGHTNESS_CAP 64
#define UDP_PORT 4210
#define CSI_BINS 64
#define CSI_BASELINE_FRAMES 72

static const char *TAG = "wifi_ghost";
static led_strip_handle_t s_strip;
static QueueHandle_t s_motion_queue;
static volatile bool s_calibrating = false;
static volatile bool s_calibration_requested = false;
static volatile bool s_baseline_ready = false;
static volatile uint8_t s_mode = 0; /* 0 = ghost, 1 = constellation */
static volatile uint8_t s_sensitivity = 48;
static volatile uint32_t s_last_probe_ms = 0;
static uint32_t s_last_ack_ms = 0;
static volatile uint32_t s_csi_packets = 0;
static volatile uint8_t s_radio_bins[8] = {0};
static uint16_t s_led_count = 60;
static float s_baseline[CSI_BINS];
static float s_motion = 0.0f;
static volatile uint16_t s_baseline_frames = 0;
static float s_trail[LED_COUNT];
static float s_pulse_position = -1.0f;
static float s_pulse_energy = 0.0f;
static uint32_t s_last_motion_ms = 0;

typedef struct {
    float motion;
    int8_t rssi;
} motion_sample_t;

static void csi_rx_callback(void *ctx, wifi_csi_info_t *info)
{
    (void)ctx;
    if (info == NULL || info->buf == NULL || info->len < 16) return;

    if (s_calibration_requested) {
        memset(s_baseline, 0, sizeof(s_baseline));
        s_baseline_frames = 0;
        s_baseline_ready = false;
        s_calibrating = true;
        s_calibration_requested = false;
    }

    const uint8_t *raw = (const uint8_t *)info->buf;
    int offset = info->first_word_invalid ? 4 : 0;
    int pairs = (info->len - offset) / 2;
    int used = pairs < CSI_BINS ? pairs : CSI_BINS;
    if (used < 8) return;
    ++s_csi_packets;

    float amplitudes[CSI_BINS];
    float mean = 0.0f;
    for (int i = 0; i < used; ++i) {
        float in_phase = (int8_t)raw[offset + i * 2];
        float quadrature = (int8_t)raw[offset + i * 2 + 1];
        amplitudes[i] = sqrtf(in_phase * in_phase + quadrature * quadrature);
        mean += amplitudes[i];
    }
    mean /= (float)used;

    float motion = 0.0f;
    if (!s_baseline_ready || s_calibrating) {
        ++s_baseline_frames;
        for (int i = 0; i < used; ++i) {
            s_baseline[i] += (amplitudes[i] - s_baseline[i]) / (float)s_baseline_frames;
        }
        if (s_baseline_frames >= CSI_BASELINE_FRAMES) {
            s_baseline_ready = true;
            s_calibrating = false;
        }
    } else {
        float difference = 0.0f;
        for (int i = 0; i < used; ++i) {
            difference += fabsf(amplitudes[i] - s_baseline[i]);
            /* Slowly follow room drift without swallowing quick movement. */
            s_baseline[i] = 0.997f * s_baseline[i] + 0.003f * amplitudes[i];
        }
        float scale = mean + 18.0f;
        motion = fminf(1.0f, (difference / (float)used) / scale * 3.2f);
    }

    motion_sample_t sample = {.motion = motion, .rssi = info->rx_ctrl.rssi};
    if (s_motion_queue != NULL) xQueueSend(s_motion_queue, &sample, 0);
}

static void wifi_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    wifi_config_t ap = {0};
    strcpy((char *)ap.ap.ssid, "WiFi-Ghost");
    strcpy((char *)ap.ap.password, "ghost-field");
    ap.ap.ssid_len = strlen("WiFi-Ghost");
    ap.ap.channel = 6;
    ap.ap.max_connection = 1;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());

    wifi_csi_config_t csi = {
        .lltf_en = true,
        .htltf_en = false,
        .stbc_htltf2_en = false,
        .ltf_merge_en = true,
        .channel_filter_en = false,
        .manu_scale = false,
        .shift = 0,
    };
    ESP_ERROR_CHECK(esp_wifi_set_csi_config(&csi));
    ESP_ERROR_CHECK(esp_wifi_set_csi_rx_cb(csi_rx_callback, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_csi(true));
}

static void parse_radio_bins(char *payload)
{
    uint8_t bins[8] = {0};
    char *save = NULL;
    char *token = strtok_r(payload, ",", &save);
    for (int i = 0; i < 8 && token != NULL; ++i) {
        int value = atoi(token);
        bins[i] = (uint8_t)(value < 0 ? 0 : (value > 40 ? 40 : value));
        token = strtok_r(NULL, ",", &save);
    }
    for (int i = 0; i < 8; ++i) s_radio_bins[i] = bins[i];
}

static void command_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        ESP_LOGE(TAG, "UDP socket create failed");
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_port = htons(UDP_PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(sock, (struct sockaddr *)&local, sizeof(local)) != 0) {
        ESP_LOGE(TAG, "UDP bind failed");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    char packet[160];
    while (true) {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        int n = recvfrom(sock, packet, sizeof(packet) - 1, 0, (struct sockaddr *)&peer, &peer_len);
        if (n <= 0) continue;
        packet[n] = '\0';
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
        s_last_probe_ms = now_ms;

        if (strncmp(packet, "WG1 PING", 8) == 0) {
            if (now_ms - s_last_ack_ms < 500) continue;
            s_last_ack_ms = now_ms;
        }
        if (strncmp(packet, "WG1 CAL", 7) == 0) {
            s_calibration_requested = true;
            ESP_LOGI(TAG, "Room calibration started");
        } else if (strncmp(packet, "WG1 MODE GHOST", 14) == 0) {
            s_mode = 0;
        } else if (strncmp(packet, "WG1 MODE RADIO", 14) == 0) {
            s_mode = 1;
        } else if (strncmp(packet, "WG1 SENS ", 9) == 0) {
            int value = atoi(packet + 9);
            s_sensitivity = (uint8_t)(value < 1 ? 1 : (value > 100 ? 100 : value));
        } else if (strncmp(packet, "WG1 COUNT ", 10) == 0) {
            int value = atoi(packet + 10);
            s_led_count = (uint16_t)(value < 1 ? 1 : (value > LED_COUNT ? LED_COUNT : value));
        } else if (strncmp(packet, "WG1 RBINS ", 10) == 0) {
            parse_radio_bins(packet + 10);
        }
        char ack[64];
        int ack_len = snprintf(ack, sizeof(ack), "WG1 ACK %lu %u %u",
                               (unsigned long)s_csi_packets,
                               (unsigned)s_baseline_frames,
                               s_baseline_ready ? 1U : 0U);
        if (ack_len > 0) sendto(sock, ack, (size_t)ack_len, 0, (struct sockaddr *)&peer, peer_len);
    }
}

static void hsv(uint8_t hue, uint8_t value, uint8_t *r, uint8_t *g, uint8_t *b)
{
    uint8_t region = hue / 43;
    uint8_t remainder = (hue - region * 43) * 6;
    uint8_t p = 0;
    uint8_t q = (uint16_t)value * (255 - remainder) / 255;
    uint8_t t = (uint16_t)value * remainder / 255;
    switch (region) {
        case 0: *r = value; *g = t; *b = p; break;
        case 1: *r = q; *g = value; *b = p; break;
        case 2: *r = p; *g = value; *b = t; break;
        case 3: *r = p; *g = q; *b = value; break;
        case 4: *r = t; *g = p; *b = value; break;
        default: *r = value; *g = p; *b = q; break;
    }
}

static void render_ghost(uint32_t now_ms)
{
    float threshold = 0.11f + (100 - s_sensitivity) * 0.0028f;
    float energy = s_motion;
    s_motion *= 0.88f;
    if (energy > threshold && now_ms - s_last_motion_ms > 110) {
        s_last_motion_ms = now_ms;
        if (s_pulse_position < 0.0f) s_pulse_position = 0.0f;
        s_pulse_energy = fmaxf(s_pulse_energy, fminf(1.0f, energy * 1.9f));
    }
    if (s_pulse_position >= 0.0f) {
        s_pulse_position += 2.3f;
        s_pulse_energy *= 0.975f;
        if (s_pulse_position >= s_led_count || s_pulse_energy < 0.025f) s_pulse_position = -1.0f;
    }

    for (uint16_t i = 0; i < s_led_count; ++i) {
        s_trail[i] *= 0.90f;
        float d = s_pulse_position < 0.0f ? 999.0f : fabsf((float)i - s_pulse_position);
        float wave = s_pulse_energy * expf(-d * 0.22f);
        float breath = 0.025f + 0.02f * (0.5f + 0.5f * sinf(now_ms * 0.001f + i * 0.08f));
        float level = fminf(1.0f, fmaxf(breath, wave + s_trail[i]));
        s_trail[i] = fmaxf(s_trail[i], wave * 0.70f);
        uint8_t brightness = (uint8_t)(level * LED_BRIGHTNESS_CAP);
        uint8_t r, g, b;
        hsv((uint8_t)(150 + i * 0.18f + now_ms / 70), brightness, &r, &g, &b);
        led_strip_set_pixel(s_strip, i, r, g, b);
    }
}

static void render_constellation(uint32_t now_ms)
{
    uint8_t bins[8];
    for (int i = 0; i < 8; ++i) bins[i] = s_radio_bins[i];
    uint16_t width = s_led_count / 8;
    if (width == 0) width = 1;
    for (uint16_t i = 0; i < s_led_count; ++i) {
        uint8_t band = (uint8_t)((i * 8) / s_led_count);
        float activity = sqrtf(bins[band] / 40.0f);
        uint16_t local = i % width;
        float twinkle = 0.25f + 0.75f * (0.5f + 0.5f * sinf(now_ms * (0.002f + band * 0.0002f) + local * 1.7f + band));
        uint8_t brightness = (uint8_t)((0.015f + activity * twinkle) * LED_BRIGHTNESS_CAP);
        uint8_t r, g, b;
        hsv((uint8_t)(175 + band * 10 + local * 2), brightness, &r, &g, &b);
        led_strip_set_pixel(s_strip, i, r, g, b);
    }
}

static void render_task(void *arg)
{
    (void)arg;
    motion_sample_t sample;
    uint32_t last_frame = 0;
    while (true) {
        if (xQueueReceive(s_motion_queue, &sample, pdMS_TO_TICKS(12)) == pdTRUE) {
            s_motion = fmaxf(s_motion, sample.motion);
        }
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if (now - last_frame < 25) continue;
        last_frame = now;
        if (now - s_last_probe_ms > 1200) s_motion = 0.0f;
        if (s_mode == 0) render_ghost(now);
        else render_constellation(now);
        led_strip_refresh(s_strip);
    }
}

void app_main(void)
{
    esp_err_t nvs = nvs_flash_init();
    if (nvs == ESP_ERR_NVS_NO_FREE_PAGES || nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    } else {
        ESP_ERROR_CHECK(nvs);
    }

    led_strip_config_t strip_config = {
        .strip_gpio_num = LED_PIN,
        .max_leds = LED_COUNT,
        .led_model = LED_MODEL_WS2812,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .flags.invert_out = false,
    };
    led_strip_rmt_config_t rmt_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .mem_block_symbols = 64,
        .flags.with_dma = false,
    };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_config, &rmt_config, &s_strip));
    ESP_ERROR_CHECK(led_strip_clear(s_strip));
    ESP_ERROR_CHECK(led_strip_refresh(s_strip));
    s_motion_queue = xQueueCreate(4, sizeof(motion_sample_t));
    if (s_motion_queue == NULL) ESP_LOGE(TAG, "CSI queue allocation failed");

    wifi_start();
    xTaskCreate(command_task, "ghost_udp", 4096, NULL, 5, NULL);
    xTaskCreate(render_task, "ghost_led", 4096, NULL, 4, NULL);
    ESP_LOGI(TAG, "Wi-Fi Ghost ready: GPIO15, %d pixels max, UDP %u", LED_COUNT, UDP_PORT);
}
