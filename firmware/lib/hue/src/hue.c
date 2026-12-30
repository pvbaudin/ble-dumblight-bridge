#include "hue.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define UUID "2f402f80-da50-11e1-9b23-"

/* ------------------------------------------------------------------ routes */

static bool parse_number(const char *s, size_t n, uint32_t *out)
{
    uint32_t v = 0;
    if (n < 1 || n > 9) return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return true;
}

hue_route_t hue_route(hue_method_t m, const char *path, uint32_t *number)
{
    *number = 0;
    if (path[0] == '\0' || strcmp(path, "/") == 0)
        return m == HUE_M_POST ? HUE_PAIR : m == HUE_M_GET ? HUE_NO_USER : HUE_NONE;
    if (m != HUE_M_GET && m != HUE_M_PUT) return HUE_NONE;
    if (m == HUE_M_GET && strcmp(path, "/config") == 0) return HUE_CONFIG;
    const char *rest = path + 1 + strcspn(path + 1, "/");
    if (path[0] != '/' || rest == path + 1) return HUE_NONE;
    if (*rest == '\0' || strcmp(rest, "/") == 0)
        return m == HUE_M_GET && rest - path == sizeof(HUE_USER) && strncmp(path + 1, HUE_USER, sizeof(HUE_USER) - 1) == 0
                   ? HUE_ALL
                   : HUE_NONE;
    if (m == HUE_M_GET) {
        if (strcmp(rest, "/lights") == 0 || strcmp(rest, "/lights/") == 0) return HUE_LIGHTS;
        if (strcmp(rest, "/config") == 0) return HUE_CONFIG;
        if (strcmp(rest, "/groups") == 0) return HUE_GROUPS;
    }
    if (strncmp(rest, "/lights/", 8) != 0) return HUE_NONE;
    rest += 8;
    size_t n = strcspn(rest, "/");
    if (!parse_number(rest, n, number)) return HUE_NONE;
    if (m == HUE_M_GET && rest[n] == '\0') return HUE_LIGHT;
    if (m == HUE_M_PUT && strcmp(rest + n, "/state") == 0) return HUE_SET;
    return HUE_NONE;
}

uint32_t hue_number(const light_view_t *v)
{
    return ((uint32_t)v->addr[3] << 16 | (uint32_t)v->addr[4] << 8 | v->addr[5]) + 1; /* not 0 */
}

const light_view_t *hue_find(const light_view_t *v, int n, uint32_t number)
{
    for (int i = 0; i < n; i++)
        if (hue_number(&v[i]) == number) return &v[i];
    return NULL;
}

/* ------------------------------------------------------------------ colour */

static void from_hs(uint16_t hue, uint8_t sat, uint8_t rgb[3])
{
    const double h = hue / 65536.0 * 6, s = sat / 254.0;
    static const int offset[3] = {5, 3, 1};
    for (int i = 0; i < 3; i++) {
        double k = fmod(offset[i] + h, 6);
        double x = fmax(0, fmin(1, fmin(k, 4 - k)));
        rgb[i] = (uint8_t)lround(255 * (1 - s * x));
    }
}

static void to_hs(int r, int g, int b, int *hue, int *sat)
{
    int max = r > g ? r : g, min = r < g ? r : g;
    if (b > max) max = b;
    if (b < min) min = b;
    *hue = *sat = 0;
    if (max == min) return;
    double d = max - min;
    double h = max == r ? (g - b) / d : max == g ? 2 + (b - r) / d : 4 + (r - g) / d;
    if (h < 0) h += 6;
    *hue = (int)lround(h / 6 * 65536) % 65536;
    *sat = (int)lround(d / max * 254);
}

/* ------------------------------------------------------------------ requests */

static bool get_int(const cJSON *body, const char *key, int max, int *out, bool *bad)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(body, key);
    if (!i) return false;
    if (!cJSON_IsNumber(i) || !(i->valuedouble >= 0 && i->valuedouble <= max)) {
        *bad = true;
        return false;
    }
    *out = (int)i->valuedouble;
    return true;
}

const char *hue_parse_state(const cJSON *body, const lw_dev_t *dev, light_req_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!cJSON_IsObject(body)) return "expected a JSON object";
    const lw_caps_t caps = lw_caps(dev);
    bool bad = false;
    int bri = 0, hue = 0, sat = 254, ct = 0, tt = 0;
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(body, "on");
    if (on && !cJSON_IsBool(on)) return "on must be true or false";
    bool has_bri = get_int(body, "bri", 255, &bri, &bad);
    bool has_hue = get_int(body, "hue", 65535, &hue, &bad);
    bool has_sat = get_int(body, "sat", 255, &sat, &bad);
    bool has_ct = get_int(body, "ct", 1000, &ct, &bad);
    bool has_tt = get_int(body, "transitiontime", 65535, &tt, &bad);
    if (bad) return "value out of range";

    if (has_tt && caps.fades) {
        out->has_fade = true;
        out->fade = tt > 6000 ? 60000 : tt * 10;
    }
    if ((on && !cJSON_IsTrue(on)) || (has_bri && bri == 0)) {
        out->has_on = true; /* and nothing else: a colour would switch the light on again */
        return NULL;
    }
    if (on) out->has_on = out->on = true;
    if (has_bri) {
        out->has_brightness = true;
        out->brightness = bri > 254 ? 255 : lround(bri * 255 / 254.0);
    }
    if ((has_hue || has_sat) && (caps.rgb || (caps.white && sat == 0))) {
        if (sat > 254) sat = 254;
        if (sat == 0 && caps.white) {
            out->mode = REQ_WHITE; /* the light's own white is better than one mixed from colours */
        } else {
            uint8_t c[3];
            from_hs(hue, sat, c);
            out->mode = REQ_RGB;
            out->r = c[0];
            out->g = c[1];
            out->b = c[2];
        }
    } else if (has_ct && ct > 0 && caps.color_temp) {
        long k = lround(1e6 / ct);
        out->mode = REQ_WHITE;
        out->kelvin = k < LW_KELVIN_MIN ? LW_KELVIN_MIN : k > LW_KELVIN_MAX ? LW_KELVIN_MAX : k;
    }
    return NULL;
}

void hue_remember(hue_memo_t memo[MAX_LIGHTS], uint32_t number, const cJSON *body, const light_req_t *req)
{
    if (req->mode != REQ_RGB) return;
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(body, "hue"), *s = cJSON_GetObjectItemCaseSensitive(body, "sat");
    int at = 0;
    while (at < MAX_LIGHTS && memo[at].number != number) at++;
    if (at == MAX_LIGHTS) { /* newest first; the oldest falls out */
        at = 0;
        memmove(memo + 1, memo, (MAX_LIGHTS - 1) * sizeof(*memo));
    }
    int sat = s ? s->valueint : 254;
    memo[at] = (hue_memo_t){.number = number, .r = req->r, .g = req->g, .b = req->b, .hue = h ? h->valueint : 0,
                            .sat = sat > 254 ? 254 : sat};
}

/* ------------------------------------------------------------------ objects */

cJSON *hue_light(const light_view_t *v, const hue_memo_t memo[MAX_LIGHTS])
{
    const lw_caps_t caps = lw_caps(&v->dev);
    const light_state_t *s = &v->state;
    cJSON *o = cJSON_CreateObject(), *st = cJSON_AddObjectToObject(o, "state");
    cJSON_AddBoolToObject(st, "on", s->known && s->on);
    int bri = lround(s->brightness * 254 / 255.0);
    cJSON_AddNumberToObject(st, "bri", bri < 1 ? 1 : bri);
    if (caps.rgb) {
        int hue = 0, sat = 0;
        if (s->mode != LW_MODE_WHITE) {
            to_hs(s->r, s->g, s->b, &hue, &sat);
            for (int i = 0; i < MAX_LIGHTS; i++) {
                const hue_memo_t *m = &memo[i];
                if (m->number != hue_number(v) || m->r != s->r || m->g != s->g || m->b != s->b) continue;
                hue = m->hue;
                sat = m->sat;
            }
        }
        cJSON_AddNumberToObject(st, "hue", hue);
        cJSON_AddNumberToObject(st, "sat", sat);
        cJSON_AddStringToObject(st, "effect", "none");
    }
    if (caps.color_temp) cJSON_AddNumberToObject(st, "ct", lround(1e6 / (s->kelvin ? s->kelvin : LW_KELVIN_MIN)));
    if (caps.rgb || caps.color_temp)
        cJSON_AddStringToObject(st, "colormode",
                                caps.color_temp && (!caps.rgb || s->mode == LW_MODE_WHITE) ? "ct" : "hs");
    cJSON_AddStringToObject(st, "alert", "none");
    cJSON_AddStringToObject(st, "mode", "homeautomation");
    cJSON_AddBoolToObject(st, "reachable", v->connected && s->known);

    const char *type = caps.rgb && caps.color_temp ? "Extended color light"
                       : caps.rgb                  ? "Color light"
                       : caps.color_temp           ? "Color temperature light"
                                                   : "Dimmable light";
    cJSON_AddStringToObject(o, "type", type);
    cJSON_AddStringToObject(o, "name", v->name);
    cJSON_AddStringToObject(o, "modelid", lw_model_name(&v->dev));
    cJSON_AddStringToObject(o, "manufacturername", "BLE Dumblight Bridge");
    char uid[32];
    const uint8_t *a = v->addr;
    snprintf(uid, sizeof(uid), "%02x:%02x:%02x:%02x:%02x:%02x:00:11-0b", a[0], a[1], a[2], a[3], a[4], a[5]);
    cJSON_AddStringToObject(o, "uniqueid", uid);
    cJSON_AddStringToObject(o, "swversion", "1");
    return o;
}

cJSON *hue_lights(const light_view_t *v, int n, const hue_memo_t memo[MAX_LIGHTS])
{
    cJSON *o = cJSON_CreateObject();
    for (int i = 0; i < n; i++) {
        char key[12];
        snprintf(key, sizeof(key), "%u", (unsigned)hue_number(&v[i]));
        cJSON_AddItemToObject(o, key, hue_light(&v[i], memo));
    }
    return o;
}

/* 12 hex digits -> the 16 of a Hue bridge id. */
static void bridge_id(const char *id, char out[17])
{
    snprintf(out, 17, "%.6sFFFE%.6s", id, id + 6);
    for (char *p = out; *p; p++)
        if (*p >= 'a' && *p <= 'f') *p -= 32;
}

cJSON *hue_config(const char *id, const char *ip)
{
    char bid[17], mac[18];
    bridge_id(id, bid);
    snprintf(mac, sizeof(mac), "%.2s:%.2s:%.2s:%.2s:%.2s:%.2s", id, id + 2, id + 4, id + 6, id + 8, id + 10);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", "BLE Dumblight Bridge");
    cJSON_AddStringToObject(o, "bridgeid", bid);
    cJSON_AddStringToObject(o, "mac", mac);
    cJSON_AddStringToObject(o, "modelid", "BSB002");
    cJSON_AddStringToObject(o, "swversion", "01003542");
    cJSON_AddStringToObject(o, "apiversion", "1.17.0");
    cJSON_AddStringToObject(o, "ipaddress", ip);
    cJSON_AddBoolToObject(o, "linkbutton", true);
    cJSON *user = cJSON_AddObjectToObject(cJSON_AddObjectToObject(o, "whitelist"), HUE_USER);
    cJSON_AddStringToObject(user, "name", "BLE Dumblight Bridge");
    return o;
}

static cJSON *in_list(const char *key, cJSON *item)
{
    cJSON *a = cJSON_CreateArray(), *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, key, item);
    cJSON_AddItemToArray(a, o);
    return a;
}

cJSON *hue_paired(void)
{
    cJSON *u = cJSON_CreateObject();
    cJSON_AddStringToObject(u, "username", HUE_USER);
    return in_list("success", u);
}

cJSON *hue_error(int type, const char *address, const char *description)
{
    cJSON *e = cJSON_CreateObject();
    cJSON_AddNumberToObject(e, "type", type);
    cJSON_AddStringToObject(e, "address", address);
    cJSON_AddStringToObject(e, "description", description);
    return in_list("error", e);
}

cJSON *hue_success(uint32_t number, const cJSON *body)
{
    static const char *const keys[] = {"on", "bri", "hue", "sat", "ct", "transitiontime"};
    cJSON *a = cJSON_CreateArray();
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(body, keys[i]);
        if (!v) continue;
        char path[48];
        snprintf(path, sizeof(path), "/lights/%u/state/%s", (unsigned)number, keys[i]);
        cJSON *o = cJSON_CreateObject(), *s = cJSON_AddObjectToObject(o, "success");
        cJSON_AddItemToObject(s, path, cJSON_Duplicate(v, true));
        cJSON_AddItemToArray(a, o);
    }
    return a;
}

/* ------------------------------------------------------------------ discovery */

static size_t fits(int n, size_t cap) { return n > 0 && (size_t)n < cap ? (size_t)n : 0; }

size_t hue_description(const char *id, const char *ip, char *out, size_t cap)
{
    char bid[17];
    bridge_id(id, bid);
    return fits(snprintf(out, cap,
                         "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                         "<root xmlns=\"urn:schemas-upnp-org:device-1-0\">\n"
                         "<specVersion><major>1</major><minor>0</minor></specVersion>\n"
                         "<URLBase>http://%s:80/</URLBase>\n"
                         "<device>\n"
                         "<deviceType>urn:schemas-upnp-org:device:Basic:1</deviceType>\n"
                         "<friendlyName>BLE Dumblight Bridge (%s)</friendlyName>\n"
                         "<manufacturer>Royal Philips Electronics</manufacturer>\n"
                         "<manufacturerURL>http://www.philips.com</manufacturerURL>\n"
                         "<modelDescription>Philips hue Personal Wireless Lighting</modelDescription>\n"
                         "<modelName>Philips hue bridge 2015</modelName>\n"
                         "<modelNumber>BSB002</modelNumber>\n"
                         "<modelURL>http://www.meethue.com</modelURL>\n"
                         "<serialNumber>%s</serialNumber>\n"
                         "<UDN>uuid:" UUID "%s</UDN>\n"
                         "</device>\n"
                         "</root>\n",
                         ip, ip, bid, id),
                cap);
}

static bool contains(const char *text, size_t len, const char *what)
{
    size_t n = strlen(what);
    for (size_t i = 0; i + n <= len; i++)
        if (strncasecmp(text + i, what, n) == 0) return true;
    return false;
}

size_t hue_ssdp_reply(const char *q, size_t len, const char *id, const char *ip, char *out, size_t cap)
{
    static const char basic[] = "urn:schemas-upnp-org:device:basic:1";
    if (len < 8 || memcmp(q, "M-SEARCH", 8) != 0) return 0;
    bool root = contains(q, len, "upnp:rootdevice") || contains(q, len, "ssdp:all");
    if (!root && !contains(q, len, basic)) return 0;
    char bid[17];
    bridge_id(id, bid);
    return fits(snprintf(out, cap,
                         "HTTP/1.1 200 OK\r\n"
                         "CACHE-CONTROL: max-age=60\r\n"
                         "EXT:\r\n"
                         "LOCATION: http://%s:80/description.xml\r\n"
                         "SERVER: FreeRTOS/6.0.5, UPnP/1.0, IpBridge/1.16.0\r\n"
                         "hue-bridgeid: %s\r\n"
                         "ST: %s\r\n"
                         "USN: uuid:" UUID "%s%s\r\n"
                         "\r\n",
                         ip, bid, root ? "upnp:rootdevice" : basic, id, root ? "::upnp:rootdevice" : ""),
                cap);
}
