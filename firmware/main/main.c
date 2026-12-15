#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "motion_detector.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include <unistd.h>

#define LED_PIN 15
#define LED_COUNT 150
#define LED_BRIGHTNESS_CAP 64
#define UDP_PORT 4210
#define CSI_BINS 64
#define CSI_BASELINE_FRAMES 72

static const char *TAG = "wifi_ghost";
static led_strip_handle_t s_strip;
static motion_detector_t s_detector;
static portMUX_TYPE s_station_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_station_mac[6];
static bool s_station_connected;
static volatile bool s_reset_requested = false;
static volatile bool s_calibration_requested = false;
static volatile bool s_baseline_ready = false;
static volatile uint8_t s_mode = 0;
static volatile uint8_t s_sensitivity = 48;
static volatile uint32_t s_last_probe_ms = 0;
static volatile uint32_t s_last_csi_ms = 0;
static uint32_t s_last_sample_ms = 0;
static volatile bool s_client_seen = false;
static uint32_t s_last_ack_ms = 0;
static volatile uint32_t s_csi_packets = 0;
static volatile uint8_t s_motion_score = 0;
static volatile uint8_t s_trigger_score = 0;
static volatile motion_state_t s_motion_state = MD_IDLE;
static volatile uint8_t s_radio_bins[8] = {0};
static volatile uint32_t s_last_radio_ms = 0;
static float s_radio_levels[8];
static float s_display_level;
static volatile uint16_t s_led_count = 60;
static volatile uint16_t s_baseline_frames = 0;

static void wifi_station_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    portENTER_CRITICAL(&s_station_lock);
    if (id == WIFI_EVENT_AP_STACONNECTED) {
        const wifi_event_ap_staconnected_t *event = data;
        memcpy(s_station_mac, event->mac, sizeof(s_station_mac));
        s_station_connected = true;
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        s_station_connected = false;
    }
    portEXIT_CRITICAL(&s_station_lock);
    s_reset_requested = true;
    s_baseline_ready = false;
    s_baseline_frames = 0;
    s_motion_state = MD_IDLE;
    s_motion_score = 0;
}

static void csi_rx_callback(void *ctx, wifi_csi_info_t *info)
{
    (void)ctx;
    if (info == NULL || info->buf == NULL || info->len < MD_BINS * 2 + 4 ||
        info->rx_ctrl.cwb != 0 || info->rx_ctrl.rx_state != 0) return;

    portENTER_CRITICAL(&s_station_lock);
    bool from_station = s_station_connected && memcmp(info->mac, s_station_mac, 6) == 0;
    portEXIT_CRITICAL(&s_station_lock);
    if (!from_station) return;

    if (s_reset_requested) {
        memset(&s_detector, 0, sizeof(s_detector));
        s_reset_requested = false;
    }
    if (s_calibration_requested) {
        md_start(&s_detector);
        s_calibration_requested = false;
    }
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
    ++s_csi_packets;
    s_last_csi_ms = now;
    /* Keep calibration and dwell times independent of packet bursts. */
    if (s_last_sample_ms && now - s_last_sample_ms < 40) return;
    s_last_sample_ms = now;
    float amplitudes[MD_BINS];
    for (int i = 0; i < MD_BINS; ++i) {
        float a = info->buf[4 + i * 2];
        float b = info->buf[5 + i * 2];
        amplitudes[i] = sqrtf(a * a + b * b);
    }
    md_update(&s_detector, amplitudes, now, s_sensitivity);
    s_baseline_frames = s_detector.frames;
    s_baseline_ready = s_detector.state == MD_STILL || s_detector.state == MD_MOVING;
    s_motion_score = s_detector.score;
    s_trigger_score = s_detector.threshold_score;
    s_motion_state = s_detector.state;
}

static void wifi_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED, wifi_station_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED, wifi_station_event, NULL));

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
        s_client_seen = true;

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
            s_last_radio_ms = now_ms;
        }
        char ack[64];
        motion_state_t state = s_motion_state;
        if (state != MD_IDLE && now_ms - s_last_csi_ms > 700) state = MD_NO_DATA;
        int ack_len = snprintf(ack, sizeof(ack), "WG1 ACK %lu %u %u %u %u %u",
                               (unsigned long)s_csi_packets,
                               (unsigned)s_baseline_frames,
                               s_baseline_ready ? 1U : 0U,
                               state == MD_NO_DATA ? 0U : (unsigned)s_motion_score,
                               (unsigned)s_trigger_score, (unsigned)state);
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

static void render_ghost(void)
{
    float target = 0.0f;
    if (s_motion_state == MD_MOVING && s_trigger_score > 0) {
        float excess = ((float)s_motion_score - s_trigger_score) / s_trigger_score;
        target = fminf(1.0f, fmaxf(0.20f, 0.20f + excess));
    }
    s_display_level += (target - s_display_level) * (target > s_display_level ? 0.35f : 0.18f);
    if (s_display_level < 0.005f) s_display_level = 0.0f;
    uint16_t count = s_led_count;
    float half = count / 2.0f;
    uint8_t hue = (uint8_t)(160.0f * (1.0f - s_display_level));
    for (uint16_t i = 0; i < count; ++i) {
        float distance = fabsf((i + 0.5f) - half);
        float fill = fminf(1.0f, fmaxf(0.0f, s_display_level * half - distance + 0.5f));
        uint8_t brightness = (uint8_t)(fill * LED_BRIGHTNESS_CAP);
        uint8_t r, g, b;
        hsv(hue, brightness, &r, &g, &b);
        led_strip_set_pixel(s_strip, i, r, g, b);
    }
}

static void render_constellation(uint32_t now_ms)
{
    bool fresh = now_ms - s_last_radio_ms <= 3000;
    uint16_t count = s_led_count;
    for (int band = 0; band < 8; ++band) {
        float target = fresh ? s_radio_bins[band] / 40.0f : 0.0f;
        s_radio_levels[band] += 0.20f * (target - s_radio_levels[band]);
        if (s_radio_levels[band] < 0.005f) s_radio_levels[band] = 0.0f;
    }
    for (uint16_t i = 0; i < count; ++i) {
        uint8_t band = (uint8_t)((i * 8) / count);
        uint16_t start = (band * count + 7) / 8;
        uint16_t end = ((band + 1) * count + 7) / 8;
        float fill = s_radio_levels[band] * (end - start);
        float pixel_level = fminf(1.0f, fmaxf(0.0f, fill - (i - start)));
        uint8_t brightness = (uint8_t)(pixel_level * LED_BRIGHTNESS_CAP);
        uint8_t r, g, b;
        hsv((uint8_t)(170 + band * 11), brightness, &r, &g, &b);
        led_strip_set_pixel(s_strip, i, r, g, b);
    }
}

static void render_task(void *arg)
{
    (void)arg;
    TickType_t frame = xTaskGetTickCount();
    bool was_active = false;
    while (true) {
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
        bool active = s_client_seen && now - s_last_probe_ms <= 1200;
        if (active) {
            if (now - s_last_csi_ms > 700 && s_mode == 0) {
                s_display_level = 0.0f;
                for (uint16_t i = 0; i < s_led_count; ++i) led_strip_set_pixel(s_strip, i, 0, 0, 0);
            } else if (s_mode == 0) render_ghost();
            else render_constellation(now);
            for (uint16_t i = s_led_count; i < LED_COUNT; ++i) led_strip_set_pixel(s_strip, i, 0, 0, 0);
            led_strip_refresh(s_strip);
        } else if (was_active) {
            s_display_level = 0.0f;
            led_strip_clear(s_strip);
        }
        was_active = active;
        vTaskDelayUntil(&frame, pdMS_TO_TICKS(25));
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
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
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
    wifi_start();
    if (xTaskCreate(command_task, "ghost_udp", 4096, NULL, 5, NULL) != pdPASS ||
        xTaskCreate(render_task, "ghost_led", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Task allocation failed");
        abort();
    }
    ESP_LOGI(TAG, "Wi-Fi Ghost ready: GPIO15, %d pixels max, UDP %u", LED_COUNT, UDP_PORT);
}
