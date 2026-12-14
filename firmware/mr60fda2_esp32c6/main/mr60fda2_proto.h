#ifndef MR60FDA2_PROTO_H
#define MR60FDA2_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Seeed Studio MR60FDA2 60GHz Fall Detection Sensor Kit (XIAO ESP32-C6) Pinout
 */
#define MR60_UART_TX_GPIO           16  /* XIAO D6 -> MR60FDA2 Radar RX */
#define MR60_UART_RX_GPIO           17  /* XIAO D7 <- MR60FDA2 Radar TX */
#define MR60_UART_BAUD              115200

#define MR60_I2C_SDA_GPIO           22  /* XIAO D4 -> Onboard BH1750 SDA */
#define MR60_I2C_SCL_GPIO           23  /* XIAO D5 -> Onboard BH1750 SCL */
#define BH1750_I2C_ADDR_PRIMARY     0x23
#define BH1750_I2C_ADDR_ALT         0x5C

#define MR60_WS2812_GPIO            1   /* Onboard RGB status LED (WS2812 GRB) */
#define XIAO_USER_LED_GPIO          15  /* XIAO ESP32-C6 yellow LED (active-LOW) */
#define XIAO_RF_SW_EN_GPIO          3   /* FM8625H RF switch power enable (LOW=ON) */
#define XIAO_ANT_SEL_GPIO           14  /* Antenna select (LOW=ceramic, HIGH=ext U.FL) */

/*
 * Official Seeed MR60FDA2 UART TinyFrame Protocol Constants (SOF = 0x01)
 * Frame layout:
 *   [0]      0x01 (SOF)
 *   [1..2]   Frame ID (BE16)
 *   [3..4]   Data Length N (BE16)
 *   [5..6]   Frame Type (BE16)
 *   [7]      Header Checksum = ~XOR(bytes[0..6])
 *   [8..7+N] Data Payload (N bytes)
 *   [8+N]    Data Checksum = ~XOR(bytes[8..7+N]) (present when N > 0)
 */
#define MR60_TF_SOF                 0x01
#define MR60_TF_HDR_LEN             8
#define MR60_TF_MAX_DATA            32
#define MR60_TF_MAX_FRAME           (MR60_TF_HDR_LEN + MR60_TF_MAX_DATA + 1)

#define MR60_TYPE_FALL_DETECT       0x0E02
#define MR60_TYPE_INSTALL_HEIGHT    0x0E04
#define MR60_TYPE_GET_PARAMS        0x0E06
#define MR60_TYPE_HEIGHT_THRESHOLD  0x0E08
#define MR60_TYPE_SENSITIVITY       0x0E0A
#define MR60_TYPE_HUMAN_PRESENCE    0x0F09
#define MR60_TYPE_FACTORY_RESET     0x2110

/*
 * AIrekaEdgeSensorHub Fda2UsbSerialReader.kt Binary Frame Constants (0x53 0x59)
 * Frame layout expected by Android USB-OTG reader (6 + dataLen + 3 bytes):
 *   [0..1]       0x53, 0x59 ('S', 'Y')
 *   [2]          ctrl (0x80=presence, 0x83=fall, 0x84=BH1750 lux)
 *   [3]          cmd  (0x01)
 *   [4..5]       dataLen (BE16)
 *   [6..6+len-1] payload
 *   [6+len]      sum checksum (sum of bytes[0..6+len-1] & 0xFF)
 *   [7+len..8+len] 0x54, 0x43 ('T', 'C')
 */
#define HUB_CTRL_PRESENCE           0x80
#define HUB_CTRL_FALL               0x83
#define HUB_CTRL_LUX                0x84
#define HUB_CMD_REPORT              0x01

typedef struct {
    bool human_presence;
    bool fall_detected;
    float ambient_lux;
    bool bh1750_online;
    float install_height_m;
    float height_threshold_m;
    uint32_t sensitivity;
    uint32_t radar_rx_frames;
    uint32_t radar_crc_errors;
} mr60_hub_state_t;

typedef struct {
    uint8_t buf[128];
    size_t len;
} mr60_uart_parser_t;

void mr60_state_init(mr60_hub_state_t *st);
void mr60_parser_init(mr60_uart_parser_t *p);

/* Checksum helper for Seeed MR60FDA2 TinyFrame (~XOR) */
uint8_t mr60_tf_checksum(const uint8_t *data, size_t len);

/*
 * Feed raw UART bytes from the MR60FDA2 radar module into the parser.
 * Supports both Seeed MR60FDA2 TinyFrame (0x01) and legacy 0x53 0x59 frames.
 * Returns the number of state-updating frames decoded in this chunk.
 */
int mr60_parser_feed(mr60_uart_parser_t *p,
                     const uint8_t *chunk,
                     size_t chunk_len,
                     mr60_hub_state_t *state);

/*
 * Build outbound radar configuration frames to send over UART1 to MR60FDA2.
 * Returns frame length in bytes (8 or 13), or 0 if index out of range.
 */
size_t mr60_build_cmd_get_params(uint8_t out_buf[8]);
size_t mr60_build_cmd_factory_reset(uint8_t out_buf[8]);
size_t mr60_build_cmd_install_height(uint8_t index_0_to_6, uint8_t out_buf[13]);
size_t mr60_build_cmd_height_threshold(uint8_t index_0_to_6, uint8_t out_buf[13]);
size_t mr60_build_cmd_sensitivity(uint8_t index_0_to_2, uint8_t out_buf[13]);

/*
 * Encode AIrekaEdgeSensorHub USB-OTG CDC-ACM binary frames (0x53 0x59 ... 0x54 0x43)
 * matching Fda2UsbSerialReader.kt byte-for-byte.
 */
size_t mr60_encode_hub_presence(bool present, uint8_t out_buf[10]);
size_t mr60_encode_hub_fall(bool fall, uint8_t out_buf[10]);
size_t mr60_encode_hub_lux(float lux, uint8_t out_buf[11]);

/* Encode all 3 telemetry frames back-to-back (31 bytes total) for atomic USB write */
size_t mr60_encode_hub_usb_bundle(const mr60_hub_state_t *state, uint8_t out_buf[31]);

/*
 * Format JSON telemetry message matching Fda2UsbSerialReader.kt WebSocket client:
 *   {"human_presence":bool,"fall_detected":bool,"ambient_lux":float,...}
 */
int mr60_format_hub_json(const mr60_hub_state_t *state, char *out_json, size_t max_len);

#ifdef __cplusplus
}
#endif

#endif /* MR60FDA2_PROTO_H */
