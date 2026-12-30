#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "hue.h"

void setUp(void) {}
void tearDown(void) {}

static const lw_dev_t SUNSET = {.product_id = 0x27, .ble_version = 5};
static const lw_dev_t BULB = {.product_id = 0x35, .ble_version = 5};
static const lw_dev_t DIMMER = {.product_id = 0x41, .ble_version = 5};

static light_view_t view(lw_dev_t dev)
{
    light_view_t v = {.id = "08b61f0a1b2c", .name = "Desk", .addr = {8, 0xb6, 0x1f, 0x0a, 0x1b, 0x2c}, .dev = dev,
                      .connected = true};
    light_state_init(&v.state, &dev);
    v.state.known = v.state.on = true;
    v.state.mode = LW_MODE_RGB;
    v.state.brightness = 255;
    v.state.r = 255;
    return v;
}

static const char *parse(const char *json, const lw_dev_t *d, light_req_t *r)
{
    cJSON *j = cJSON_Parse(json);
    const char *e = hue_parse_state(j, d, r);
    cJSON_Delete(j);
    return e;
}

static int num(const cJSON *o, const char *key)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, key);
    TEST_ASSERT_TRUE_MESSAGE(cJSON_IsNumber(i), key);
    return i->valueint;
}

static void test_routes(void)
{
    const struct {
        hue_method_t m;
        const char *path;
        hue_route_t want;
    } t[] = {
        {HUE_M_POST, "", HUE_PAIR}, {HUE_M_POST, "/", HUE_PAIR}, {HUE_M_GET, "", HUE_NO_USER},
        {HUE_M_PUT, "", HUE_NONE}, {HUE_M_GET, "/dumblight", HUE_ALL}, {HUE_M_GET, "/dumblight/", HUE_ALL},
        {HUE_M_GET, "/dumblights", HUE_NONE}, {HUE_M_GET, "/dumb", HUE_NONE},
        {HUE_M_GET, "/config", HUE_CONFIG}, {HUE_M_GET, "/x/config", HUE_CONFIG}, {HUE_M_GET, "/x/groups", HUE_GROUPS},
        {HUE_M_GET, "/x/lights", HUE_LIGHTS}, {HUE_M_GET, "/x/lights/12", HUE_LIGHT},
        {HUE_M_PUT, "/x/lights/12/state", HUE_SET}, {HUE_M_PUT, "/x/lights/12", HUE_NONE},
        {HUE_M_GET, "/x/lights/12/state", HUE_NONE}, {HUE_M_PUT, "/x/lights/1234567890/state", HUE_NONE},
        {HUE_M_PUT, "/x/lights//state", HUE_NONE}, {HUE_M_PUT, "/x/lights/1a/state", HUE_NONE},
        {HUE_M_GET, "//lights", HUE_NONE}, {HUE_M_GET, "x", HUE_NONE},
        /* our own API stays reachable */
        {HUE_M_GET, "/info", HUE_NONE}, {HUE_M_GET, "/lights", HUE_NONE}, {HUE_M_GET, "/effects", HUE_NONE},
        {HUE_M_GET, "/scan", HUE_NONE}, {HUE_M_GET, "/wifi", HUE_NONE}, {HUE_M_GET, "/wifi/scan", HUE_NONE},
        {HUE_M_GET, "/lights/123456789012", HUE_NONE}, {HUE_M_GET, "/lights/123456789012/effects", HUE_NONE},
        {HUE_M_POST, "/lights/123456789012/state", HUE_NONE}, {HUE_M_POST, "/ota", HUE_NONE},
        {HUE_M_POST, "/lights", HUE_NONE}, {HUE_M_OTHER, "/info", HUE_NONE}, {HUE_M_OTHER, "", HUE_NONE},
    };
    uint32_t n;
    for (size_t i = 0; i < sizeof(t) / sizeof(*t); i++)
        TEST_ASSERT_EQUAL_MESSAGE(t[i].want, hue_route(t[i].m, t[i].path, &n), t[i].path);
    hue_route(HUE_M_PUT, "/x/lights/12/state", &n);
    TEST_ASSERT_EQUAL(12, n);
}

static void test_requests(void)
{
    light_req_t r;
    TEST_ASSERT_NULL(parse("{\"on\":true}", &SUNSET, &r));
    TEST_ASSERT_TRUE(r.has_on && r.on && !r.has_brightness && r.mode == REQ_KEEP_MODE);
    TEST_ASSERT_NULL(parse("{\"on\":false,\"bri\":99,\"hue\":1,\"sat\":2}", &SUNSET, &r));
    TEST_ASSERT_TRUE(r.has_on && !r.on && !r.has_brightness && r.mode == REQ_KEEP_MODE);
    TEST_ASSERT_NULL(parse("{\"bri\":0}", &SUNSET, &r));
    TEST_ASSERT_TRUE(r.has_on && !r.on);
    TEST_ASSERT_NULL(parse("{\"on\":true,\"hue\":21845,\"sat\":254,\"transitiontime\":4}", &SUNSET, &r));
    TEST_ASSERT_EQUAL(REQ_RGB, r.mode);
    TEST_ASSERT_EQUAL(0, r.r);
    TEST_ASSERT_EQUAL(255, r.g);
    TEST_ASSERT_EQUAL(0, r.b);
    TEST_ASSERT_EQUAL(40, r.fade);
    TEST_ASSERT_NULL(parse("{\"hue\":0,\"sat\":0}", &SUNSET, &r)); /* "white" */
    TEST_ASSERT_EQUAL(REQ_WHITE, r.mode);
    TEST_ASSERT_NULL(parse("{\"ct\":300}", &SUNSET, &r)); /* has no colour temperature */
    TEST_ASSERT_TRUE(light_req_empty(&r));
    TEST_ASSERT_NULL(parse("{\"ct\":250}", &BULB, &r));
    TEST_ASSERT_EQUAL(REQ_WHITE, r.mode);
    TEST_ASSERT_EQUAL(4000, r.kelvin);
    TEST_ASSERT_NULL(parse("{\"ct\":500}", &BULB, &r));
    TEST_ASSERT_EQUAL(LW_KELVIN_MIN, r.kelvin);
    TEST_ASSERT_NULL(parse("{\"on\":true,\"bri\":10,\"hue\":5,\"sat\":200}", &DIMMER, &r));
    TEST_ASSERT_TRUE(r.has_brightness && r.mode == REQ_KEEP_MODE);
    TEST_ASSERT_NULL(light_req_check(&r, &DIMMER));

    const char *bad[] = {"nonsense", "[]", "{\"on\":1}", "{\"bri\":-1}", "{\"bri\":256}", "{\"bri\":\"9\"}",
                         "{\"hue\":70000}", "{\"sat\":1e300}", "{\"ct\":null}"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        TEST_ASSERT_NOT_NULL_MESSAGE(parse(bad[i], &SUNSET, &r), bad[i]);
}

/* What Alexa sets must read back the same. */
static void test_round_trip(void)
{
    hue_memo_t memo[MAX_LIGHTS] = {0};
    light_view_t v = view(SUNSET);
    light_req_t r;
    char json[80];
    for (int bri = 1; bri <= 254; bri++) {
        int hue = bri * 257 + 3, sat = 255 - bri;
        snprintf(json, sizeof(json), "{\"on\":true,\"bri\":%d,\"hue\":%d,\"sat\":%d}", bri, hue, sat);
        cJSON *body = cJSON_Parse(json);
        TEST_ASSERT_NULL(hue_parse_state(body, &v.dev, &r));
        hue_remember(memo, hue_number(&v), body, &r);
        cJSON_Delete(body);
        v.state.brightness = r.brightness;
        v.state.r = r.r, v.state.g = r.g, v.state.b = r.b;
        cJSON *o = hue_light(&v, memo), *st = cJSON_GetObjectItem(o, "state");
        TEST_ASSERT_EQUAL(bri, num(st, "bri"));
        TEST_ASSERT_EQUAL(hue, num(st, "hue"));
        TEST_ASSERT_EQUAL(sat, num(st, "sat"));
        cJSON_Delete(o);
        /* without the memory it is only close */
        const hue_memo_t none[MAX_LIGHTS] = {0};
        o = hue_light(&v, none), st = cJSON_GetObjectItem(o, "state");
        TEST_ASSERT_INT_WITHIN(1, sat, num(st, "sat"));
        cJSON_Delete(o);
    }
    v = view(BULB);
    v.state.mode = LW_MODE_WHITE;
    for (int ct = 154; ct <= 370; ct++) {
        snprintf(json, sizeof(json), "{\"ct\":%d}", ct);
        TEST_ASSERT_NULL(parse(json, &v.dev, &r));
        v.state.kelvin = r.kelvin;
        cJSON *o = hue_light(&v, memo), *st = cJSON_GetObjectItem(o, "state");
        TEST_ASSERT_EQUAL(ct, num(st, "ct"));
        TEST_ASSERT_EQUAL_STRING("ct", cJSON_GetObjectItem(st, "colormode")->valuestring);
        cJSON_Delete(o);
    }
}

static void test_memo_is_per_light(void)
{
    hue_memo_t memo[MAX_LIGHTS] = {0};
    light_req_t r = {.mode = REQ_RGB, .r = 9};
    cJSON *body = cJSON_Parse("{\"hue\":1000,\"sat\":100}");
    for (uint32_t i = 1; i <= MAX_LIGHTS + 1; i++) hue_remember(memo, i, body, &r);
    TEST_ASSERT_EQUAL(MAX_LIGHTS + 1, memo[0].number);
    TEST_ASSERT_EQUAL(2, memo[MAX_LIGHTS - 1].number);
    hue_remember(memo, 3, body, &r); /* known: updated in place */
    TEST_ASSERT_EQUAL(MAX_LIGHTS + 1, memo[0].number);
    cJSON_Delete(body);
}

static void test_objects(void)
{
    const hue_memo_t memo[MAX_LIGHTS] = {0};
    light_view_t v[3] = {view(SUNSET), view(BULB), view(DIMMER)};
    v[1].addr[5] = 1;
    v[2].addr[5] = 2;
    v[2].connected = false;
    cJSON *all = hue_lights(v, 3, memo);
    TEST_ASSERT_EQUAL(3, cJSON_GetArraySize(all));
    const char *types[] = {"Color light", "Extended color light", "Dimmable light"};
    for (int i = 0; i < 3; i++) {
        cJSON *o = cJSON_GetArrayItem(all, i);
        TEST_ASSERT_EQUAL_STRING(types[i], cJSON_GetObjectItem(o, "type")->valuestring);
        TEST_ASSERT_EQUAL(i != 2, cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "state"), "reachable")));
        TEST_ASSERT_EQUAL_PTR(&v[i], hue_find(v, 3, strtoul(o->string, NULL, 10)));
    }
    TEST_ASSERT_EQUAL_STRING("08:b6:1f:0a:1b:2c:00:11-0b",
                             cJSON_GetObjectItem(cJSON_GetArrayItem(all, 0), "uniqueid")->valuestring);
    TEST_ASSERT_NULL(hue_find(v, 3, 5));
    cJSON_Delete(all);

    cJSON *body = cJSON_Parse("{\"on\":true,\"bri\":5,\"other\":1}"), *ok = hue_success(7, body);
    char *text = cJSON_PrintUnformatted(ok);
    TEST_ASSERT_EQUAL_STRING("[{\"success\":{\"/lights/7/state/on\":true}},{\"success\":{\"/lights/7/state/bri\":5}}]", text);
    cJSON_free(text);
    cJSON_Delete(ok);
    cJSON_Delete(body);
}

static void test_discovery(void)
{
    const char *id = "a0a3b3a1b2c3", *ip = "192.168.100.200";
    char out[1200];
    const char *echo = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 3\r\nST: ";
    const struct {
        const char *st, *want;
    } t[] = {{"ssdp:all", "ST: upnp:rootdevice\r\n"},
             {"upnp:rootdevice", "ST: upnp:rootdevice\r\n"},
             {"urn:schemas-upnp-org:device:Basic:1", "ST: urn:schemas-upnp-org:device:basic:1\r\n"},
             {"urn:dial-multiscreen-org:service:dial:1", NULL}};
    for (size_t i = 0; i < sizeof(t) / sizeof(*t); i++) {
        char q[300];
        int n = snprintf(q, sizeof(q), "%s%s\r\n\r\n", echo, t[i].st);
        size_t len = hue_ssdp_reply(q, n, id, ip, out, 512);
        TEST_ASSERT_EQUAL(t[i].want != NULL, len > 0);
        if (!len) continue;
        TEST_ASSERT_NOT_NULL(strstr(out, t[i].want));
        TEST_ASSERT_NOT_NULL(strstr(out, "LOCATION: http://192.168.100.200:80/description.xml\r\n"));
        TEST_ASSERT_NOT_NULL(strstr(out, "hue-bridgeid: A0A3B3FFFEA1B2C3\r\n"));
        TEST_ASSERT_EQUAL_STRING("\r\n\r\n", out + len - 4);
    }
    TEST_ASSERT_EQUAL(0, hue_ssdp_reply("NOTIFY * ssdp:all", 17, id, ip, out, sizeof(out)));
    TEST_ASSERT_EQUAL(0, hue_ssdp_reply("M-SEARCH ssdp:all", 17, id, ip, out, 100)); /* does not fit */
    TEST_ASSERT_EQUAL(0, hue_ssdp_reply("", 0, id, ip, out, sizeof(out)));
    TEST_ASSERT_TRUE(hue_description(id, ip, out, 1024) > 0);
    TEST_ASSERT_NOT_NULL(strstr(out, "<UDN>uuid:2f402f80-da50-11e1-9b23-a0a3b3a1b2c3</UDN>"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_routes);
    RUN_TEST(test_requests);
    RUN_TEST(test_round_trip);
    RUN_TEST(test_memo_is_per_light);
    RUN_TEST(test_objects);
    RUN_TEST(test_discovery);
    return UNITY_END();
}
