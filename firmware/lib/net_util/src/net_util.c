#include "net_util.h"

#include <string.h>
#include <strings.h>

size_t dns_reply(const uint8_t *q, size_t len, const uint8_t ip[4], uint8_t *out, size_t cap)
{
    if (len < 12 || (q[2] & 0xF8) != 0 || q[4] != 0 || q[5] != 1) return 0; /* standard query, one question */
    size_t i = 12;
    while (i < len && q[i] != 0) {
        if (q[i] > 63) return 0; /* no compression in a question */
        i += q[i] + 1;
    }
    size_t end = i + 5; /* root label, type, class */
    if (end > len) return 0;
    bool a = q[i + 1] == 0 && q[i + 2] == 1 && q[i + 3] == 0 && q[i + 4] == 1;
    size_t total = end + (a ? 16 : 0);
    if (total > cap) return 0;
    memcpy(out, q, end);
    out[2] = 0x84 | (q[2] & 0x01); /* response, authoritative */
    out[3] = 0;
    memset(out + 6, 0, 6);
    if (a) {
        const uint8_t rr[12] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 10 /* TTL */, 0, 4};
        out[7] = 1;
        memcpy(out + end, rr, sizeof(rr));
        memcpy(out + end + 12, ip, 4);
    }
    return total;
}

static bool is_ipv4(const char *s, size_t n)
{
    int dots = 0, digits = 0, val = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '.') {
            if (digits == 0 || ++dots > 3) return false;
            digits = val = 0;
        } else if (s[i] >= '0' && s[i] <= '9') {
            val = val * 10 + (s[i] - '0');
            if (++digits > 3 || val > 255) return false;
        } else {
            return false;
        }
    }
    return dots == 3 && digits > 0;
}

bool host_is_ours(const char *host, const char *hostname)
{
    size_t n = strcspn(host, ":");
    if (is_ipv4(host, n)) return true;
    size_t h = strlen(hostname);
    return h > 0 && n >= h && strncasecmp(host, hostname, h) == 0 && (n == h || host[h] == '.');
}

bool origin_matches(const char *origin, const char *host)
{
    const char *p = strstr(origin, "://");
    return p && strcasecmp(p + 3, host) == 0;
}
