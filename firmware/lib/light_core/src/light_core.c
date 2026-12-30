#include "light_core.h"

#include <stdlib.h>
#include <string.h>

#define SETTLE_MARGIN_MS 600
#define COLOUR_TOLERANCE 4 /* the lamp rounds hue, saturation and brightness to whole units */

void light_state_init(light_state_t *s)
{
    memset(s, 0, sizeof(*s));
    s->mode = LW_MODE_RGB;
    s->brightness = 255;
    s->r = s->g = s->b = 255;
    s->effect = LW_EFFECT_FIRST;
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

void light_plan(light_state_t *s, const light_req_t *r, uint8_t *seq, uint32_t now, lw_packet_t *out)
{
    uint32_t power_fade = r->has_fade ? r->fade : LW_FADE_DEFAULT_POWER;
    uint32_t fade = r->has_fade ? r->fade : LW_FADE_DEFAULT_LIGHT;
    if (power_fade > LW_FADE_MAX) power_fade = LW_FADE_MAX;
    if (fade > LW_FADE_MAX) fade = LW_FADE_MAX;
    uint32_t longest = 0;

    if (is_off(r)) {
        lw_build_power(out, ++*seq, false, power_fade);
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
        } else if (r->mode == REQ_EFFECT) {
            s->mode = LW_MODE_EFFECT;
            s->effect = r->effect;
        }
        s->on = true;

        bool content = r->mode != REQ_KEEP_MODE || r->has_brightness ||
                       (r->has_speed && s->mode == LW_MODE_EFFECT);
        if (!content) {
            lw_build_power(out, ++*seq, true, power_fade);
            longest = power_fade;
        }
        if (content) {
            /* This also switches the lamp on when it is off, fading in from black. */
            lw_packet_t *p = out;
            uint8_t pct = light_pct(s->brightness);
            switch (s->mode) {
            case LW_MODE_WHITE: lw_build_white(p, ++*seq, pct, fade); break;
            case LW_MODE_EFFECT: lw_build_effect(p, ++*seq, s->effect, s->effect_speed, pct); break;
            default: lw_build_rgb(p, ++*seq, s->r, s->g, s->b, pct, fade); break;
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
    } else if (rep->mode == LW_MODE_WHITE) {
        if (rep->white > 0) {
            if (s->mode != LW_MODE_WHITE || !near(rep->white, light_pct(s->brightness) * 255 / 100, COLOUR_TOLERANCE))
                s->brightness = from_level(rep->white);
            s->mode = LW_MODE_WHITE;
        }
    } else if (rep->mode == LW_MODE_EFFECT) {
        s->mode = LW_MODE_EFFECT;
        s->effect = rep->effect;
        if (rep->speed_raw != lw_speed_to_raw(s->effect_speed)) s->effect_speed = lw_speed_from_raw(rep->speed_raw);
    }
    return before.known != s->known || before.on != s->on || before.mode != s->mode ||
           before.brightness != s->brightness || before.r != s->r || before.g != s->g || before.b != s->b ||
           before.effect != s->effect || before.effect_speed != s->effect_speed;
}
