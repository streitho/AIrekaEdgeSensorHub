#include "mr60fda2_proto.h"

#include <stdio.h>
#include <string.h>

static const float k_install_heights[7]   = { 2.4f, 2.5f, 2.6f, 2.7f, 2.8f, 2.9f, 3.0f };
static const float k_height_thresholds[7] = { 0.0f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f };
static const uint32_t k_sensitivities[3]  = { 3U, 15U, 30U };

void mr60_state_init(mr60_hub_state_t *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->install_height_m = 2.7f;
    st->height_threshold_m = 0.2f;
    st->sensitivity = 15U;
}

void mr60_parser_init(mr60_uart_parser_t *p) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
}

uint8_t mr60_tf_checksum(const uint8_t *data, size_t len) {
    uint8_t x = 0;
    for (size_t i = 0; i < len; ++i) {
        x ^= data[i];
    }
    return (uint8_t)(~x);
}

static bool is_known_mr60_type(uint16_t t) {
    return t == MR60_TYPE_FALL_DETECT ||
           t == MR60_TYPE_HUMAN_PRESENCE ||
           t == MR60_TYPE_GET_PARAMS ||
           t == MR60_TYPE_INSTALL_HEIGHT ||
           t == MR60_TYPE_HEIGHT_THRESHOLD ||
           t == MR60_TYPE_SENSITIVITY;
}

static float read_le_float(const uint8_t b[4]) {
    uint32_t u = ((uint32_t)b[0]) |
                 ((uint32_t)b[1] << 8) |
                 ((uint32_t)b[2] << 16) |
                 ((uint32_t)b[3] << 24);
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static uint32_t read_le_u32(const uint8_t b[4]) {
    return ((uint32_t)b[0]) |
           ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) |
           ((uint32_t)b[3] << 24);
}

static void write_le_u32(uint8_t out[4], uint32_t v) {
    out[0] = (uint8_t)(v & 0xFFU);
    out[1] = (uint8_t)((v >> 8) & 0xFFU);
    out[2] = (uint8_t)((v >> 16) & 0xFFU);
    out[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void write_le_float(uint8_t out[4], float f) {
    uint32_t u = 0;
    memcpy(&u, &f, sizeof(u));
    write_le_u32(out, u);
}

static void apply_mr60_tf_frame(uint16_t type,
                                const uint8_t *data,
                                uint16_t data_len,
                                mr60_hub_state_t *st) {
    switch (type) {
        case MR60_TYPE_HUMAN_PRESENCE:
            if (data_len >= 1) {
                st->human_presence = (data[0] != 0);
                if (!st->human_presence) {
                    /* Clear stale fall latch if room becomes completely vacant */
                    st->fall_detected = false;
                }
            }
            break;
        case MR60_TYPE_FALL_DETECT:
            if (data_len >= 1) {
                st->fall_detected = (data[0] != 0);
                if (st->fall_detected) {
                    st->human_presence = true;
                }
            }
            break;
        case MR60_TYPE_GET_PARAMS:
            if (data_len >= 12) {
                st->install_height_m = read_le_float(data);
                st->height_threshold_m = read_le_float(data + 4);
                st->sensitivity = read_le_u32(data + 8);
            }
            break;
        default:
            break;
    }
    st->radar_rx_frames++;
}

int mr60_parser_feed(mr60_uart_parser_t *p,
                     const uint8_t *chunk,
                     size_t chunk_len,
                     mr60_hub_state_t *state) {
    if (!p || !state || (!chunk && chunk_len > 0)) return 0;

    int decoded = 0;
    size_t pos = 0;

    while (pos < chunk_len) {
        size_t space = sizeof(p->buf) - p->len;
        if (space == 0) {
            /* Drop oldest byte on overflow and resync */
            memmove(p->buf, p->buf + 1, sizeof(p->buf) - 1);
            p->len = sizeof(p->buf) - 1;
            space = 1;
        }
        size_t take = (chunk_len - pos) < space ? (chunk_len - pos) : space;
        memcpy(p->buf + p->len, chunk + pos, take);
        p->len += take;
        pos += take;

        size_t idx = 0;
        while (idx < p->len) {
            uint8_t b0 = p->buf[idx];

            /* Protocol 1: Native Seeed MR60FDA2 TinyFrame (SOF = 0x01) */
            if (b0 == MR60_TF_SOF) {
                if (p->len - idx < MR60_TF_HDR_LEN) {
                    break; /* Wait for 8-byte header */
                }
                const uint8_t *hdr = p->buf + idx;
                uint16_t data_len = ((uint16_t)hdr[3] << 8) | (uint16_t)hdr[4];
                uint16_t type = ((uint16_t)hdr[5] << 8) | (uint16_t)hdr[6];
                uint8_t expected_hck = mr60_tf_checksum(hdr, 7);

                if (data_len > MR60_TF_MAX_DATA ||
                    !is_known_mr60_type(type) ||
                    hdr[7] != expected_hck) {
                    idx++;
                    continue;
                }

                size_t total_len = MR60_TF_HDR_LEN + (size_t)data_len + (data_len > 0 ? 1U : 0U);
                if (p->len - idx < total_len) {
                    break; /* Wait for payload + data checksum */
                }

                const uint8_t *payload = hdr + MR60_TF_HDR_LEN;
                if (data_len > 0) {
                    uint8_t expected_dck = mr60_tf_checksum(payload, data_len);
                    if (hdr[total_len - 1] != expected_dck) {
                        state->radar_crc_errors++;
                        idx++;
                        continue;
                    }
                }

                apply_mr60_tf_frame(type, payload, data_len, state);
                decoded++;
                idx += total_len;
                continue;
            }

            /* Protocol 2: Legacy 0x53 0x59 ('S' 'Y') mmWave frames */
            if (b0 == 0x53) {
                if (p->len - idx < 2) break;
                if (p->buf[idx + 1] != 0x59) {
                    idx++;
                    continue;
                }
                if (p->len - idx < 9) break;
                const uint8_t *f = p->buf + idx;
                uint8_t ctrl = f[2];
                uint8_t cmd = f[3];
                uint16_t data_len = ((uint16_t)f[4] << 8) | (uint16_t)f[5];
                if (data_len > 32) {
                    idx++;
                    continue;
                }
                size_t total_len = 6U + (size_t)data_len + 3U;
                if (p->len - idx < total_len) break;

                if (f[total_len - 2] == 0x54 && f[total_len - 1] == 0x43) {
                    if (ctrl == HUB_CTRL_PRESENCE && cmd == HUB_CMD_REPORT && data_len >= 1) {
                        state->human_presence = (f[6] != 0);
                        state->radar_rx_frames++;
                        decoded++;
                    } else if (ctrl == HUB_CTRL_FALL && cmd == HUB_CMD_REPORT && data_len >= 1) {
                        state->fall_detected = (f[6] != 0);
                        state->radar_rx_frames++;
                        decoded++;
                    }
                    idx += total_len;
                    continue;
                }
            }

            idx++;
        }

        if (idx > 0) {
            if (idx < p->len) {
                memmove(p->buf, p->buf + idx, p->len - idx);
            }
            p->len -= idx;
        }
    }

    return decoded;
}

/* ---------------- Outbound MR60FDA2 Radar UART Commands ---------------- */

size_t mr60_build_cmd_get_params(uint8_t out_buf[8]) {
    static const uint8_t cmd[8] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x0E, 0x06, 0xF6 };
    memcpy(out_buf, cmd, 8);
    return 8;
}

size_t mr60_build_cmd_factory_reset(uint8_t out_buf[8]) {
    static const uint8_t cmd[8] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x21, 0x10, 0xCF };
    memcpy(out_buf, cmd, 8);
    return 8;
}

static size_t build_u32_param_cmd(uint16_t type, const uint8_t payload4[4], uint8_t out_buf[13]) {
    out_buf[0] = MR60_TF_SOF;
    out_buf[1] = 0x00;
    out_buf[2] = 0x00;
    out_buf[3] = 0x00;
    out_buf[4] = 0x04;
    out_buf[5] = (uint8_t)((type >> 8) & 0xFFU);
    out_buf[6] = (uint8_t)(type & 0xFFU);
    out_buf[7] = mr60_tf_checksum(out_buf, 7);
    memcpy(out_buf + 8, payload4, 4);
    out_buf[12] = mr60_tf_checksum(out_buf + 8, 4);
    return 13;
}

size_t mr60_build_cmd_install_height(uint8_t index_0_to_6, uint8_t out_buf[13]) {
    if (index_0_to_6 >= 7 || !out_buf) return 0;
    uint8_t p[4];
    write_le_float(p, k_install_heights[index_0_to_6]);
    return build_u32_param_cmd(MR60_TYPE_INSTALL_HEIGHT, p, out_buf);
}

size_t mr60_build_cmd_height_threshold(uint8_t index_0_to_6, uint8_t out_buf[13]) {
    if (index_0_to_6 >= 7 || !out_buf) return 0;
    uint8_t p[4];
    write_le_float(p, k_height_thresholds[index_0_to_6]);
    return build_u32_param_cmd(MR60_TYPE_HEIGHT_THRESHOLD, p, out_buf);
}

size_t mr60_build_cmd_sensitivity(uint8_t index_0_to_2, uint8_t out_buf[13]) {
    if (index_0_to_2 >= 3 || !out_buf) return 0;
    uint8_t p[4];
    write_le_u32(p, k_sensitivities[index_0_to_2]);
    return build_u32_param_cmd(MR60_TYPE_SENSITIVITY, p, out_buf);
}

/* ---------------- AIrekaEdgeSensorHub USB-OTG & WS Encoders ---------------- */

static uint8_t sum_bytes(const uint8_t *b, size_t n) {
    uint32_t s = 0;
    for (size_t i = 0; i < n; ++i) s += b[i];
    return (uint8_t)(s & 0xFFU);
}

static size_t encode_sy_frame(uint8_t ctrl,
                              uint8_t cmd,
                              const uint8_t *payload,
                              uint16_t data_len,
                              uint8_t *out) {
    out[0] = 0x53; /* 'S' */
    out[1] = 0x59; /* 'Y' */
    out[2] = ctrl;
    out[3] = cmd;
    out[4] = (uint8_t)((data_len >> 8) & 0xFFU);
    out[5] = (uint8_t)(data_len & 0xFFU);
    for (uint16_t i = 0; i < data_len; ++i) {
        out[6 + i] = payload[i];
    }
    out[6 + data_len] = sum_bytes(out, 6U + data_len);
    out[7 + data_len] = 0x54; /* 'T' */
    out[8 + data_len] = 0x43; /* 'C' */
    return 6U + (size_t)data_len + 3U;
}

size_t mr60_encode_hub_presence(bool present, uint8_t out_buf[10]) {
    uint8_t v = present ? 0x01 : 0x00;
    return encode_sy_frame(HUB_CTRL_PRESENCE, HUB_CMD_REPORT, &v, 1, out_buf);
}

size_t mr60_encode_hub_fall(bool fall, uint8_t out_buf[10]) {
    uint8_t v = fall ? 0x01 : 0x00;
    return encode_sy_frame(HUB_CTRL_FALL, HUB_CMD_REPORT, &v, 1, out_buf);
}

size_t mr60_encode_hub_lux(float lux, uint8_t out_buf[11]) {
    if (lux < 0.0f) lux = 0.0f;
    if (lux > 65535.0f) lux = 65535.0f;
    uint16_t u = (uint16_t)(lux + 0.5f);
    uint8_t p[2] = { (uint8_t)((u >> 8) & 0xFFU), (uint8_t)(u & 0xFFU) };
    return encode_sy_frame(HUB_CTRL_LUX, HUB_CMD_REPORT, p, 2, out_buf);
}

size_t mr60_encode_hub_usb_bundle(const mr60_hub_state_t *state, uint8_t out_buf[31]) {
    size_t n = 0;
    n += mr60_encode_hub_presence(state->human_presence, out_buf + n);
    n += mr60_encode_hub_fall(state->fall_detected, out_buf + n);
    n += mr60_encode_hub_lux(state->ambient_lux, out_buf + n);
    return n;
}

int mr60_format_hub_json(const mr60_hub_state_t *state, char *out_json, size_t max_len) {
    if (!state || !out_json || max_len == 0) return -1;
    int written = snprintf(
        out_json,
        max_len,
        "{\"human_presence\":%s,\"fall_detected\":%s,\"ambient_lux\":%.1f,"
        "\"bh1750_online\":%s,\"install_height_m\":%.2f,"
        "\"height_threshold_m\":%.2f,\"sensitivity\":%lu,"
        "\"radar_rx_frames\":%lu,\"radar_crc_errors\":%lu}",
        state->human_presence ? "true" : "false",
        state->fall_detected ? "true" : "false",
        (double)state->ambient_lux,
        state->bh1750_online ? "true" : "false",
        (double)state->install_height_m,
        (double)state->height_threshold_m,
        (unsigned long)state->sensitivity,
        (unsigned long)state->radar_rx_frames,
        (unsigned long)state->radar_crc_errors
    );
    return (written > 0 && (size_t)written < max_len) ? written : -1;
}
