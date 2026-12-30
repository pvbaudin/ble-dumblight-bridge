#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "lednetwf.h"

void setUp(void) {}
void tearDown(void) {}

static void expect(const lw_packet_t *p, const char *hex)
{
    char got[2 * LW_MAX_PACKET + 1] = "";
    for (int i = 0; i < p->len; i++) snprintf(got + 2 * i, 3, "%02x", p->data[i]);
    TEST_ASSERT_EQUAL_STRING(hex, got);
}

/* Expected frames were produced by the lednetwf_ble Home Assistant driver, which is known to work. */
static void test_builders_match_reference_driver(void)
{
    lw_packet_t p;
    lw_build_power(&p, 0, true, LW_FADE_DEFAULT_POWER);
    expect(&p, "00008000000d0e0b3b230000000000000032000090");
    lw_build_power(&p, 0, false, 300);
    expect(&p, "00008000000d0e0b3b24000000000000012c00008c");
    lw_build_brightness(&p, 0, 30, 100);
    expect(&p, "00008000000d0e0b3b0100001e001e0000640000dc");
    lw_build_rgb(&p, 0, 255, 0, 0, 100, 300);
    expect(&p, "00008000000d0e0b3ba1006464000000012c0000d1");
    lw_build_rgb(&p, 0, 0, 0, 255, 100, 300);
    expect(&p, "00008000000d0e0b3ba1786464000000012c000049");
    lw_build_rgb(&p, 0, 255, 43, 0, 100, 300);
    expect(&p, "00008000000d0e0b3ba1056464000000012c0000d6");
    lw_build_rgb(&p, 0, 255, 255, 255, 100, 300);
    expect(&p, "00008000000d0e0b3ba1000064000000012c00006d");
    lw_build_rgb(&p, 0, 10, 200, 150, 100, 300);
    expect(&p, "00008000000d0e0b3ba1525f64000000012c00001e");
    lw_build_white(&p, 0, 50, 100);
    expect(&p, "00008000000d0e0b3bb10000000032000064000082");
    lw_build_effect(&p, 0, 37, 50, 80);
    expect(&p, "000080000005060b38251050bd");
    lw_build_query(&p, 0);
    expect(&p, "000080000004050a818a8b96");
}

static void test_sequence_and_limits(void)
{
    lw_packet_t p;
    lw_build_query(&p, 0xAB);
    TEST_ASSERT_EQUAL_HEX8(0xAB, p.data[1]);
    lw_build_rgb(&p, 1, 255, 0, 0, 200, 0xFFFFFFFF);
    TEST_ASSERT_EQUAL(100, p.data[8 + 4]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, p.data[8 + 7]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, p.data[8 + 9]);
    TEST_ASSERT_EQUAL_HEX8(0, p.data[8 + 10]);
    lw_build_effect(&p, 1, 40, 100, 0);
    TEST_ASSERT_EQUAL(1, p.data[8 + 2]); /* fastest */
    TEST_ASSERT_EQUAL(1, p.data[8 + 3]);
    lw_build_effect(&p, 1, 40, 0, 50);
    TEST_ASSERT_EQUAL(31, p.data[8 + 2]);
    for (int raw = 1; raw <= 31; raw++) TEST_ASSERT_EQUAL(raw, lw_speed_to_raw(lw_speed_from_raw(raw)));
}

static void test_hue_is_in_range_for_every_colour(void)
{
    for (int r = 0; r < 256; r += 5)
        for (int g = 0; g < 256; g += 5)
            for (int b = 0; b < 256; b += 5) {
                uint16_t h;
                uint8_t s;
                lw_rgb_to_hs(r, g, b, &h, &s);
                TEST_ASSERT_TRUE(h < 360 && s <= 100);
            }
    uint16_t h;
    uint8_t s;
    lw_rgb_to_hs(255, 0, 255, &h, &s);
    TEST_ASSERT_EQUAL(300, h);
    lw_rgb_to_hs(255, 0, 1, &h, &s);
    TEST_ASSERT_EQUAL(0, h); /* 359.8 wraps to 0, not 360 */
    lw_rgb_to_hs(0, 0, 0, &h, &s);
    TEST_ASSERT_EQUAL(0, s);
}

static size_t adv_name(uint8_t *out, const char *name)
{
    size_t n = strlen(name);
    out[0] = n + 1;
    out[1] = 0x09;
    memcpy(out + 2, name, n);
    return n + 2;
}

static size_t adv_mfr(uint8_t *out, uint8_t ble, uint16_t product)
{
    memset(out, 0, 31);
    out[0] = 30;
    out[1] = 0xFF;
    out[2] = 0x02;
    out[3] = 0x5A;
    out[4 + 1] = ble;
    out[4 + 8] = product >> 8;
    out[4 + 9] = product & 0xFF;
    out[4 + 10] = 1;
    out[4 + 11] = 14;
    return 31;
}

static void test_adv_name_and_mfr_in_separate_packets(void)
{
    uint8_t b[64];
    lw_adv_t a;
    lw_adv_init(&a);
    TEST_ASSERT_TRUE(lw_adv_parse(b, adv_mfr(b, 5, 0x27), &a));
    TEST_ASSERT_TRUE(lw_adv_parse(b, adv_name(b, "LEDnetWF02002728ABCD"), &a));
    TEST_ASSERT_EQUAL_STRING("LEDnetWF02002728ABCD", a.name);
    TEST_ASSERT_EQUAL_HEX16(0x27, a.dev.product_id);
    TEST_ASSERT_EQUAL(5, a.dev.ble_version);
    TEST_ASSERT_TRUE(lw_supported(&a.dev));
}

static void test_adv_product_from_name_only(void)
{
    uint8_t b[64];
    lw_adv_t a;
    lw_adv_init(&a);
    TEST_ASSERT_TRUE(lw_adv_parse(b, adv_name(b, "LEDnetWF02001D0CDA81"), &a));
    TEST_ASSERT_EQUAL_HEX16(0x1D, a.dev.product_id);
    TEST_ASSERT_TRUE(lw_supported(&a.dev) && !lw_tested(&a.dev));
    lw_adv_init(&a);
    TEST_ASSERT_TRUE(lw_adv_parse(b, adv_name(b, "LEDnetWF0200ZZ0CDA81"), &a));
    TEST_ASSERT_EQUAL_HEX16(LW_PRODUCT_UNKNOWN, a.dev.product_id);
}

static void test_adv_rejects_others_and_survives_garbage(void)
{
    uint8_t b[64];
    lw_adv_t a;
    lw_adv_init(&a);
    TEST_ASSERT_FALSE(lw_adv_parse(b, adv_name(b, "Someone's TV"), &a));
    lw_adv_init(&a);
    TEST_ASSERT_FALSE(lw_adv_parse(b, 0, &a));
    const uint8_t overrun[] = {0x1E, 0x09, 'L', 'E'};
    TEST_ASSERT_FALSE(lw_adv_parse(overrun, sizeof(overrun), &a));
    const uint8_t shortmfr[] = {0x04, 0xFF, 0x02, 0x5A, 0x00};
    TEST_ASSERT_FALSE(lw_adv_parse(shortmfr, sizeof(shortmfr), &a));
    lw_adv_init(&a);
    TEST_ASSERT_TRUE(lw_adv_parse(b, adv_name(b, "LEDnetWF\x01\xFFxx"), &a));
    TEST_ASSERT_EQUAL_STRING("LEDnetWF??xx", a.name);
    /* deterministic fuzz: must not crash (run under ASan) */
    uint32_t x = 1;
    for (int i = 0; i < 20000; i++) {
        size_t n = i % 32;
        uint8_t f[32];
        for (size_t k = 0; k < n; k++) f[k] = (x = x * 1103515245 + 12345) >> 16;
        lw_adv_init(&a);
        lw_adv_parse(f, n, &a);
        lw_state_t s;
        lw_parse_notification(f, n, &s);
        for (int k = 0; k < 4; k++) lw_read(&(lw_dev_t){.product_id = 170, .flags = k}, f, n, &s);
    }
}

static size_t frame(uint8_t *out, const uint8_t body[13])
{
    memset(out, 0, 8);
    memcpy(out + 8, body, 13);
    out[21] = lw_checksum(body, 13);
    return 22;
}

static void test_state_rgb_white_effect(void)
{
    uint8_t f[32];
    lw_state_t s;
    const uint8_t rgb[13] = {0x81, 0x27, 0x23, 0x61, 0x16, 0x0F, 77, 13, 0, 0, 14, 0, 0xF0};
    TEST_ASSERT_EQUAL(LW_RX_STATE, lw_parse_notification(f, frame(f, rgb), &s));
    TEST_ASSERT_TRUE(s.on);
    TEST_ASSERT_EQUAL(LW_MODE_RGB, s.mode);
    TEST_ASSERT_EQUAL(77, s.r);
    const uint8_t white[13] = {0x81, 0x27, 0x24, 0x61, 0x16, 0x0F, 0, 0, 0, 128, 14, 0, 0x0F};
    TEST_ASSERT_EQUAL(LW_RX_STATE, lw_parse_notification(f, frame(f, white), &s));
    TEST_ASSERT_FALSE(s.on);
    TEST_ASSERT_EQUAL(LW_MODE_WHITE, s.mode);
    TEST_ASSERT_EQUAL(128, s.white);
    const uint8_t eff[13] = {0x81, 0x27, 0x23, 0x25, 0x16, 0x10, 5, 6, 7, 0, 14, 0, 0xF0};
    TEST_ASSERT_EQUAL(LW_RX_STATE, lw_parse_notification(f, frame(f, eff), &s));
    TEST_ASSERT_EQUAL(LW_MODE_EFFECT, s.mode);
    TEST_ASSERT_EQUAL(37, s.effect);
    const uint8_t mixing[13] = {0x81, 0x27, 0x23, 0x61, 0x16, 0x0F, 1, 1, 1, 1, 14, 0, 0x5A};
    TEST_ASSERT_EQUAL(LW_RX_STATE, lw_parse_notification(f, frame(f, mixing), &s));
    TEST_ASSERT_EQUAL(LW_MODE_UNKNOWN, s.mode);
}

static void test_notification_edge_cases(void)
{
    uint8_t f[96] = {0};
    lw_state_t s;
    TEST_ASSERT_EQUAL(LW_RX_BAD, lw_parse_notification(f, 8, &s));
    const uint8_t rgb[13] = {0x81, 0x27, 0x23, 0x61, 0x16, 0x0F, 255, 0, 0, 0, 14, 0, 0xF0};
    size_t n = frame(f, rgb);
    f[21] ^= 1;
    TEST_ASSERT_EQUAL(LW_RX_BAD, lw_parse_notification(f, n, &s));
    TEST_ASSERT_EQUAL(LW_RX_BAD, lw_parse_notification(f, n - 1, &s));
    uint8_t ack[] = {0, 0, 0, 0, 0, 0, 0, 0, 0xF0, 0x3B, 0x00, 0x2B};
    TEST_ASSERT_EQUAL(LW_RX_ACK, lw_parse_notification(ack, sizeof(ack), &s));

    uint8_t raw[32];
    frame(raw, rgb);
    char json[80] = "{\"code\": 0, \"payload\": \"";
    size_t j = strlen(json);
    for (int i = 0; i < 14; i++) j += snprintf(json + j, 3, "%02X", raw[8 + i]);
    strcpy(json + j, "\"}");
    memcpy(f + 8, json, strlen(json));
    TEST_ASSERT_EQUAL(LW_RX_STATE, lw_parse_notification(f, 8 + strlen(json), &s));
    TEST_ASSERT_EQUAL(255, s.r);
    memcpy(f + 8, "{\"code\":0}", 10);
    TEST_ASSERT_EQUAL(LW_RX_IGNORED, lw_parse_notification(f, 18, &s));
}

/* Verbatim notifications from a product 0x27 lamp, firmware 14.01 (JSON-wrapped on this model). */
static lw_state_t captured(const char *hex)
{
    uint8_t f[96] = {0};
    int n = snprintf((char *)f + 8, sizeof(f) - 8, "{\"code\":0,\"payload\":\"%s\"}", hex);
    lw_state_t s = {0};
    TEST_ASSERT_EQUAL(LW_RX_STATE, lw_parse_notification(f, 8 + n, &s));
    return s;
}

static void test_captured_reports(void)
{
    lw_state_t s = captured("81272361160F0000004C01000FAD");
    TEST_ASSERT_TRUE(s.on && s.mode == LW_MODE_WHITE && s.white == 76);
    s = captured("81272461160F0000004C01000FAE");
    TEST_ASSERT_TRUE(!s.on && s.mode == LW_MODE_WHITE);
    s = captured("81272361160FFF0000000100F041");
    TEST_ASSERT_TRUE(s.on && s.mode == LW_MODE_RGB && s.r == 255 && s.g == 0 && s.b == 0);
    s = captured("812723281601000033000100F02E");
    TEST_ASSERT_TRUE(s.mode == LW_MODE_EFFECT && s.effect == 40 && s.speed_pct == 100);
}

static void test_effect_names(void)
{
    TEST_ASSERT_NULL(lw_effect_name(36));
    TEST_ASSERT_NULL(lw_effect_name(57));
    TEST_ASSERT_EQUAL_STRING("Seven color cross fade", lw_effect_name(37));
    TEST_ASSERT_EQUAL_STRING("Seven color jumping change", lw_effect_name(56));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_builders_match_reference_driver);
    RUN_TEST(test_sequence_and_limits);
    RUN_TEST(test_hue_is_in_range_for_every_colour);
    RUN_TEST(test_adv_name_and_mfr_in_separate_packets);
    RUN_TEST(test_adv_product_from_name_only);
    RUN_TEST(test_adv_rejects_others_and_survives_garbage);
    RUN_TEST(test_state_rgb_white_effect);
    RUN_TEST(test_notification_edge_cases);
    RUN_TEST(test_captured_reports);
    RUN_TEST(test_effect_names);
    return UNITY_END();
}
