#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "lednetwf.h"

typedef enum { OP_POWER, OP_RGB, OP_WHITE, OP_CCT, OP_DIM, OP_EFFECT, OP_COUNT } op_t;
typedef struct {
    uint16_t product;
    uint8_t iotbt, ble, led, flags2, op;
    uint16_t a[4];
    const char *hex;
} vector_t;
#include "vectors.h"

void setUp(void) {}
void tearDown(void) {}

static lw_dev_t dev_of(const vector_t *v)
{
    return (lw_dev_t){.product_id = v->product, .ble_version = v->ble, .led_version = v->led,
                      .flags = LW_DEV_VERSION_KNOWN | (v->iotbt ? LW_DEV_IOTBT : 0) |
                               (v->flags2 & 8 ? LW_DEV_SEGMENT_BIT : 0)};
}

static void test_every_packet_matches_the_original(void)
{
    int bad = 0;
    const int n = sizeof(VECTORS) / sizeof(*VECTORS);
    for (int i = 0; i < n; i++) {
        const vector_t *v = &VECTORS[i];
        const lw_dev_t d = dev_of(v);
        const uint16_t *a = v->a;
        lw_packet_t p = {0};
        lw_effect_t e;
        TEST_ASSERT_TRUE(lw_supported(&d));
        switch (v->op) {
        case OP_POWER: lw_power(&p, &d, 0, a[0], LW_FADE_DEFAULT_POWER); break;
        case OP_RGB: lw_rgb(&p, &d, 0, a[0], a[1], a[2], a[3], 0); break;
        case OP_WHITE: lw_white(&p, &d, 0, a[0], 0); break;
        case OP_CCT: lw_color_temp(&p, &d, 0, a[0], a[1]); break;
        case OP_DIM: lw_brightness(&p, &d, 0, a[0]); break;
        case OP_EFFECT:
            TEST_ASSERT_TRUE(lw_effect_exists(&d, a[0]));
            lw_effect(&p, &d, 0, a[0], a[1], a[2]);
            break;
        case OP_COUNT: {
            int pos = 0, count = 0;
            while (lw_effect_next(&d, &pos, &e)) count++;
            if (count != a[0] && ++bad < 20)
                printf("product %d iotbt %d led %d: %d effects, want %d\n", v->product, v->iotbt, v->led, count, a[0]);
            continue;
        }
        }
        char got[2 * LW_MAX_PACKET + 1] = "";
        for (int k = 0; k < p.len; k++) snprintf(got + 2 * k, 3, "%02x", p.data[k]);
        if (strcmp(got, v->hex) != 0 && ++bad < 20)
            printf("product %d iotbt %d ble %d led %d op %d (%d %d %d %d)\n  got  %s\n  want %s\n", v->product, v->iotbt,
                   v->ble, v->led, v->op, a[0], a[1], a[2], a[3], got, v->hex);
    }
    printf("%d of %d differ\n", bad, n);
    TEST_ASSERT_EQUAL(0, bad);
}

static void test_split_writes(void)
{
    const lw_dev_t seg = {.product_id = 170, .flags = LW_DEV_IOTBT};
    lw_packet_t p;
    uint8_t out[LW_MAX_PACKET], joined[LW_MAX_PACKET];
    lw_rgb(&p, &seg, 7, 255, 0, 0, 100, 0);
    TEST_ASSERT_EQUAL(95, p.len);
    size_t pos = 0, n = lw_write_part(&p, &pos, 128, out);
    TEST_ASSERT_EQUAL(95, n);
    TEST_ASSERT_EQUAL_MEMORY(p.data, out, 95);
    TEST_ASSERT_EQUAL(0, lw_write_part(&p, &pos, 128, out));

    /* as segment_command(payload, 0x0B, 7, 40) of the original: 40 + 40 + 25 bytes */
    pos = 0;
    TEST_ASSERT_EQUAL(40, lw_write_part(&p, &pos, 40, out));
    const uint8_t head[8] = {0x40, 7, 0, 0, 0, 87, 33, 0x0B};
    TEST_ASSERT_EQUAL_MEMORY(head, out, 8);
    size_t total = 32;
    memcpy(joined, out + 8, 32);
    n = lw_write_part(&p, &pos, 40, out);
    TEST_ASSERT_EQUAL(40, n);
    TEST_ASSERT_EQUAL_MEMORY(((const uint8_t[]){0x40, 7, 0, 1, 35}), out, 5);
    memcpy(joined + total, out + 5, 35);
    total += 35;
    n = lw_write_part(&p, &pos, 40, out);
    TEST_ASSERT_EQUAL(25, n);
    TEST_ASSERT_EQUAL_MEMORY(((const uint8_t[]){0x40, 7, 0x80, 2, 20}), out, 5);
    memcpy(joined + total, out + 5, 20);
    TEST_ASSERT_EQUAL_MEMORY(p.data + 8, joined, 87);
    TEST_ASSERT_EQUAL(0, lw_write_part(&p, &pos, 40, out));
}

/* Home Assistant picks effects by name. */
static void test_effect_names_are_unique_and_whole(void)
{
    static lw_effect_t e[400];
    for (int i = 0; i < (int)(sizeof(VECTORS) / sizeof(*VECTORS)); i++) {
        if (VECTORS[i].op != OP_COUNT) continue;
        const lw_dev_t d = dev_of(&VECTORS[i]);
        int n = 0;
        for (int pos = 0; lw_effect_next(&d, &pos, &e[n]); n++) {
            TEST_ASSERT_LESS_THAN(sizeof(e[n].name) - 1, strlen(e[n].name));
            for (int k = 0; k < n; k++) TEST_ASSERT_TRUE_MESSAGE(strcmp(e[k].name, e[n].name) != 0, e[n].name);
        }
        TEST_ASSERT_EQUAL(n > 0, lw_caps(&d).effects);
    }
}

static lw_state_t report(const lw_dev_t *d, const char *hex)
{
    uint8_t f[64] = {0};
    size_t n = 8;
    for (; *hex; hex += 2, n++) {
        unsigned x;
        sscanf(hex, "%2x", &x);
        f[n] = x;
    }
    lw_state_t s = {0};
    TEST_ASSERT_EQUAL(LW_RX_STATE, lw_read(d, f, n, &s));
    return s;
}

/* Reports captured from real lights by users of the original. */
static void test_captured_reports(void)
{
    const lw_dev_t p08 = {.product_id = 8, .led_version = 3, .flags = LW_DEV_VERSION_KNOWN};
    lw_state_t s = report(&p08, "81082361231" "06BFD02000300F09D");
    TEST_ASSERT_TRUE(s.on && s.mode == LW_MODE_RGB && s.r == 0x6B && s.g == 0xFD && s.b == 2);
    s = report(&p08, "810823252310" "57FF03000300F050");
    TEST_ASSERT_TRUE(s.mode == LW_MODE_EFFECT && s.effect == 37 && s.speed_pct == 50);

    const lw_dev_t bulb = {.product_id = 0x35, .led_version = 9, .flags = LW_DEV_VERSION_KNOWN};
    s = report(&bulb, "81352361170100000" "0FF09000F69");
    TEST_ASSERT_TRUE(s.mode == LW_MODE_WHITE && s.white == 255 && s.kelvin == 2700);

    const lw_dev_t dim = {.product_id = 0x41, .led_version = 3, .flags = LW_DEV_VERSION_KNOWN};
    s = report(&dim, "8141236100012600000003000F7F");
    TEST_ASSERT_TRUE(s.mode == LW_MODE_DIM);
    TEST_ASSERT_INT_WITHIN(1, 76, s.white); /* 30 % */

    const lw_dev_t seg = {.product_id = 170, .led_version = 10, .flags = LW_DEV_IOTBT | LW_DEV_VERSION_KNOWN};
    s = report(&seg, "ea810100aa0a23256f32f070e464006405003cffffffff01000000");
    TEST_ASSERT_TRUE(s.on && s.mode == LW_MODE_WHITE && s.white == 255);

    const lw_dev_t dual = {.product_id = 73, .flags = LW_DEV_IOTBT};
    s = report(&dual, "ea81010049092370013264640000000000");
    TEST_ASSERT_TRUE(s.on && s.mode == LW_MODE_EFFECT && s.effect == 1 && s.speed_pct == 50);
    s = report(&dual, "ea810100490924"); /* short: power only */
    TEST_ASSERT_TRUE(!s.on && s.mode == LW_MODE_UNKNOWN);
}

static void test_static_colour_report_of_a_string(void)
{
    const lw_dev_t star = {.product_id = 253, .flags = LW_DEV_IOTBT};
    lw_state_t s = report(&star, "ea810000fd072324143200" "3ce4320000"); /* hue 121, 50 % */
    TEST_ASSERT_TRUE(s.mode == LW_MODE_RGB && s.r == 0 && s.g == 127 && s.b <= 3);
}

static void test_unknown_and_switches_are_not_supported(void)
{
    TEST_ASSERT_FALSE(lw_supported(&(lw_dev_t){.product_id = LW_PRODUCT_UNKNOWN}));
    TEST_ASSERT_FALSE(lw_supported(&(lw_dev_t){.product_id = LW_PRODUCT_UNKNOWN, .flags = LW_DEV_IOTBT}));
    TEST_ASSERT_FALSE(lw_supported(&(lw_dev_t){.product_id = 151})); /* a socket */
    TEST_ASSERT_TRUE(lw_tested(&(lw_dev_t){.product_id = 0x27, .ble_version = 5}));
    TEST_ASSERT_FALSE(lw_tested(&(lw_dev_t){.product_id = 0x27, .ble_version = 5, .flags = LW_DEV_IOTBT}));
    TEST_ASSERT_FALSE(lw_effect_exists(&(lw_dev_t){.product_id = 0x27, .ble_version = 5}, 57));
}

/* The service data of a product 197 string light, issue #126 of the original. */
static void test_iotbt_advertisement(void)
{
    const uint8_t b[] = {10, 0x09, 'I', 'O', 'T', 'B', 'T', '6', 'E', '0', 0, /* name padded with a NUL */
                         17, 0x16, 0x00, 0x5A, 0x5B, 0x07, 1, 2, 3, 4, 5, 6, 0x00, 0xC5, 0x42, 0x08, 0x01, 0x2A};
    lw_adv_t a;
    lw_adv_init(&a);
    TEST_ASSERT_TRUE(lw_adv_parse(b, sizeof(b), &a));
    TEST_ASSERT_EQUAL(197, a.dev.product_id);
    TEST_ASSERT_EQUAL(7, a.dev.ble_version);
    TEST_ASSERT_EQUAL(8, a.dev.led_version);
    TEST_ASSERT_TRUE(a.dev.flags & LW_DEV_IOTBT);
    TEST_ASSERT_TRUE(lw_supported(&a.dev) && !lw_tested(&a.dev));
    TEST_ASSERT_EQUAL_STRING("IOTBT string", lw_model_name(&a.dev));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_packet_matches_the_original);
    RUN_TEST(test_effect_names_are_unique_and_whole);
    RUN_TEST(test_split_writes);
    RUN_TEST(test_captured_reports);
    RUN_TEST(test_static_colour_report_of_a_string);
    RUN_TEST(test_unknown_and_switches_are_not_supported);
    RUN_TEST(test_iotbt_advertisement);
    return UNITY_END();
}
