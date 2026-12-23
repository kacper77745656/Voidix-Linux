/* vcomp's input.c with a made-up libinput in front of the real one: a pinch on the touchpad arrives as begin, moves and end, with its numbers, and
   other gestures go nowhere. Build and run:
   cc -Idesktop/vcomp tests/vcomp-headless/pinch-input.c -linput -o pinch-input && ./pinch-input */
#include "../../desktop/vcomp/input.c"
#include <assert.h>

struct libinput_event { enum libinput_event_type type; int fingers, cancelled; double dx, dy, scale, angle; };
struct libinput_event_gesture { struct libinput_event e; };
struct libinput_event_pointer { int unused; };
struct libinput_event_keyboard { int unused; };

static struct libinput_event script[] = {
	{ LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN, 3, 0, 0, 0, 0, 0 }, { LIBINPUT_EVENT_GESTURE_SWIPE_END, 3, 0, 0, 0, 0, 0 },
	{ LIBINPUT_EVENT_GESTURE_HOLD_BEGIN, 2, 0, 0, 0, 0, 0 }, { LIBINPUT_EVENT_GESTURE_HOLD_END, 2, 1, 0, 0, 0, 0 },
	{ LIBINPUT_EVENT_GESTURE_PINCH_BEGIN, 2, 0, 0, 0, 1, 0 },
	{ LIBINPUT_EVENT_GESTURE_PINCH_UPDATE, 2, 0, 1.5, -2, 1.25, 3 }, { LIBINPUT_EVENT_GESTURE_PINCH_UPDATE, 2, 0, 0, 0, 0.5, -4 },
	{ LIBINPUT_EVENT_GESTURE_PINCH_END, 2, 1, 0, 0, 0.5, 0 },
};
static unsigned at;
static char seen[400];

int libinput_dispatch(struct libinput *l) { (void)l; return 0; }
struct libinput_event *libinput_get_event(struct libinput *l) { (void)l; return at < sizeof script / sizeof *script ? &script[at++] : NULL; }
enum libinput_event_type libinput_event_get_type(struct libinput_event *e) { return e->type; }
void libinput_event_destroy(struct libinput_event *e) { (void)e; }
struct libinput_event_gesture *libinput_event_get_gesture_event(struct libinput_event *e) { return (void *)e; }
int libinput_event_gesture_get_finger_count(struct libinput_event_gesture *g) { return g->e.fingers; }
int libinput_event_gesture_get_cancelled(struct libinput_event_gesture *g) { return g->e.cancelled; }
double libinput_event_gesture_get_dx(struct libinput_event_gesture *g) { return g->e.dx; }
double libinput_event_gesture_get_dy(struct libinput_event_gesture *g) { return g->e.dy; }
double libinput_event_gesture_get_scale(struct libinput_event_gesture *g) { return g->e.scale; }
double libinput_event_gesture_get_angle_delta(struct libinput_event_gesture *g) { return g->e.angle; }

static void begin(void *c, int fingers) { (void)c; sprintf(seen + strlen(seen), "begin %d; ", fingers); }
static void move(void *c, double dx, double dy, double k, double a) { (void)c; sprintf(seen + strlen(seen), "%g %g %g %g; ", dx, dy, k, a); }
static void end(void *c, int cancelled) { (void)c; sprintf(seen + strlen(seen), "end %d; ", cancelled); }

int main(void)
{
	struct input in = { .h = { .pinch_begin = begin, .pinch = move, .pinch_end = end } };
	input_dispatch(&in);
	if (strcmp(seen, "begin 2; 1.5 -2 1.25 3; 0 0 0.5 -4; end 1; ")) { printf("got: %s\n", seen); return 1; }
	at = 0;
	in.h = (struct input_handlers){ 0 };                     /* nobody listens: nothing happens */
	input_dispatch(&in);
	puts("A pinch from the touchpad arrives whole, other gestures stay silent");
	return 0;
}
