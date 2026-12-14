#include "../main/mr60fda2_proto.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/*
 * Exact port of AIrekaEdgeSensorHub's Fda2UsbSerialReader.kt parseFda2Frames()
 * to guarantee 100% byte-for-byte wire compatibility on Android USB-OTG.
 */
static void simulate_kotlin_usb_reader(const uint8_t *bytes,
                                       size_t size,
                                       bool *out_presence,
                                       bool *out_fall,
                                       float *out_lux) {
    size_t idx = 0;
    while (idx + 9 <= size) {
        if (bytes[idx] == 0x53 && bytes[idx + 1] == 0x59) {
            int ctrl = bytes[idx + 2];
            int cmd = bytes[idx + 3];
            int dataLen = ((int)bytes[idx + 4] << 8) | (int)bytes[idx + 5];
            size_t frameLen = 6U + (size_t)dataLen + 3U;
            if (idx + frameLen > size) break;

            if (ctrl == 0x80 && cmd == 0x01 && dataLen >= 1) {
                *out_presence = (bytes[idx + 6] != 0);
            } else if (ctrl == 0x83 && cmd == 0x01 && dataLen >= 1) {
                *out_fall = (bytes[idx + 6] != 0);
            } else if (ctrl == 0x84 && cmd == 0x01 && dataLen >= 2) {
                *out_lux = (float)(((int)bytes[idx + 6] << 8) | (int)bytes[idx + 7]);
            }
            idx += frameLen;
        } else {
            idx++;
        }
    }
}

int main(void) {
    printf("Testing MR60FDA2 <-> AIrekaEdgeSensorHub protocol firmware...\n");

    mr60_hub_state_t st;
    mr60_uart_parser_t parser;
    mr60_state_init(&st);
    mr60_parser_init(&parser);

    /* 1. Verify outbound Seeed MR60FDA2 command checksums match ESPHome reference */
    uint8_t get_params[8];
    assert(mr60_build_cmd_get_params(get_params) == 8);
    assert(get_params[0] == 0x01 && get_params[5] == 0x0E && get_params[6] == 0x06 && get_params[7] == 0xF6);

    uint8_t reset_cmd[8];
    assert(mr60_build_cmd_factory_reset(reset_cmd) == 8);
    assert(reset_cmd[5] == 0x21 && reset_cmd[6] == 0x10 && reset_cmd[7] == 0xCF);

    uint8_t sens_cmd[13];
    assert(mr60_build_cmd_sensitivity(1, sens_cmd) == 13);
    assert(sens_cmd[7] == 0xFE); /* Header checksum from seeed_mr60fda2.cpp */

    /* 2. Feed real Seeed MR60FDA2 TinyFrame (0x01) presence=1 and fall=1 frames */
    uint8_t presence_tf[9] = { 0x01, 0x00, 0x01, 0x00, 0x01, 0x0F, 0x09, 0x00, 0x01 };
    uint8_t presence_dck = mr60_tf_checksum(&presence_tf[8], 1);
    presence_tf[7] = mr60_tf_checksum(presence_tf, 7);
    uint8_t stream_in[20];
    memcpy(stream_in, presence_tf, 9);
    stream_in[9] = presence_dck;

    uint8_t fall_tf[9] = { 0x01, 0x00, 0x02, 0x00, 0x01, 0x0E, 0x02, 0x00, 0x01 };
    fall_tf[7] = mr60_tf_checksum(fall_tf, 7);
    memcpy(stream_in + 10, fall_tf, 9);
    stream_in[19] = mr60_tf_checksum(&fall_tf[8], 1);

    /* Feed byte-by-byte to stress streaming UART alignment */
    int total_decoded = 0;
    for (size_t i = 0; i < sizeof(stream_in); ++i) {
        total_decoded += mr60_parser_feed(&parser, &stream_in[i], 1, &st);
    }
    assert(total_decoded == 2);
    assert(st.human_presence == true);
    assert(st.fall_detected == true);

    /* 3. Verify USB-OTG 0x53 0x59 output decodes identically in Fda2UsbSerialReader.kt */
    st.ambient_lux = 347.8f;
    uint8_t usb_bundle[31];
    size_t blen = mr60_encode_hub_usb_bundle(&st, usb_bundle);
    assert(blen == 31);

    bool kt_pres = false, kt_fall = false;
    float kt_lux = 0.0f;
    simulate_kotlin_usb_reader(usb_bundle, blen, &kt_pres, &kt_fall, &kt_lux);
    assert(kt_pres == true);
    assert(kt_fall == true);
    assert(fabsf(kt_lux - 348.0f) < 0.01f);

    /* 4. Verify WebSocket JSON matches Fda2UsbSerialReader.kt JSON keys */
    char json[320];
    assert(mr60_format_hub_json(&st, json, sizeof(json)) > 0);
    assert(strstr(json, "\"human_presence\":true") != NULL);
    assert(strstr(json, "\"fall_detected\":true") != NULL);
    assert(strstr(json, "\"ambient_lux\":347.8") != NULL);

    printf("  [PASS] MR60FDA2 TinyFrame (0x01) + Fda2UsbSerialReader (0x53 0x59 & WS JSON) verified!\n");
    return 0;
}
