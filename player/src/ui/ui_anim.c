/* ui_anim.c - TEE Media Player PS3: the UI's motion. Everything moves by time (ui_f.now, mp_time_us), never by frames:
   a slower frame shows the same moment later, not a different motion. Tweens ease out with a cubic (ARCHITECTURE.md:
   focus 180 ms, screens 280 ms); the focus scale follows a gently damped spring (a touch of overshoot, settled in
   about 180 ms) integrated in small fixed steps, so that its path does not depend on the frame rate. */
#include <math.h>

#include "ui.h"

float ui_clampf(float v, float lo, float hi)
{
	return v != v ? lo : (v < lo ? lo : (v > hi ? hi : v));   /* (NaN -> lo) */
}

float ui_lerp(float a, float b, float t)
{
	return a + (b - a) * t;
}

float ui_ease_out_cubic(float t)
{
	t = 1.0f - ui_clampf(t, 0.0f, 1.0f);
	return 1.0f - t * t * t;
}

float ui_ease_in_out_cubic(float t)
{
	t = ui_clampf(t, 0.0f, 1.0f);
	if (t < 0.5f)
		return 4.0f * t * t * t;
	t = -2.0f * t + 2.0f;
	return 1.0f - t * t * t * 0.5f;
}

float ui_smoothstep(float e0, float e1, float x)
{
	float t;

	if (e1 == e0)
		return x < e0 ? 0.0f : 1.0f;
	t = ui_clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

float ui_phase(int64_t t0, int64_t dur)
{
	if (dur <= 0)
		return 1.0f;
	return ui_clampf((float)(ui_f.now - t0) / (float)dur, 0.0f, 1.0f);
}

/* ---- tweens ------------------------------------------------------------------------------------------------------ */
void ui_tween_set(ui_tween *tw, float v)
{
	tw->from = tw->to = v;
	tw->t0 = ui_f.now;
	tw->dur = 0;
}

float ui_tween_get(const ui_tween *tw)
{
	if (tw->dur <= 0 || ui_f.now >= tw->t0 + tw->dur)
		return tw->to;
	return ui_lerp(tw->from, tw->to, ui_ease_out_cubic((float)(ui_f.now - tw->t0) / (float)tw->dur));
}

void ui_tween_to(ui_tween *tw, float to, int64_t dur)
{
	if (tw->to == to)
		return;
	tw->from = ui_tween_get(tw);
	tw->to = to;
	tw->t0 = ui_f.now;
	tw->dur = dur;
}

int ui_tween_busy(const ui_tween *tw)
{
	return tw->dur > 0 && ui_f.now < tw->t0 + tw->dur;
}

/* ---- the spring -------------------------------------------------------------------------------------------------- */
#define SPRING_STEP (1.0f / 480.0f)        /* the integration step: the same path at any frame rate */

void ui_spring_set(ui_spring *s, float x)
{
	s->x = x;
	s->v = 0.0f;
}

void ui_spring_step(ui_spring *s, float target, float dt)
{
	const float w = UI_SPRING_OMEGA, k = w * w, c = 2.0f * UI_SPRING_ZETA * w;
	int n;

	dt = ui_clampf(dt, 0.0f, 0.1f);
	for (n = (int)ceilf(dt / SPRING_STEP); n > 0 && dt > 0.0f; n--) {
		const float h = dt < SPRING_STEP ? dt : SPRING_STEP;
		const float a = -k * (s->x - target) - c * s->v;

		s->v += a * h;                    /* semi-implicit Euler: stable for these constants */
		s->x += s->v * h;
		dt -= h;
	}
	if (fabsf(s->x - target) < 1e-4f && fabsf(s->v) < 1e-3f) {
		s->x = target;
		s->v = 0.0f;
	}
}

int ui_spring_busy(const ui_spring *s, float target)
{
	return s->x != target || s->v != 0.0f;
}
