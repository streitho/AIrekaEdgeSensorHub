#include "mr60fda2_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "led_strip.h"
#include "nvs.h"
#include "nvs_flash.h"

#define RADAR_UART_NUM      UART_NUM_1
#define RADAR_UART_BUF_SZ   1024
#define SOFTAP_SSID         "AIreka-MR60FDA2"
#define MAX_WS_CLIENTS      8

static SemaphoreHandle_t g_state_mux;
static mr60_hub_state_t g_state;
static bool g_led_enabled = true;
static bool g_ext_antenna = false;
static char g_sta_ip[20] = "0.0.0.0";
static char g_sta_ssid[33] = "";

static led_strip_handle_t g_led_strip = NULL;
static i2c_master_bus_handle_t g_i2c_bus = NULL;
static i2c_master_dev_handle_t g_bh1750_dev = NULL;
static httpd_handle_t g_httpd = NULL;
static volatile bool g_urgent_push = false;

/* ---------------- XIAO ESP32-C6 RF Switch & Status LEDs ---------------- */

static void init_xiao_c6_gpio_and_led(void) {
    /* Power on FM8625H RF antenna switch (GPIO3 LOW) + select antenna (GPIO14) */
    gpio_config_t io_cfg = {
        .pin_bit_mask = (1ULL << XIAO_RF_SW_EN_GPIO) |
                        (1ULL << XIAO_ANT_SEL_GPIO) |
                        (1ULL << XIAO_USER_LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_cfg);
    gpio_set_level(XIAO_RF_SW_EN_GPIO, 0);
    gpio_set_level(XIAO_ANT_SEL_GPIO, g_ext_antenna ? 1 : 0);
    gpio_set_level(XIAO_USER_LED_GPIO, 1); /* Active-LOW off */

    /* Onboard WS2812 RGB status LED on GPIO1 */
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = MR60_WS2812_GPIO,
        .max_leds = 1,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .led_model = LED_MODEL_WS2812,
        .flags.invert_out = false,
    };
    led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .flags.with_dma = false,
    };
    if (led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &g_led_strip) == ESP_OK) {
        led_strip_clear(g_led_strip);
    }
}

static void update_status_leds(bool presence, bool fall, uint32_t tick_count) {
    /* XIAO yellow LED: ON (0) when presence or fall is active */
    gpio_set_level(XIAO_USER_LED_GPIO, (presence || fall) ? 0 : 1);

    if (!g_led_strip) return;
    if (!g_led_enabled) {
        led_strip_clear(g_led_strip);
        return;
    }

    uint8_t r = 0, g = 0, b = 0;
    if (fall) {
        /* Urgent 5 Hz flashing red on fall alert */
        bool flash_hi = ((tick_count % 2U) == 0U);
        r = flash_hi ? 200 : 24;
    } else if (presence) {
        /* Emerald cyan when human presence detected */
        g = 42;
        b = 28;
    } else {
        /* Subtle dim blue idle indicator */
        b = 8;
    }
    led_strip_set_pixel(g_led_strip, 0, r, g, b);
    led_strip_refresh(g_led_strip);
}

/* ---------------- BH1750 I2C Ambient Light Sensor (GPIO22/23) ---------------- */

static void init_bh1750_i2c(void) {
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = MR60_I2C_SDA_GPIO,
        .scl_io_num = MR60_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bus_cfg, &g_i2c_bus) != ESP_OK) {
        return;
    }

    uint8_t detected_addr = 0;
    if (i2c_master_probe(g_i2c_bus, BH1750_I2C_ADDR_PRIMARY, 50) == ESP_OK) {
        detected_addr = BH1750_I2C_ADDR_PRIMARY;
    } else if (i2c_master_probe(g_i2c_bus, BH1750_I2C_ADDR_ALT, 50) == ESP_OK) {
        detected_addr = BH1750_I2C_ADDR_ALT;
    } else {
        return;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = detected_addr,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(g_i2c_bus, &dev_cfg, &g_bh1750_dev) != ESP_OK) {
        return;
    }

    uint8_t cmd_power_on = 0x01;
    uint8_t cmd_cont_hres = 0x10;
    if (i2c_master_transmit(g_bh1750_dev, &cmd_power_on, 1, 50) == ESP_OK &&
        i2c_master_transmit(g_bh1750_dev, &cmd_cont_hres, 1, 50) == ESP_OK) {
        xSemaphoreTake(g_state_mux, portMAX_DELAY);
        g_state.bh1750_online = true;
        xSemaphoreGive(g_state_mux);
    }
}

static void poll_bh1750_lux(void) {
    if (!g_bh1750_dev) return;
    uint8_t raw[2] = { 0, 0 };
    if (i2c_master_receive(g_bh1750_dev, raw, 2, 40) == ESP_OK) {
        uint16_t counts = ((uint16_t)raw[0] << 8) | (uint16_t)raw[1];
        float lux = (float)counts / 1.2f;
        xSemaphoreTake(g_state_mux, portMAX_DELAY);
        g_state.ambient_lux = lux;
        g_state.bh1750_online = true;
        xSemaphoreGive(g_state_mux);
    }
}

/* ---------------- MR60FDA2 60GHz Radar UART1 (GPIO16/17) ---------------- */

static void radar_send_raw(const uint8_t *data, size_t len) {
    if (len > 0) {
        uart_write_bytes(RADAR_UART_NUM, data, len);
    }
}

static void init_radar_uart(void) {
    uart_config_t ucfg = {
        .baud_rate = MR60_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(RADAR_UART_NUM, RADAR_UART_BUF_SZ * 2, RADAR_UART_BUF_SZ, 0, NULL, 0);
    uart_param_config(RADAR_UART_NUM, &ucfg);
    uart_set_pin(RADAR_UART_NUM, MR60_UART_TX_GPIO, MR60_UART_RX_GPIO,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

static void radar_uart_task(void *arg) {
    (void)arg;
    mr60_uart_parser_t parser;
    mr60_parser_init(&parser);

    /* Query current mounting height, threshold, and sensitivity once radar boots */
    vTaskDelay(pdMS_TO_TICKS(1200));
    uint8_t query_cmd[8];
    radar_send_raw(query_cmd, mr60_build_cmd_get_params(query_cmd));

    uint8_t rx_buf[128];
    while (1) {
        int n = uart_read_bytes(RADAR_UART_NUM, rx_buf, sizeof(rx_buf), pdMS_TO_TICKS(20));
        if (n > 0) {
            xSemaphoreTake(g_state_mux, portMAX_DELAY);
            bool prev_pres = g_state.human_presence;
            bool prev_fall = g_state.fall_detected;
            int frames = mr60_parser_feed(&parser, rx_buf, (size_t)n, &g_state);
            bool edge = (g_state.human_presence != prev_pres) ||
                        (g_state.fall_detected != prev_fall);
            xSemaphoreGive(g_state_mux);

            if (frames > 0 && edge) {
                g_urgent_push = true;
            }
        }
    }
}

/* ---------------- USB-OTG Serial (0x303A:0x1001) & WebSocket Push ---------------- */

static void init_usb_otg_serial(void) {
    usb_serial_jtag_driver_config_t usb_cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb_cfg.tx_buffer_size = 512;
    usb_cfg.rx_buffer_size = 256;
    usb_serial_jtag_driver_install(&usb_cfg);
}

static void poll_usb_host_commands(void) {
    static char cmd_line[64];
    static size_t cmd_len = 0;

    uint8_t ch = 0;
    while (usb_serial_jtag_read_bytes(&ch, 1, 0) > 0) {
        if (ch == '\r' || ch == '\n') {
            if (cmd_len > 0) {
                cmd_line[cmd_len] = '\0';
                uint8_t frame[13];
                if (strcmp(cmd_line, "PARAMS") == 0) {
                    radar_send_raw(frame, mr60_build_cmd_get_params(frame));
                } else if (strcmp(cmd_line, "RESET") == 0) {
                    radar_send_raw(frame, mr60_build_cmd_factory_reset(frame));
                } else if (strncmp(cmd_line, "HEIGHT=", 7) == 0) {
                    size_t n = mr60_build_cmd_install_height((uint8_t)atoi(cmd_line + 7), frame);
                    radar_send_raw(frame, n);
                } else if (strncmp(cmd_line, "THRESH=", 7) == 0) {
                    size_t n = mr60_build_cmd_height_threshold((uint8_t)atoi(cmd_line + 7), frame);
                    radar_send_raw(frame, n);
                } else if (strncmp(cmd_line, "SENS=", 5) == 0) {
                    size_t n = mr60_build_cmd_sensitivity((uint8_t)atoi(cmd_line + 5), frame);
                    radar_send_raw(frame, n);
                }
                cmd_len = 0;
            }
        } else if (cmd_len + 1 < sizeof(cmd_line)) {
            cmd_line[cmd_len++] = (char)ch;
        } else {
            cmd_len = 0;
        }
    }
}

static void broadcast_ws_async(void *arg) {
    char *json_payload = (char *)arg;
    if (!json_payload) return;

    if (g_httpd) {
        size_t fds = MAX_WS_CLIENTS;
        int client_fds[MAX_WS_CLIENTS] = { 0 };
        if (httpd_get_client_list(g_httpd, &fds, client_fds) == ESP_OK) {
            httpd_ws_frame_t ws_pkt;
            memset(&ws_pkt, 0, sizeof(ws_pkt));
            ws_pkt.payload = (uint8_t *)json_payload;
            ws_pkt.len = strlen(json_payload);
            ws_pkt.type = HTTPD_WS_TYPE_TEXT;

            for (size_t i = 0; i < fds; ++i) {
                if (httpd_ws_get_fd_info(g_httpd, client_fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
                    httpd_ws_send_frame_async(g_httpd, client_fds[i], &ws_pkt);
                }
            }
        }
    }
    free(json_payload);
}

static void publish_sensor_hub_outputs(const mr60_hub_state_t *snap) {
    /* 1. USB-OTG binary frames (0x53 0x59 ... 0x54 0x43) for Fda2UsbSerialReader.kt */
    uint8_t usb_bundle[31];
    size_t usb_len = mr60_encode_hub_usb_bundle(snap, usb_bundle);
    usb_serial_jtag_write_bytes(usb_bundle, usb_len, pdMS_TO_TICKS(15));

    /* 2. Wi-Fi WebSocket JSON broadcast for Fda2UsbSerialReader.kt connectWebSocket() */
    if (g_httpd) {
        char *json_buf = (char *)malloc(320);
        if (json_buf) {
            if (mr60_format_hub_json(snap, json_buf, 320) > 0) {
                if (httpd_queue_work(g_httpd, broadcast_ws_async, json_buf) != ESP_OK) {
                    free(json_buf);
                }
            } else {
                free(json_buf);
            }
        }
    }
}

/* ---------------- Wi-Fi AP+STA & HTTP / WebSocket Server ---------------- */

static void load_nvs_settings(char *ssid_out, size_t ssid_max, char *pass_out, size_t pass_max) {
    ssid_out[0] = '\0';
    pass_out[0] = '\0';
    nvs_handle_t h;
    if (nvs_open("aireka_fda2", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_str(h, "ssid", ssid_out, &ssid_max);
        nvs_get_str(h, "pass", pass_out, &pass_max);
        uint8_t u = 1;
        if (nvs_get_u8(h, "led_en", &u) == ESP_OK) g_led_enabled = (u != 0);
        if (nvs_get_u8(h, "ext_ant", &u) == ESP_OK) g_ext_antenna = (u != 0);
        nvs_close(h);
    }
}

static void save_nvs_wifi(const char *ssid, const char *pass) {
    nvs_handle_t h;
    if (nvs_open("aireka_fda2", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "ssid", ssid);
        nvs_set_str(h, "pass", pass);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void save_nvs_u8(const char *key, uint8_t val) {
    nvs_handle_t h;
    if (nvs_open("aireka_fda2", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, key, val);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void wifi_event_handler(void *arg,
                               esp_event_base_t event_base,
                               int32_t event_id,
                               void *event_data) {
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        if (g_sta_ssid[0] != '\0') {
            esp_wifi_connect();
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        snprintf(g_sta_ip, sizeof(g_sta_ip), "0.0.0.0");
        if (g_sta_ssid[0] != '\0') {
            esp_wifi_connect();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)event_data;
        snprintf(g_sta_ip, sizeof(g_sta_ip), IPSTR, IP2STR(&ev->ip_info.ip));
    }
}

static void init_wifi_apsta(const char *saved_ssid, const char *saved_pass) {
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);

    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL);

    wifi_config_t ap_cfg;
    memset(&ap_cfg, 0, sizeof(ap_cfg));
    snprintf((char *)ap_cfg.ap.ssid, sizeof(ap_cfg.ap.ssid), "%s", SOFTAP_SSID);
    ap_cfg.ap.ssid_len = (uint8_t)strlen(SOFTAP_SSID);
    ap_cfg.ap.channel = 6;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

    wifi_config_t sta_cfg;
    memset(&sta_cfg, 0, sizeof(sta_cfg));
    if (saved_ssid && saved_ssid[0] != '\0') {
        memset(g_sta_ssid, 0, sizeof(g_sta_ssid));
        strncpy(g_sta_ssid, saved_ssid, sizeof(g_sta_ssid) - 1);
        strncpy((char *)sta_cfg.sta.ssid, saved_ssid, sizeof(sta_cfg.sta.ssid) - 1);
        if (saved_pass) {
            strncpy((char *)sta_cfg.sta.password, saved_pass, sizeof(sta_cfg.sta.password) - 1);
        }
    }

    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    esp_wifi_set_ps(WIFI_PS_NONE); /* Disable Wi-Fi power-save for instant WS alerts */
    esp_wifi_start();
}

/* URL query decoder (in-place %XX and '+') */
static void url_decode(char *s) {
    char *dst = s;
    for (const char *src = s; *src; ++src) {
        if (*src == '+') {
            *dst++ = ' ';
        } else if (*src == '%' && src[1] && src[2]) {
            char hex[3] = { src[1], src[2], '\0' };
            *dst++ = (char)strtol(hex, NULL, 16);
            src += 2;
        } else {
            *dst++ = *src;
        }
    }
    *dst = '\0';
}

static const char k_dashboard_html[] =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>AIreka MR60FDA2 60GHz Radar Hub</title>"
    "<style>body{background:#0d1117;color:#e6edf3;font-family:system-ui,sans-serif;margin:18px}"
    ".card{background:#161b22;border:1px solid #30363d;border-radius:10px;padding:14px;margin-bottom:12px}"
    ".val{font-family:monospace;font-size:1.15rem}button,select,input{background:#21262d;color:#e6edf3;"
    "border:1px solid #30363d;border-radius:6px;padding:7px 10px;margin:3px}button{background:#238636;cursor:pointer}"
    ".alert{color:#ff7b72;font-weight:bold}.ok{color:#3fb950}</style></head><body>"
    "<h2>AIreka MR60FDA2 60GHz Radar &amp; Lux Node</h2>"
    "<div class='card'><div id='st' class='val'>Connecting WebSocket...</div></div>"
    "<div class='card'><b>Radar Parameters</b><br>"
    "Mount Height: <select id='h'><option value='0'>2.4m</option><option value='1'>2.5m</option>"
    "<option value='2'>2.6m</option><option value='3' selected>2.7m</option><option value='4'>2.8m</option>"
    "<option value='5'>2.9m</option><option value='6'>3.0m</option></select>"
    "Threshold: <select id='t'><option value='0'>0.0m</option><option value='1'>0.1m</option>"
    "<option value='2' selected>0.2m</option><option value='3'>0.3m</option><option value='4'>0.4m</option>"
    "<option value='5'>0.5m</option><option value='6'>0.6m</option></select>"
    "Sensitivity: <select id='s'><option value='0'>Low (3)</option><option value='1' selected>Med (15)</option>"
    "<option value='2'>High (30)</option></select>"
    "<button onclick=\"fetch('/api/radar?height='+h.value+'&thresh='+t.value+'&sens='+s.value)\">Apply</button>"
    "<button style='background:#9e6a03' onclick=\"fetch('/api/radar?reset=1')\">Reset Radar</button></div>"
    "<div class='card'><b>Wi-Fi Station Setup</b><br>"
    "<input id='ws' placeholder='Wi-Fi SSID'><input id='wp' type='password' placeholder='Password'>"
    "<button onclick=\"fetch('/api/wifi?ssid='+encodeURIComponent(ws.value)+'&pass='+encodeURIComponent(wp.value))\">Join Wi-Fi</button></div>"
    "<script>const el=document.getElementById('st');"
    "function conn(){const s=new WebSocket('ws://'+location.host+'/ws');"
    "s.onmessage=e=>{const d=JSON.parse(e.data);"
    "el.innerHTML='Presence: '+(d.human_presence?'<span class=ok>DETECTED</span>':'Clear')+"
    "' | Fall: '+(d.fall_detected?'<span class=alert>FALL!</span>':'Normal')+"
    "' | Lux: '+d.ambient_lux.toFixed(1)+' lx<br>Height: '+d.install_height_m.toFixed(2)+"
    "'m | Thresh: '+d.height_threshold_m.toFixed(2)+'m | Sens: '+d.sensitivity+' | Frames: '+d.radar_rx_frames;};"
    "s.onclose=()=>setTimeout(conn,1500);}conn();</script></body></html>";

static esp_err_t http_root_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, k_dashboard_html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t http_telemetry_handler(httpd_req_t *req) {
    mr60_hub_state_t snap;
    xSemaphoreTake(g_state_mux, portMAX_DELAY);
    snap = g_state;
    xSemaphoreGive(g_state_mux);

    char core_json[280];
    mr60_format_hub_json(&snap, core_json, sizeof(core_json));

    /* Append STA IP before closing brace */
    size_t len = strlen(core_json);
    if (len > 2 && core_json[len - 1] == '}') {
        core_json[len - 1] = '\0';
    }
    char full_json[384];
    snprintf(full_json, sizeof(full_json),
             "%s,\"sta_ip\":\"%s\",\"ap_ip\":\"192.168.4.1\"}",
             core_json, g_sta_ip);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, full_json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t http_radar_cfg_handler(httpd_req_t *req) {
    char q[128];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
        char val[16];
        uint8_t cmd[13];
        if (httpd_query_key_value(q, "height", val, sizeof(val)) == ESP_OK) {
            size_t n = mr60_build_cmd_install_height((uint8_t)atoi(val), cmd);
            radar_send_raw(cmd, n);
            vTaskDelay(pdMS_TO_TICKS(40));
        }
        if (httpd_query_key_value(q, "thresh", val, sizeof(val)) == ESP_OK) {
            size_t n = mr60_build_cmd_height_threshold((uint8_t)atoi(val), cmd);
            radar_send_raw(cmd, n);
            vTaskDelay(pdMS_TO_TICKS(40));
        }
        if (httpd_query_key_value(q, "sens", val, sizeof(val)) == ESP_OK) {
            size_t n = mr60_build_cmd_sensitivity((uint8_t)atoi(val), cmd);
            radar_send_raw(cmd, n);
            vTaskDelay(pdMS_TO_TICKS(40));
        }
        if (httpd_query_key_value(q, "reset", val, sizeof(val)) == ESP_OK && atoi(val) == 1) {
            radar_send_raw(cmd, mr60_build_cmd_factory_reset(cmd));
            vTaskDelay(pdMS_TO_TICKS(80));
        }
        if (httpd_query_key_value(q, "led", val, sizeof(val)) == ESP_OK) {
            g_led_enabled = (atoi(val) != 0);
            save_nvs_u8("led_en", g_led_enabled ? 1 : 0);
        }
        if (httpd_query_key_value(q, "ant", val, sizeof(val)) == ESP_OK) {
            g_ext_antenna = (atoi(val) != 0);
            gpio_set_level(XIAO_ANT_SEL_GPIO, g_ext_antenna ? 1 : 0);
            save_nvs_u8("ext_ant", g_ext_antenna ? 1 : 0);
        }
        radar_send_raw(cmd, mr60_build_cmd_get_params(cmd));
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t http_wifi_cfg_handler(httpd_req_t *req) {
    char q[192];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
        char ssid[64] = "";
        char pass[96] = "";
        if (httpd_query_key_value(q, "ssid", ssid, sizeof(ssid)) == ESP_OK) {
            url_decode(ssid);
            if (httpd_query_key_value(q, "pass", pass, sizeof(pass)) == ESP_OK) {
                url_decode(pass);
            }
            save_nvs_wifi(ssid, pass);

            wifi_config_t sta_cfg;
            memset(&sta_cfg, 0, sizeof(sta_cfg));
            memset(g_sta_ssid, 0, sizeof(g_sta_ssid));
            strncpy(g_sta_ssid, ssid, sizeof(g_sta_ssid) - 1);
            strncpy((char *)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid) - 1);
            strncpy((char *)sta_cfg.sta.password, pass, sizeof(sta_cfg.sta.password) - 1);
            esp_wifi_disconnect();
            esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
            esp_wifi_connect();
        }
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true,\"note\":\"Connecting STA\"}");
}

static esp_err_t http_ws_handler(httpd_req_t *req) {
    if (req->method == HTTP_GET) {
        /* Handshake complete: immediate snapshot will arrive on next 200ms tick */
        return ESP_OK;
    }

    httpd_ws_frame_t ws_pkt;
    memset(&ws_pkt, 0, sizeof(ws_pkt));
    ws_pkt.type = HTTPD_WS_TYPE_TEXT;

    esp_err_t ret = httpd_ws_recv_frame(req, &ws_pkt, 0);
    if (ret != ESP_OK || ws_pkt.len == 0 || ws_pkt.len > 128) {
        return ret;
    }

    uint8_t buf[129];
    ws_pkt.payload = buf;
    ret = httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
    if (ret == ESP_OK) {
        buf[ws_pkt.len] = '\0';
        uint8_t cmd[8];
        if (strstr((const char *)buf, "reset")) {
            radar_send_raw(cmd, mr60_build_cmd_factory_reset(cmd));
        } else if (strstr((const char *)buf, "params")) {
            radar_send_raw(cmd, mr60_build_cmd_get_params(cmd));
        }
    }
    return ret;
}

static void start_http_and_ws_server(void) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_open_sockets = MAX_WS_CLIENTS + 3;
    config.lru_purge_enable = true;

    if (httpd_start(&g_httpd, &config) != ESP_OK) {
        return;
    }

    static const httpd_uri_t uri_root = {
        .uri = "/", .method = HTTP_GET, .handler = http_root_handler
    };
    static const httpd_uri_t uri_telemetry = {
        .uri = "/api/telemetry", .method = HTTP_GET, .handler = http_telemetry_handler
    };
    static const httpd_uri_t uri_radar = {
        .uri = "/api/radar", .method = HTTP_GET, .handler = http_radar_cfg_handler
    };
    static const httpd_uri_t uri_wifi = {
        .uri = "/api/wifi", .method = HTTP_GET, .handler = http_wifi_cfg_handler
    };
    static const httpd_uri_t uri_ws = {
        .uri = "/ws",
        .method = HTTP_GET,
        .handler = http_ws_handler,
        .user_ctx = NULL,
        .is_websocket = true,
    };

    httpd_register_uri_handler(g_httpd, &uri_root);
    httpd_register_uri_handler(g_httpd, &uri_telemetry);
    httpd_register_uri_handler(g_httpd, &uri_radar);
    httpd_register_uri_handler(g_httpd, &uri_wifi);
    httpd_register_uri_handler(g_httpd, &uri_ws);
}

void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    g_state_mux = xSemaphoreCreateMutex();
    mr60_state_init(&g_state);

    char saved_ssid[33] = "";
    char saved_pass[65] = "";
    load_nvs_settings(saved_ssid, sizeof(saved_ssid), saved_pass, sizeof(saved_pass));

    init_xiao_c6_gpio_and_led();
    init_usb_otg_serial();
    init_bh1750_i2c();
    init_radar_uart();
    init_wifi_apsta(saved_ssid, saved_pass);
    start_http_and_ws_server();

    xTaskCreate(radar_uart_task, "mr60_uart", 4096, NULL, 8, NULL);

    uint32_t tick = 0;
    while (1) {
        /* Poll USB host commands & urgent radar state-change triggers every 25ms */
        for (int sub = 0; sub < 8; ++sub) {
            poll_usb_host_commands();
            if (g_urgent_push) {
                g_urgent_push = false;
                mr60_hub_state_t urgent_snap;
                xSemaphoreTake(g_state_mux, portMAX_DELAY);
                urgent_snap = g_state;
                xSemaphoreGive(g_state_mux);
                publish_sensor_hub_outputs(&urgent_snap);
            }
            vTaskDelay(pdMS_TO_TICKS(25));
        }

        /* Every 200ms (5 Hz): sample BH1750 lux, refresh LEDs, push USB-OTG + WebSocket */
        poll_bh1750_lux();

        mr60_hub_state_t snap;
        xSemaphoreTake(g_state_mux, portMAX_DELAY);
        snap = g_state;
        xSemaphoreGive(g_state_mux);

        update_status_leds(snap.human_presence, snap.fall_detected, tick++);
        publish_sensor_hub_outputs(&snap);
    }
}
