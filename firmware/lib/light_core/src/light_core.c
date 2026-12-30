#include "light_core.h"

#include <stdlib.h>
#include <string.h>

#define SETTLE_MARGIN_MS 600
#define KELVIN_TOLERANCE 60
#define SPEED_TOLERANCE 2
#define COLOUR_TOLERANCE 4 /* the lamp rounds hue, saturation and brightness to whole units */

void light_state_init(light_state_t *s, const lw_dev_t *d)
{
    const lw_caps_t c = lw_caps(d);
    memset(s, 0, sizeof(*s));
    s->mode = c.rgb ? LW_MODE_RGB : c.white || c.color_temp ? LW_MODE_WHITE : LW_MODE_DIM;
    s->kelvin = LW_KELVIN_MIN;
    s->brightness = 255;
    s->r = s->g = s->b = 255;
    lw_effect_t first;
    s->effect = lw_effect_next(d, &(int){0}, &first) ? first.id : 0;
    s->effect_speed = 50;
}

uint8_t light_pct(uint8_t brightness)
{
    /* The eye judges ratios, not amounts of light: sent as it is, 50 % looks nearly as bright as 100 % and all the
     * dimming happens at the bottom. Squaring spreads it evenly, close to what the eye does. */
    uint8_t pct = (uint8_t)((brightness * brightness * 100u + 255u * 255u / 2) / (255u * 255u));
    return pct ? pct : 1; /* the lamp's lowest step */
}

/* The other way round, for a level (1-255) that the lamp reports. */
static uint8_t from_level(uint8_t level)
{
    uint32_t want = level * 255u, b = 1;
    while (b < 255 && b * b + b < want) b++; /* nearest square root */
    return (uint8_t)b;
}

uint32_t backoff_ms(uint32_t failures)
{
    if (failures == 0) return 0;
    if (failures > 6) failures = 6;
    return 1000u << (failures - 1); /* 1, 2, 4 ... 32 s */
}

bool light_req_empty(const light_req_t *r)
{
    return !r->has_on && !r->has_brightness && r->mode == REQ_KEEP_MODE && !r->has_speed;
}

static bool is_off(const light_req_t *r) { return r->has_on && !r->on; }

const char *light_req_check(const light_req_t *r, const lw_dev_t *d)
{
    const lw_caps_t c = lw_caps(d);
    if (r->mode == REQ_RGB && !c.rgb) return "this light has no colours";
    if (r->mode == REQ_WHITE && !c.white && !c.color_temp) return "this light has no separate white";
    if (r->mode == REQ_WHITE && r->kelvin && !c.color_temp) return "this light has no colour temperature";
    if (r->mode == REQ_EFFECT && !lw_effect_exists(d, r->effect)) return "this light has no such effect";
    return NULL;
}

void light_req_merge(light_req_t *p, const light_req_t *n)
{
    if (is_off(n) || is_off(p)) {
        /* Off wins over anything before it, and anything after an off starts afresh. */
        *p = *n;
        return;
    }
    if (n->has_on) {
        p->has_on = true;
        p->on = true;
    }
    if (n->has_brightness) {
        p->has_brightness = true;
        p->brightness = n->brightness;
    }
    if (n->mode != REQ_KEEP_MODE) {
        p->mode = n->mode;
        p->r = n->r;
        p->g = n->g;
        p->b = n->b;
        if (n->kelvin) p->kelvin = n->kelvin;
        p->effect = n->effect;
    }
    if (n->has_speed) {
        p->has_speed = true;
        p->speed = n->speed;
    }
    p->has_fade = n->has_fade;
    p->fade = n->fade;
}

static void set_colour(light_state_t *s, uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t max = r > g ? (r > b ? r : b) : (g > b ? g : b);
    if (max == 0) return; /* black carries no colour: keep the last one */
    s->r = (uint8_t)((r * 255 + max / 2) / max);
    s->g = (uint8_t)((g * 255 + max / 2) / max);
    s->b = (uint8_t)((b * 255 + max / 2) / max);
}

/* Anything beyond power: brightness, a colour, an effect or its speed. */
static bool has_content(const light_state_t *s, const light_req_t *r)
{
    return r->mode != REQ_KEEP_MODE || r->has_brightness || (r->has_speed && s->mode == LW_MODE_EFFECT);
}

bool light_needs_power(const light_state_t *s, const lw_dev_t *d, const light_req_t *r)
{
    return !s->on && !is_off(r) && has_content(s, r) && !lw_colour_switches_on(d);
}

void light_plan(light_state_t *s, const lw_dev_t *d, const light_req_t *r, uint8_t *seq, uint32_t now,
                lw_packet_t *out)
{
    uint32_t power_fade = r->has_fade ? r->fade : LW_FADE_DEFAULT_POWER;
    uint32_t fade = r->has_fade ? r->fade : LW_FADE_DEFAULT_LIGHT;
    if (power_fade > LW_FADE_MAX) power_fade = LW_FADE_MAX;
    if (fade > LW_FADE_MAX) fade = LW_FADE_MAX;
    if (!lw_caps(d).fades) {
        power_fade = LW_FADE_DEFAULT_POWER;
        fade = 0;
    }
    uint32_t longest = 0;

    if (is_off(r)) {
        lw_power(out, d, ++*seq, false, power_fade);
        if (r->has_speed) s->effect_speed = r->speed > 100 ? 100 : r->speed; /* for the next effect */
        s->on = false;
        longest = power_fade;
    } else {
        if (r->has_brightness) s->brightness = r->brightness ? r->brightness : 1;
        if (r->has_speed) s->effect_speed = r->speed > 100 ? 100 : r->speed;
        if (r->mode == REQ_RGB) {
            s->mode = LW_MODE_RGB;
            set_colour(s, r->r, r->g, r->b);
        } else if (r->mode == REQ_WHITE) {
            s->mode = LW_MODE_WHITE;
            if (r->kelvin) s->kelvin = r->kelvin;
        } else if (r->mode == REQ_EFFECT) {
            s->mode = LW_MODE_EFFECT;
            s->effect = r->effect;
        }
        s->on = true;

        bool content = has_content(s, r);
        if (!content) {
            lw_power(out, d, ++*seq, true, power_fade);
            longest = power_fade;
        }
        if (content) {
            /* On our lamp this also switches it on when it is off, fading in from black. */
            lw_packet_t *p = out;
            uint8_t pct = light_pct(s->brightness);
            /* Not the whole effect again for every step of a slider: it would start over. */
            if (r->mode == REQ_KEEP_MODE && lw_has_levels(d))
                lw_levels(p, d, r->has_speed ? s->effect_speed : LW_SPEED_UNKNOWN, pct);
            else switch (s->mode) {
            case LW_MODE_WHITE:
                if (lw_caps(d).color_temp)
                    lw_color_temp(p, d, ++*seq, s->kelvin, pct);
                else
                    lw_white(p, d, ++*seq, pct, fade);
                break;
            case LW_MODE_DIM: lw_brightness(p, d, ++*seq, pct); break;
            case LW_MODE_EFFECT: lw_effect(p, d, ++*seq, s->effect, s->effect_speed, pct); break;
            default: lw_rgb(p, d, ++*seq, s->r, s->g, s->b, pct, fade); break;
            }
            if (fade > longest && s->mode != LW_MODE_EFFECT) longest = fade;
        }
    }
    s->known = true;
    s->settling = true;
    s->settle_at = now + longest * 10 + SETTLE_MARGIN_MS;
}

static bool near(int a, int b, int tol) { return abs(a - b) <= tol; }

bool light_report(light_state_t *s, const lw_state_t *rep, uint32_t now)
{
    if (s->settling && !time_reached(now, s->settle_at)) return false;
    s->settling = false;

    light_state_t before = *s;
    s->known = true;
    s->on = rep->on;

    /* While off the lamp may report zeros, which say nothing about what it will come back to. */
    if (rep->mode == LW_MODE_RGB) {
        int pct = light_pct(s->brightness);
        bool same = s->mode == LW_MODE_RGB && near(rep->r, s->r * pct / 100, COLOUR_TOLERANCE) &&
                    near(rep->g, s->g * pct / 100, COLOUR_TOLERANCE) &&
                    near(rep->b, s->b * pct / 100, COLOUR_TOLERANCE);
        uint8_t max = rep->r > rep->g ? (rep->r > rep->b ? rep->r : rep->b) : (rep->g > rep->b ? rep->g : rep->b);
        if (!same && max > 0) {
            s->mode = LW_MODE_RGB;
            s->brightness = from_level(max);
            set_colour(s, rep->r, rep->g, rep->b);
        }
    } else if (rep->mode == LW_MODE_WHITE || rep->mode == LW_MODE_DIM) {
        if (rep->white > 0) {
            if (s->mode != rep->mode || !near(rep->white, light_pct(s->brightness) * 255 / 100, COLOUR_TOLERANCE))
                s->brightness = from_level(rep->white);
            s->mode = rep->mode;
            if (rep->kelvin && abs(rep->kelvin - s->kelvin) > KELVIN_TOLERANCE) s->kelvin = rep->kelvin;
        }
    } else if (rep->mode == LW_MODE_EFFECT) {
        s->mode = LW_MODE_EFFECT;
        s->effect = rep->effect;
        /* the lamp knows fewer speeds than we do */
        if (rep->speed_pct != LW_SPEED_UNKNOWN && !near(rep->speed_pct, s->effect_speed, SPEED_TOLERANCE))
            s->effect_speed = rep->speed_pct;
    }
    return before.known != s->known || before.on != s->on || before.mode != s->mode ||
           before.brightness != s->brightness || before.r != s->r || before.g != s->g || before.b != s->b ||
           before.kelvin != s->kelvin || before.effect != s->effect || before.effect_speed != s->effect_speed;
}
