#include <string.h>
#include <unity.h>

#include "net_util.h"

void setUp(void) {}
void tearDown(void) {}

static const uint8_t IP[4] = {192, 168, 4, 1};
/* query for a.bc, type A, class IN */
static const uint8_t Q[] = {0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 'a', 2, 'b', 'c', 0, 0, 1, 0, 1};

static void test_dns_a(void)
{
    uint8_t out[64];
    size_t n = dns_reply(Q, sizeof(Q), IP, out, sizeof(out));
    TEST_ASSERT_EQUAL(sizeof(Q) + 16, n);
    TEST_ASSERT_EQUAL_HEX8(0x12, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x85, out[2]);
    TEST_ASSERT_EQUAL(1, out[7]);
    TEST_ASSERT_EQUAL_MEMORY(IP, out + n - 4, 4);
}

static void test_dns_other_and_bad(void)
{
    uint8_t out[64], q[sizeof(Q)];
    memcpy(q, Q, sizeof(Q));
    q[19] = 28; /* AAAA: empty answer, so clients fall back to A at once */
    TEST_ASSERT_EQUAL(sizeof(Q), dns_reply(q, sizeof(q), IP, out, sizeof(out)));
    TEST_ASSERT_EQUAL(0, out[7]);
    for (size_t n = 0; n < sizeof(Q); n++) TEST_ASSERT_EQUAL(0, dns_reply(Q, n, IP, out, sizeof(out)));
    TEST_ASSERT_EQUAL(0, dns_reply(Q, sizeof(Q), IP, out, 30));
    memcpy(q, Q, sizeof(Q));
    q[2] = 0x81; /* a response, not a query */
    TEST_ASSERT_EQUAL(0, dns_reply(q, sizeof(q), IP, out, sizeof(out)));
    q[2] = 1;
    q[12] = 0xC0;
    TEST_ASSERT_EQUAL(0, dns_reply(q, sizeof(q), IP, out, sizeof(out)));
}

static void test_host(void)
{
    const char *h = "ble-dumblight-bridge-a1b2c3";
    TEST_ASSERT_TRUE(host_is_ours("192.168.4.1", h));
    TEST_ASSERT_TRUE(host_is_ours("10.0.0.7:80", h));
    TEST_ASSERT_TRUE(host_is_ours("BLE-Dumblight-Bridge-a1b2c3.local", h));
    TEST_ASSERT_TRUE(host_is_ours("ble-dumblight-bridge-a1b2c3:80", h));
    TEST_ASSERT_FALSE(host_is_ours("evil.example", h));
    TEST_ASSERT_FALSE(host_is_ours("ble-dumblight-bridge-a1b2c3x.local", h));
    TEST_ASSERT_FALSE(host_is_ours("1.2.3.4.evil.example", h));
    TEST_ASSERT_FALSE(host_is_ours("1.2.3", h));
    TEST_ASSERT_FALSE(host_is_ours("1.2.3.256", h));
    TEST_ASSERT_FALSE(host_is_ours("", h));
    TEST_ASSERT_FALSE(host_is_ours("", ""));
}

static void test_origin(void)
{
    TEST_ASSERT_TRUE(origin_matches("http://192.168.4.1", "192.168.4.1"));
    TEST_ASSERT_FALSE(origin_matches("http://evil.example", "192.168.4.1"));
    TEST_ASSERT_FALSE(origin_matches("null", "192.168.4.1"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_dns_a);
    RUN_TEST(test_dns_other_and_bad);
    RUN_TEST(test_host);
    RUN_TEST(test_origin);
    return UNITY_END();
}
