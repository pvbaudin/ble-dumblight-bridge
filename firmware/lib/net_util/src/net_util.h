/* Small network helpers without platform dependencies. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Builds the captive portal's answer to a DNS query: every A question resolves to `ip` (network byte order
 * bytes), anything else gets an empty answer. Returns the reply length, or 0 to stay silent. */
size_t dns_reply(const uint8_t *query, size_t len, const uint8_t ip[4], uint8_t *out, size_t cap);

/* Whether a Host header names this device: an IPv4 literal, or `hostname` with any domain. Port allowed. */
bool host_is_ours(const char *host, const char *hostname);
/* Whether an Origin header ("http://host:port") matches the Host header. */
bool origin_matches(const char *origin, const char *host);
