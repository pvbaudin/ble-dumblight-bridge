#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "ideal_led.h"
#include "lednetwf.h"
#include "light_core.h"

typedef enum { OP_POWER, OP_RGB, OP_EFFECT, OP_LEVELS, OP_COUNT } op_t;
typedef struct {
    uint16_t product, mtu;
    uint8_t op;
    uint8_t a[4];
    const char *writes; /* hex, separated by spaces; + is the second characteristic */
} vector_t;
#include "vectors.h"

void setUp(void) {}
void tearDown(void) {}

static const uint8_t KEY[16] = {0x34, 0x52, 0x2A, 0x5B, 0x7A, 0x6E, 0x49, 0x2C,
                                0x08, 0x09, 0x0A, 0x9D, 0x8D, 0x2A, 0x23, 0xF8};
static const lw_dev_t TREE = {.product_id = 0x0D, .flags = LW_DEV_IDEAL};
static const lw_dev_t STRIP = {.product_id = 0x10, .flags = LW_DEV_IDEAL};

static void writes_of(const lw_packet_t *p, size_t max, char *out)
{
    lw_write_t w;
    char *o = out;
    *o = '\0';
    for (size_t pos = 0; lw_write_part(p, &pos, max, &w);) {
        if (o != out) *o++ = ' ';
        if (w.second) *o++ = '+';
        for (int i = 0; i < w.len; i++) o += snprintf(o, 3, "%02x", w.data[i]);
    }
}

static void test_aes(void)
{
    /* FIPS 197, appendix C.1 */
    uint8_t key[16], in[16], out[16];
    for (int i = 0; i < 16; i++) {
        key[i] = i;
        in[i] = i * 0x11;
    }
    const uint8_t want[16] = {0x69, 0xC4, 0xE0, 0xD8, 0x6A, 0x7B, 0x04, 0x30,
                              0xD8, 0xCD, 0xB7, 0x80, 0x70, 0xB4, 0xC5, 0x5A};
    il_aes(key, in, out, true);
    TEST_ASSERT_EQUAL_MEMORY(want, out, 16);
    il_aes(key, out, out, false);
    TEST_ASSERT_EQUAL_MEMORY(in, out, 16);
}

static void test_every_write_matches_the_original(void)
{
    int bad = 0;
    const int n = sizeof(VECTORS) / sizeof(*VECTORS);
    for (int i = 0; i < n; i++) {
        const vector_t *v = &VECTORS[i];
        const lw_dev_t d = {.product_id = v->product, .flags = LW_DEV_IDEAL};
        const uint8_t *a = v->a;
        lw_packet_t p = {0};
        lw_effect_t e;
        TEST_ASSERT_TRUE(lw_supported(&d) && !lw_tested(&d));
        switch (v->op) {
        case OP_POWER: lw_power(&p, &d, 0, a[0], 0); break;
        case OP_RGB: lw_rgb(&p, &d, 0, a[0], a[1], a[2], a[3], 0); break;
        case OP_EFFECT:
            TEST_ASSERT_TRUE(lw_effect_exists(&d, a[0]));
            lw_effect(&p, &d, 0, a[0], a[1], a[2]);
            break;
        case OP_LEVELS:
            TEST_ASSERT_TRUE(lw_has_levels(&d));
            lw_levels(&p, &d, a[0], a[1]);
            break;
        default: {
            int pos = 0, count = 0;
            while (lw_effect_next(&d, &pos, &e)) count++;
            TEST_ASSERT_EQUAL(a[0], count);
            continue;
        }
        }
        TEST_ASSERT_LESS_OR_EQUAL(LW_MAX_PACKET, p.len);
        char got[600];
        writes_of(&p, v->mtu - 3, got);
        if (strcmp(got, v->writes) != 0 && ++bad < 10)
            printf("product %d mtu %d op %d (%d %d %d %d)\n  got  %s\n  want %s\n", v->product, v->mtu, v->op, a[0], a[1],
                   a[2], a[3], got, v->writes);
    }
    printf("%d of %d differ\n", bad, n);
    TEST_ASSERT_EQUAL(0, bad);
}

static lw_ack_t answer(const lw_dev_t *d, lw_wait_t wait, const char *plain)
{
    uint8_t a[16] = {0}, enc[16];
    a[0] = strlen(plain);
    memcpy(a + 1, plain, a[0]);
    il_aes(KEY, a, enc, true);
    return lw_ack(d, wait, enc, 16);
}

static void test_answers(void)
{
    lw_packet_t p;
    lw_write_t w;
    size_t pos = 0;
    lw_effect(&p, &STRIP, 0, 1, 50, 100);
    TEST_ASSERT_TRUE(lw_write_part(&p, &pos, 20, &w));
    TEST_ASSERT_EQUAL(LW_WAIT_COLOURS_OK, w.wait);
    TEST_ASSERT_EQUAL(LW_ACK_NONE, answer(&STRIP, w.wait, "SGLSOK"));
    TEST_ASSERT_EQUAL(LW_ACK_NEXT, answer(&STRIP, w.wait, "MULTOK"));
    TEST_ASSERT_TRUE(lw_write_part(&p, &pos, 20, &w));
    TEST_ASSERT_TRUE(w.second && w.len == 20);
    TEST_ASSERT_EQUAL(LW_ACK_NEXT, answer(&STRIP, w.wait, "MULTREOK"));
    TEST_ASSERT_EQUAL(LW_ACK_DONE, answer(&STRIP, w.wait, "MULTCPOK"));
    pos = 0;
    lw_effect(&p, &TREE, 0, 1, 50, 100);
    TEST_ASSERT_TRUE(lw_write_part(&p, &pos, 20, &w));
    TEST_ASSERT_EQUAL(LW_ACK_NEXT, answer(&TREE, w.wait, "EFF\x01OK"));
    TEST_ASSERT_EQUAL(LW_ACK_NONE, answer(&TREE, w.wait, "ERROR"));

    /* answers are never taken for a state, and short ones are harmless */
    lw_state_t s;
    const uint8_t junk[20] = {0x81};
    for (size_t n = 0; n <= sizeof(junk); n++) {
        TEST_ASSERT_EQUAL(LW_RX_IGNORED, lw_read(&TREE, junk, n, &s));
        TEST_ASSERT_EQUAL(LW_ACK_NONE, lw_ack(&TREE, LW_WAIT_EFFECT, junk, n));
    }
}

static bool found(const char *name, const uint8_t *company, size_t n, lw_adv_t *a)
{
    uint8_t b[64];
    size_t len = 0;
    bool ok = false;
    lw_adv_init(a);
    if (company) { /* company data and name come in separate packets */
        b[0] = n + 1;
        b[1] = 0xFF;
        memcpy(b + 2, company, n);
        ok = lw_adv_parse(b, n + 2, a);
    }
    if (name) {
        len = strlen(name);
        b[0] = len + 1;
        b[1] = 0x09;
        memcpy(b + 2, name, len);
        ok = lw_adv_parse(b, len + 2, a);
    }
    return ok;
}

static void test_advertisements(void)
{
    lw_adv_t a;
    const uint8_t tree[] = {0x54, 0x52, 0x00, 0x61, 0x0D, 0x00, 0x32, 0x00, 0x00, 0x27};
    TEST_ASSERT_TRUE(found("IDL-ABE09B", tree, sizeof(tree), &a));
    TEST_ASSERT_TRUE(lw_supported(&a.dev) && !lw_tested(&a.dev));
    TEST_ASSERT_EQUAL_STRING("iDeal tree", lw_model_name(&a.dev));
    TEST_ASSERT_TRUE(found(NULL, tree, sizeof(tree), &a)); /* the app never looks at the name */
    TEST_ASSERT_TRUE(lw_supported(&a.dev));

    TEST_ASSERT_TRUE(found("ISP-ABE09B", NULL, 0, &a)); /* wait for the type */
    TEST_ASSERT_FALSE(lw_supported(&a.dev));

    const uint8_t bar[] = {0x54, 0x52, 0x00, 0x61, 0x12, 0x00};
    TEST_ASSERT_TRUE(found("ISP-ABE09B", bar, sizeof(bar), &a));
    TEST_ASSERT_FALSE(lw_supported(&a.dev));

    const uint8_t newer[] = {0x54, 0x52, 0x00, 0x61, 0x33, 0x00};
    TEST_ASSERT_TRUE(found("ISP-ABE09B", newer, sizeof(newer), &a));
    TEST_ASSERT_TRUE(lw_supported(&a.dev));
    TEST_ASSERT_TRUE(found("Something", newer, sizeof(newer), &a));
    TEST_ASSERT_FALSE(lw_supported(&a.dev));

    const uint8_t at[] = {0xD6, 0x05, 'A', 'T', 1, 2};
    TEST_ASSERT_TRUE(found(NULL, at, sizeof(at), &a));
    TEST_ASSERT_EQUAL_STRING("iDeal strip", lw_model_name(&a.dev));

    const uint8_t apple[] = {0x4C, 0x00, 0x02, 0x15, 0x0D};
    TEST_ASSERT_FALSE(found("Phone", apple, sizeof(apple), &a));
}

static void test_planning(void)
{
    light_state_t s;
    lw_packet_t p, want;
    uint8_t seq = 0;
    light_state_init(&s, &TREE);
    TEST_ASSERT_FALSE(lw_reports(&TREE));
    TEST_ASSERT_NOT_NULL(light_req_check(&(light_req_t){.mode = REQ_WHITE}, &TREE));
    light_req_t r = {.mode = REQ_EFFECT, .effect = 3};
    TEST_ASSERT_TRUE(light_needs_power(&s, &TREE, &r));
    light_plan(&s, &TREE, &r, &seq, 0, &p);
    /* a slider changes only the level, so the effect does not start over */
    r = (light_req_t){.has_brightness = true, .brightness = 255};
    light_plan(&s, &TREE, &r, &seq, 0, &p);
    lw_levels(&want, &TREE, LW_SPEED_UNKNOWN, 100);
    TEST_ASSERT_EQUAL(want.len, p.len);
    TEST_ASSERT_EQUAL_MEMORY(want.data, p.data, p.len);
    r = (light_req_t){.has_speed = true, .speed = 20};
    light_plan(&s, &TREE, &r, &seq, 0, &p);
    lw_levels(&want, &TREE, 20, 100);
    TEST_ASSERT_EQUAL(want.len, p.len);
    TEST_ASSERT_EQUAL_MEMORY(want.data, p.data, p.len);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_aes);
    RUN_TEST(test_every_write_matches_the_original);
    RUN_TEST(test_answers);
    RUN_TEST(test_advertisements);
    RUN_TEST(test_planning);
    return UNITY_END();
}
