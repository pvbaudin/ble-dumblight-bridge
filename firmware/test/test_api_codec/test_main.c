#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "api_codec.h"

void setUp(void) {}
void tearDown(void) {}

static const char *parse(const char *json, light_req_t *r)
{
    cJSON *j = cJSON_Parse(json);
    const char *err = api_parse_state(j, r);
    cJSON_Delete(j);
    return err;
}

static void test_state_full(void)
{
    light_req_t r;
    TEST_ASSERT_NULL(parse("{\"on\":true,\"rgb\":[1,2,3],\"brightness\":9,\"transition\":1.25,\"x\":1}", &r));
    TEST_ASSERT_TRUE(r.has_on && r.on && r.has_brightness && r.has_fade);
    TEST_ASSERT_EQUAL(REQ_RGB, r.mode);
    TEST_ASSERT_EQUAL(3, r.b);
    TEST_ASSERT_EQUAL(125, r.fade);
    TEST_ASSERT_NULL(parse("{\"effect\":56,\"effect_speed\":0}", &r));
    TEST_ASSERT_EQUAL(56, r.effect);
    TEST_ASSERT_NULL(parse("{\"white\":true}", &r));
    TEST_ASSERT_EQUAL(REQ_WHITE, r.mode);
}

static void test_state_rejects(void)
{
    const char *bad[] = {
        "nonsense", "[]", "{}", "{\"transition\":1}", "{\"on\":1}", "{\"brightness\":0}", "{\"brightness\":256}",
        "{\"brightness\":1.5}", "{\"brightness\":\"9\"}", "{\"brightness\":1e300}", "{\"rgb\":[1,2]}",
        "{\"rgb\":[1,2,256]}", "{\"rgb\":[1,2,null]}", "{\"rgb\":\"red\"}", "{\"white\":false}", "{\"effect\":0}",
        "{\"effect\":1000}", "{\"color_temp\":100}", "{\"color_temp\":3000,\"white\":true}", "{\"effect\":null}", "{\"effect_speed\":101}", "{\"on\":true,\"transition\":-1}",
        "{\"on\":true,\"transition\":601}", "{\"rgb\":[1,2,3],\"white\":true}", "{\"effect\":37,\"white\":true}",
    };
    light_req_t r;
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) TEST_ASSERT_NOT_NULL_MESSAGE(parse(bad[i], &r), bad[i]);
}

static void test_deep_nesting_is_refused(void)
{
    char deep[1001];
    memset(deep, '[', 1000);
    deep[1000] = '\0';
    cJSON *j = cJSON_Parse(deep);
    TEST_ASSERT_NULL(j);
    TEST_ASSERT_NULL(cJSON_Parse("[[[[[[[[[[1]]]]]]]]]]"));
}

static const char *name(const char *json, char *out)
{
    cJSON *j = cJSON_Parse(json);
    const char *err = api_parse_name(j, "name", out);
    cJSON_Delete(j);
    return err;
}

static void test_name(void)
{
    char out[NAME_LEN];
    TEST_ASSERT_NULL(name("{\"name\":\"Caf\u00e9 \u2600\"}", out));
    TEST_ASSERT_EQUAL_STRING("Caf\u00e9 \u2600", out);
    TEST_ASSERT_NULL(name("{\"name\":\"12345678901234567890123456789012\"}", out));
    TEST_ASSERT_NOT_NULL(name("{\"name\":\"123456789012345678901234567890123\"}", out));
    TEST_ASSERT_NOT_NULL(name("{\"name\":\"\"}", out));
    TEST_ASSERT_NOT_NULL(name("{\"name\":3}", out));
    TEST_ASSERT_NOT_NULL(name("{}", out));
    TEST_ASSERT_NOT_NULL(name("{\"name\":\"a\\nb\"}", out));
    TEST_ASSERT_NOT_NULL(name("{\"name\":\"\xff\"}", out));
    TEST_ASSERT_NOT_NULL(name("{\"name\":\"\xe2\x98\"}", out));
}

static void test_address(void)
{
    char id[ID_LEN], a[18];
    TEST_ASSERT_TRUE(api_parse_address("08:B6:1F:D4:E5:F6", id));
    TEST_ASSERT_EQUAL_STRING("08b61fd4e5f6", id);
    api_format_address(id, a);
    TEST_ASSERT_EQUAL_STRING("08:B6:1F:D4:E5:F6", a);
    TEST_ASSERT_TRUE(api_parse_address("08b61fd4e5f6", id));
    TEST_ASSERT_FALSE(api_parse_address("08:65:F0:79:97", id));
    TEST_ASSERT_FALSE(api_parse_address("08:B6:1F:D4:E5:F6:00", id));
    TEST_ASSERT_FALSE(api_parse_address("08:65:F0:79:97:2G", id));
}

static void expect_json(cJSON *j, const char *want)
{
    char *got = cJSON_PrintUnformatted(j);
    TEST_ASSERT_EQUAL_STRING(want, got);
    free(got);
    cJSON_Delete(j);
}

static void test_light_json(void)
{
    light_view_t v = {.id = "08b61fd4e5f6", .name = "Desk \"1\"", .dev = {.product_id = 39, .ble_version = 5, .fw_version = 0x14, .led_version = 1},
                      .connected = true, .rssi = -50};
    light_state_init(&v.state, &v.dev);
    expect_json(api_light(&v),
                "{\"id\":\"08b61fd4e5f6\",\"address\":\"08:B6:1F:D4:E5:F6\",\"name\":\"Desk \\\"1\\\"\",\"model\":"
                "\"Ctrl_Mini_RGBW\",\"product_id\":39,\"firmware\":\"14.01\",\"ble_version\":5,\"tested\":true,"
                "\"modes\":[\"rgb\",\"white\",\"effect\"],\"fades\":true,\"connected\":true,"
                "\"rssi\":-50,\"state\":null}");
    v.state.known = true;
    v.state.mode = LW_MODE_EFFECT;
    cJSON *j = api_light(&v);
    expect_json(cJSON_DetachItemFromObject(j, "state"),
                "{\"on\":false,\"mode\":\"effect\",\"brightness\":255,\"rgb\":[255,255,255],\"effect\":37,"
                "\"effect_speed\":50}");
    cJSON_Delete(j);
}

static void test_found_json(void)
{
    found_view_t f = {.id = "08b61fd4e5f6", .rssi = -48};
    lw_adv_init(&f.adv);
    expect_json(api_found(&f, 1),
                "[{\"address\":\"08:B6:1F:D4:E5:F6\",\"id\":\"08b61fd4e5f6\",\"name\":\"\",\"rssi\":-48,"
                "\"product_id\":null,\"model\":\"\",\"ble_version\":null,\"supported\":false,\"tested\":false,"
                "\"added\":false}]");
    cJSON *e = api_effects(&(lw_dev_t){.product_id = 39, .ble_version = 5});
    TEST_ASSERT_EQUAL(20, cJSON_GetArraySize(cJSON_GetObjectItem(e, "effects")));
    cJSON_Delete(e);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_state_full);
    RUN_TEST(test_state_rejects);
    RUN_TEST(test_deep_nesting_is_refused);
    RUN_TEST(test_name);
    RUN_TEST(test_address);
    RUN_TEST(test_light_json);
    RUN_TEST(test_found_json);
    return UNITY_END();
}
