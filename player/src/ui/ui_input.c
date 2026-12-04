/* ui_input.c - TEE Media Player PS3: the key presses of a frame (mp_input_repeat, named in mp_plat.h). The platform
   reports edges (down / up) of the pad's keys and the left stick's position; the UI wants presses. A held direction
   (or L1 / R1, which page) repeats: the first repeat 400 ms after the press, then every 80 ms, faster the longer it is
   held (from the fifth repeat on the interval shrinks by 4 ms a repeat down to 40 ms, reached about 1.3 s after the
   press). Only the key pressed last repeats. The stick acts as a direction key of its own once pushed past 0.6 along
   its main axis (let go below 0.4), with the same repeats. At most two repeats a key a frame: a stalled frame does not
   turn into a jump. */
#include <math.h>
#include <string.h>

#include "ui.h"

#define FIRST_US   400000
#define REPEAT_US  80000
#define FAST_US    40000
#define STEP_US    4000
#define SLOW_COUNT 4                      /* repeats at 80 ms before they speed up */
#define STICK_ON   0.6f
#define STICK_OFF  0.4f

typedef struct {
	int key;                              /* the key repeating (-1 none) */
	int64_t next;                         /* when it repeats next */
	int count;                            /* repeats so far */
} rep_t;

static struct {
	int held[MP_KEY_COUNT];
	rep_t keys;                           /* the pad's key pressed last */
	rep_t stick;                          /* the stick's direction */
} I = { { 0 }, { -1, 0, 0 }, { -1, 0, 0 } };

static int repeatable(int k)
{
	return k == MP_KEY_UP || k == MP_KEY_DOWN || k == MP_KEY_LEFT || k == MP_KEY_RIGHT || k == MP_KEY_L1 ||
	       k == MP_KEY_R1;
}

static int64_t interval(int count)
{
	const int64_t i = REPEAT_US - (int64_t)(count > SLOW_COUNT ? count - SLOW_COUNT : 0) * STEP_US;

	return i < FAST_US ? FAST_US : i;
}

static int put(ui_key *out, int n, int max, int key, int repeat)
{
	if (n < max) {
		out[n].key = key;
		out[n].repeat = repeat;
		n++;
	}
	return n;
}

static int repeats(rep_t *r, int64_t now, ui_key *out, int n, int max)
{
	int k;

	if (r->key < 0)
		return n;
	for (k = 0; k < 2 && now >= r->next; k++) {
		n = put(out, n, max, r->key, 1);
		r->count++;
		r->next += interval(r->count);
	}
	if (now >= r->next)                   /* (fell behind: start the rhythm again from now) */
		r->next = now + interval(r->count);
	return n;
}

/* the stick's direction: the main axis past STICK_ON; the current one holds until below STICK_OFF */
static int stick_dir(float x, float y, int cur)
{
	const float ax = fabsf(x), ay = fabsf(y);

	if (cur == MP_KEY_LEFT || cur == MP_KEY_RIGHT) {
		if (ax >= STICK_OFF && ax >= ay * 0.8f && (cur == MP_KEY_RIGHT) == (x > 0.0f))
			return cur;
	} else if (cur == MP_KEY_UP || cur == MP_KEY_DOWN) {
		if (ay >= STICK_OFF && ay >= ax * 0.8f && (cur == MP_KEY_DOWN) == (y > 0.0f))
			return cur;
	}
	if (ax >= STICK_ON && ax >= ay)
		return x > 0.0f ? MP_KEY_RIGHT : MP_KEY_LEFT;
	if (ay >= STICK_ON)
		return y > 0.0f ? MP_KEY_DOWN : MP_KEY_UP;
	return -1;
}

int mp_input_repeat(const mp_input_event *ev, int nev, float sx, float sy, int64_t now, ui_key *out, int max)
{
	int n = 0, i, d;

	for (i = 0; i < nev; i++) {
		const int k = ev[i].key;

		if (k < 0 || k >= MP_KEY_COUNT)
			continue;
		if (ev[i].down) {
			if (I.held[k] && repeatable(k))
				continue;                 /* (a second down without an up) */
			I.held[k] = 1;
			n = put(out, n, max, k, 0);
			if (repeatable(k)) {
				I.keys.key = k;
				I.keys.next = (ev[i].time_us > 0 && ev[i].time_us <= now ? ev[i].time_us : now) + FIRST_US;
				I.keys.count = 0;
			}
		} else {
			I.held[k] = 0;
			if (I.keys.key == k)
				I.keys.key = -1;
		}
	}
	n = repeats(&I.keys, now, out, n, max);
	d = stick_dir(sx, sy, I.stick.key);
	if (d != I.stick.key) {
		I.stick.key = d;
		I.stick.count = 0;
		I.stick.next = now + FIRST_US;
		if (d >= 0)
			n = put(out, n, max, d, 0);
	} else
		n = repeats(&I.stick, now, out, n, max);
	return n;
}

void mp_input_repeat_reset(void)
{
	/* (held keys stay held - their up must still be seen - but none repeats until it is pressed again) */
	I.keys.key = -1;
}
