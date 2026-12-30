#include <unity.h>

#include "light_core.h"

static light_state_t s;
static lw_packet_t plan;
static uint8_t seq;

static const lw_dev_t LAMP = {.product_id = 0x27, .ble_version = 5, .flags = LW_DEV_VERSION_KNOWN};

void setUp(void)
{
    light_state_init(&s, &LAMP);
    s.known = true;
    s.on = true;
    seq = 0;
}
void tearDown(void) {}

#define CMD (plan.data + 8)

static uint32_t fade(void) { return CMD[7] << 16 | CMD[8] << 8 | CMD[9]; }

static void test_colour_and_brightness(void)
{
    light_req_t r = {.mode = REQ_RGB, .r = 128, .g = 0, .b = 0, .has_brightness = true, .brightness = 128,
                     .has_fade = true, .fade = 200};
    light_plan(&s, &LAMP, &r, &seq, 0, &plan);
    TEST_ASSERT_EQUAL_HEX8(0xA1, CMD[1]);
    TEST_ASSERT_EQUAL(25, CMD[4]); /* half as seen is a quarter of the light */
    TEST_ASSERT_EQUAL(200, fade());
    TEST_ASSERT_EQUAL(255, s.r); /* stored at full brightness */
}

/* Measured: a colour command switches the lamp on, so no power command (and no flash of the old colour). */
static void test_colour_from_off_is_one_packet(void)
{
    s.on = false;
    light_req_t r = {.has_on = true, .on = true, .mode = REQ_RGB, .r = 255, .has_fade = true, .fade = 300};
    light_plan(&s, &LAMP, &r, &seq, 0, &plan);
    TEST_ASSERT_EQUAL_HEX8(0xA1, CMD[1]);
    TEST_ASSERT_EQUAL(300, fade());
    TEST_ASSERT_TRUE(s.on);
    TEST_ASSERT_EQUAL(1, seq);
}

static void test_plain_power(void)
{
    s.on = false;
    s.brightness = 40;
    light_req_t on = {.has_on = true, .on = true, .has_fade = true, .fade = 500};
    light_plan(&s, &LAMP, &on, &seq, 0, &plan);
    TEST_ASSERT_EQUAL(500, fade());
    light_req_t off = {.has_on = true, .has_brightness = true, .brightness = 200, .has_speed = true, .speed = 70};
    light_plan(&s, &LAMP, &off, &seq, 0, &plan);
    TEST_ASSERT_EQUAL_HEX8(0x24, CMD[1]);
    TEST_ASSERT_EQUAL(40, s.brightness); /* kept while off */
    TEST_ASSERT_EQUAL(70, s.effect_speed);
    TEST_ASSERT_FALSE(s.on);
}

static void test_brightness_keeps_mode(void)
{
    light_req_t r = {.has_brightness = true, .brightness = 128};
    s.mode = LW_MODE_WHITE;
    light_plan(&s, &LAMP, &r, &seq, 0, &plan);
    TEST_ASSERT_EQUAL_HEX8(0xB1, CMD[1]);
    s.mode = LW_MODE_EFFECT;
    s.effect = 40;
    light_plan(&s, &LAMP, &r, &seq, 0, &plan);
    TEST_ASSERT_EQUAL_HEX8(0x38, CMD[0]);
    TEST_ASSERT_EQUAL(40, CMD[1]);
    TEST_ASSERT_EQUAL(25, CMD[3]);
}

static void test_default_fades(void)
{
    lw_packet_t want;
    s.mode = LW_MODE_RGB;
    s.r = 255, s.g = s.b = 0;
    light_req_t r = {.has_brightness = true, .brightness = 255};
    light_plan(&s, &LAMP, &r, &seq, 0, &plan);
    lw_build_rgb(&want, seq, 255, 0, 0, 100, LW_FADE_DEFAULT_LIGHT);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want.data, plan.data, want.len);
    TEST_ASSERT_TRUE(s.settle_at >= LW_FADE_DEFAULT_LIGHT * 10); /* reports during the fade are not adopted */

    r.has_fade = true; /* an explicit zero still means at once */
    light_plan(&s, &LAMP, &r, &seq, 0, &plan);
    lw_build_rgb(&want, seq, 255, 0, 0, 100, 0);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want.data, plan.data, want.len);
}

static void test_speed_outside_effect_is_only_remembered(void)
{
    light_req_t r = {.has_speed = true, .speed = 90};
    light_plan(&s, &LAMP, &r, &seq, 0, &plan);
    TEST_ASSERT_EQUAL(90, s.effect_speed);
    TEST_ASSERT_EQUAL(LW_MODE_RGB, s.mode);
}

static void test_brightness_curve(void)
{
    TEST_ASSERT_EQUAL(25, light_pct(128));
    TEST_ASSERT_EQUAL(1, light_pct(10));
    for (int b = 1; b < 255; b++) TEST_ASSERT_TRUE(light_pct(b) <= light_pct(b + 1));
    /* What the lamp reports back, rounded to whole percents, must not move the slider noticeably. */
    for (int b = 30; b <= 255; b++) {
        light_state_t a;
        light_state_init(&a, &LAMP);
        a.brightness = 1;
        a.mode = LW_MODE_WHITE;
        lw_state_t rep = {.on = true, .mode = LW_MODE_WHITE, .white = (uint8_t)(light_pct(b) * 255 / 100)};
        if (rep.white <= 6) continue; /* within the tolerance of the state it starts from */
        light_report(&a, &rep, 0);
        TEST_ASSERT_INT_WITHIN(6, b, a.brightness);
    }
}

static void test_merge(void)
{
    light_req_t p = {.mode = REQ_RGB, .r = 255}, n = {.has_brightness = true, .brightness = 10};
    light_req_merge(&p, &n);
    TEST_ASSERT_EQUAL(REQ_RGB, p.mode);
    TEST_ASSERT_EQUAL(10, p.brightness);
    light_req_t off = {.has_on = true};
    light_req_merge(&p, &off);
    TEST_ASSERT_TRUE(p.has_on && !p.on && p.mode == REQ_KEEP_MODE);
    light_req_t col = {.mode = REQ_WHITE};
    light_req_merge(&p, &col);
    TEST_ASSERT_FALSE(p.has_on);
    TEST_ASSERT_EQUAL(REQ_WHITE, p.mode);
    light_req_t none = {.has_fade = true};
    TEST_ASSERT_TRUE(light_req_empty(&none));
}

static void test_reports_mid_fade_are_ignored(void)
{
    light_req_t r = {.mode = REQ_RGB, .b = 255, .has_fade = true, .fade = 300};
    light_plan(&s, &LAMP, &r, &seq, 0xFFFFFF00u, &plan); /* spans the 32-bit millisecond wrap */
    lw_state_t mid = {.on = true, .mode = LW_MODE_RGB, .r = 100, .b = 100};
    TEST_ASSERT_FALSE(light_report(&s, &mid, 1000));
    TEST_ASSERT_EQUAL(0, s.r);
    TEST_ASSERT_TRUE(light_report(&s, &mid, 5000));
    TEST_ASSERT_EQUAL(255, s.r);
    TEST_ASSERT_EQUAL(160, s.brightness); /* 100 of 255 in light looks like 160 of 255 */
}

static void test_rounding_does_not_change_state(void)
{
    s.r = 255, s.g = 43, s.b = 0, s.brightness = 140; /* 30 % of the light */
    lw_state_t rep = {.on = true, .mode = LW_MODE_RGB, .r = 77, .g = 13, .b = 0};
    TEST_ASSERT_FALSE(light_report(&s, &rep, 0));
    TEST_ASSERT_EQUAL(43, s.g);
}

static void test_external_change_and_off_reports(void)
{
    s.brightness = 200;
    lw_state_t off = {.on = false, .mode = LW_MODE_RGB};
    TEST_ASSERT_TRUE(light_report(&s, &off, 0));
    TEST_ASSERT_FALSE(s.on);
    TEST_ASSERT_EQUAL(200, s.brightness);
    lw_state_t white = {.on = true, .mode = LW_MODE_WHITE, .white = 128};
    TEST_ASSERT_TRUE(light_report(&s, &white, 0));
    TEST_ASSERT_EQUAL(LW_MODE_WHITE, s.mode);
    TEST_ASSERT_EQUAL(181, s.brightness);
    lw_state_t eff = {.on = true, .mode = LW_MODE_EFFECT, .effect = 40, .speed_pct = 100};
    TEST_ASSERT_TRUE(light_report(&s, &eff, 0));
    TEST_ASSERT_EQUAL(100, s.effect_speed);
    TEST_ASSERT_EQUAL(40, s.effect);
}

static void test_pct_and_backoff(void)
{
    TEST_ASSERT_EQUAL(1, light_pct(1));
    TEST_ASSERT_EQUAL(100, light_pct(255));
    TEST_ASSERT_EQUAL(0, backoff_ms(0));
    TEST_ASSERT_EQUAL(1000, backoff_ms(1));
    TEST_ASSERT_EQUAL(32000, backoff_ms(100));
}

static void test_other_models(void)
{
    const lw_dev_t bulb = {.product_id = 0x35, .ble_version = 5, .led_version = 9, .flags = LW_DEV_VERSION_KNOWN};
    light_state_t b;
    light_state_init(&b, &bulb);
    light_req_t r = {.mode = REQ_WHITE, .kelvin = 4600, .has_brightness = true, .brightness = 255, .has_fade = true,
                     .fade = 3000};
    TEST_ASSERT_NULL(light_req_check(&r, &bulb));
    TEST_ASSERT_TRUE(light_needs_power(&b, &bulb, &r)); /* only our lamp is known to switch on by itself */
    light_plan(&b, &bulb, &r, &seq, 0, &plan);
    TEST_ASSERT_FALSE(light_needs_power(&b, &bulb, &r));
    TEST_ASSERT_EQUAL_HEX8(0x31, CMD[0]);
    TEST_ASSERT_EQUAL(LW_MODE_WHITE, b.mode);
    TEST_ASSERT_EQUAL(4600, b.kelvin);
    TEST_ASSERT_TRUE(time_reached(1000, b.settle_at)); /* it does not fade, so there is nothing to wait for */
    lw_state_t rep = {.on = true, .mode = LW_MODE_WHITE, .white = 254, .kelvin = 4585};
    TEST_ASSERT_FALSE(light_report(&b, &rep, 5000)); /* rounding */
    rep.kelvin = 2700;
    TEST_ASSERT_TRUE(light_report(&b, &rep, 5000));
    TEST_ASSERT_EQUAL(2700, b.kelvin);

    const lw_dev_t dim = {.product_id = 0x41, .led_version = 3, .flags = LW_DEV_VERSION_KNOWN};
    light_state_init(&b, &dim);
    TEST_ASSERT_EQUAL(LW_MODE_DIM, b.mode);
    TEST_ASSERT_NOT_NULL(light_req_check(&(light_req_t){.mode = REQ_RGB}, &dim));
    TEST_ASSERT_NOT_NULL(light_req_check(&(light_req_t){.mode = REQ_WHITE}, &dim));
    TEST_ASSERT_NOT_NULL(light_req_check(&(light_req_t){.mode = REQ_EFFECT, .effect = 37}, &dim));
    TEST_ASSERT_NOT_NULL(light_req_check(&(light_req_t){.mode = REQ_WHITE, .kelvin = 3000}, &LAMP));
    TEST_ASSERT_NULL(light_req_check(&(light_req_t){.mode = REQ_WHITE}, &LAMP));
    r = (light_req_t){.has_brightness = true, .brightness = 128};
    light_plan(&b, &dim, &r, &seq, 0, &plan);
    TEST_ASSERT_EQUAL_HEX8(0x3B, CMD[0]);
    TEST_ASSERT_EQUAL_HEX8(0x01, CMD[1]);
    TEST_ASSERT_EQUAL(25, CMD[4]);
    TEST_ASSERT_FALSE(light_needs_power(&s, &LAMP, &r));

    /* a report that only tells the power state changes nothing else */
    const light_state_t before = b;
    TEST_ASSERT_TRUE(light_report(&b, &(lw_state_t){.on = false, .speed_pct = LW_SPEED_UNKNOWN}, 5000));
    TEST_ASSERT_FALSE(b.on);
    TEST_ASSERT_EQUAL(before.brightness, b.brightness);
    TEST_ASSERT_EQUAL(before.mode, b.mode);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_colour_and_brightness);
    RUN_TEST(test_colour_from_off_is_one_packet);
    RUN_TEST(test_plain_power);
    RUN_TEST(test_brightness_keeps_mode);
    RUN_TEST(test_speed_outside_effect_is_only_remembered);
    RUN_TEST(test_merge);
    RUN_TEST(test_reports_mid_fade_are_ignored);
    RUN_TEST(test_rounding_does_not_change_state);
    RUN_TEST(test_external_change_and_off_reports);
    RUN_TEST(test_pct_and_backoff);
    RUN_TEST(test_default_fades);
    RUN_TEST(test_brightness_curve);
    RUN_TEST(test_other_models);
    return UNITY_END();
}
