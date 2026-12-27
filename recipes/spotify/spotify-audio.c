/* Private playback ABI for the packaged Linux client. The client loads
   libpulse.so.0 at runtime. Control operations complete inline under its
   mainloop lock. Playback uses the native 32-bit vaudio ALSA PCM;
   a band-limited converter handles rates other than 48 kHz. */
#include <alsa/asoundlib.h>
#include <pthread.h>
#include <stdint.h>
#include <math.h>
#include <limits.h>
#include <sys/time.h>

typedef struct { int format; uint32_t rate; uint8_t channels; } Spec;
typedef struct { uint8_t channels; uint32_t value[32]; } Volume;
typedef struct {
	struct timeval stamp;
	int synced;
	uint64_t sink_us, source_us, transport_us;
	int playing, bad_write;
	int64_t written;
	int bad_read;
	int64_t read;
	uint64_t sink_latency, source_latency;
	int64_t since_underrun;
} Timing;
typedef struct {
	uint32_t index;
	const char *name;
	uint32_t owner, client, sink;
	Spec spec;
	struct { uint8_t channels; int position[32]; } map;
	Volume volume;
	uint64_t buffer_us, sink_us;
	const char *resampler, *driver;
	int mute;
	void *props;
	int corked, has_volume, writable;
	void *format;
} Input;
typedef struct {
	pthread_mutex_t mutex;
	pthread_cond_t changed;
	int signalled;
} Loop;
typedef void (*Notify)(void *, void *);
typedef void (*Success)(void *, int, void *);
#define OUTPUT_RATE 48000
#define FILTER_TAPS 96
#define MAX_FILTER_PHASES 1024
#define INPUT_BLOCK 1024

typedef double pair[[gnu::vector_size(16)]];    /* left and right */
_Static_assert(FILTER_TAPS % 4 == 0, "the filter goes in steps of four");

struct converter {
	double *coeff;
	pair history[2 * FILTER_TAPS];     /* each sample twice, so that the last FILTER_TAPS are always in one piece */
	unsigned next, phase, phases;
	int started;
};

typedef struct Stream Stream;
typedef struct {
	Loop *loop;
	int state;
	Notify notify;
	void *user;
	Stream *streams;
	uint32_t next;
} Context;
struct Stream {
	Context *ctx;
	Stream *next;
	Input info;
	Timing timing;
	int state, frame;
	Notify notify, started, underflow;
	void *user, *start_user, *under_user;
	snd_pcm_t *pcm;
	pthread_t writer;
	pthread_mutex_t lock;
	pthread_cond_t data;
	uint8_t *queue;
	size_t target, capacity, head, used;
	int stop, failed, running, underrun, flushing;
	struct converter converter;
};

Loop *pa_threaded_mainloop_new(void)
{
	Loop *l = calloc(1, sizeof *l);
	if (!l) return NULL;
	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&l->mutex, &attr);
	pthread_mutexattr_destroy(&attr);
	pthread_cond_init(&l->changed, NULL);
	return l;
}
void pa_threaded_mainloop_free(Loop *l)
{
	pthread_cond_destroy(&l->changed);
	pthread_mutex_destroy(&l->mutex);
	free(l);
}
int pa_threaded_mainloop_start(Loop *l) { return 0; }
void pa_threaded_mainloop_stop(Loop *l) {}
Loop *pa_threaded_mainloop_get_api(Loop *l) { return l; }
void pa_threaded_mainloop_lock(Loop *l) { pthread_mutex_lock(&l->mutex); }
void pa_threaded_mainloop_unlock(Loop *l) { pthread_mutex_unlock(&l->mutex); }
void pa_threaded_mainloop_signal(Loop *l, int accept)
{
	l->signalled = 1;
	pthread_cond_broadcast(&l->changed);
}
void pa_threaded_mainloop_wait(Loop *l)
{
	while (!l->signalled) pthread_cond_wait(&l->changed, &l->mutex);
	l->signalled = 0;
}
void *pa_proplist_new(void) { return calloc(1, 1); }
int pa_proplist_sets(void *p, const char *key, const char *value) { return 0; }
void pa_proplist_free(void *p) { free(p); }

static int done;
static void *complete(void *object, Success cb, void *user, int ok)
{
	if (cb) cb(object, ok, user);
	return &done;
}
int pa_operation_get_state(void *op) { return 1; } /* PA_OPERATION_DONE */
void pa_operation_unref(void *op) {}
Context *pa_context_new(Loop *loop, const char *name)
{
	Context *c = calloc(1, sizeof *c);
	if (c) c->loop = loop;
	return c;
}
void pa_context_set_state_callback(Context *c, Notify cb, void *u) { c->notify = cb; c->user = u; }
int pa_context_get_state(Context *c) { return c->state; }
int pa_context_connect(Context *c, const char *server, int flags, void *api)
{
	c->state = 4; /* PA_CONTEXT_READY */
	if (c->notify) c->notify(c, c->user);
	return 0;
}
void pa_context_disconnect(Context *c) { c->state = 6; }
void pa_context_unref(Context *c) { free(c); }
int pa_context_errno(Context *c) { return c->state == 4 ? 0 : 11; }
const char *pa_strerror(int error) { return error ? "vaudio unavailable" : "OK"; }
/* No external sink-input controls or remote property store. */
void pa_context_set_subscribe_callback(Context *c, void *cb, void *u) {}
void *pa_context_subscribe(Context *c, int mask, Success cb, void *u) { return complete(c, cb, u, 1); }

Volume *pa_cvolume_set(Volume *v, unsigned n, uint32_t value)
{
	if (!n || n > 32) return NULL;
	v->channels = n;
	for (unsigned i = 0; i < n; i++) v->value[i] = value;
	return v;
}
uint32_t pa_cvolume_avg(const Volume *v)
{
	uint64_t total = 0;
	if (!v->channels || v->channels > 32) return 0;
	for (int i = 0; i < v->channels; i++) total += v->value[i];
	return total / v->channels;
}
static Stream *lookup(Context *c, uint32_t id)
{
	for (Stream *s = c->streams; s; s = s->next)
		if (s->info.index == id) return s;
	return NULL;
}
void *pa_context_get_sink_input_info(Context *c, uint32_t id,
	void (*cb)(Context *, const Input *, int, void *), void *u)
{
	Stream *s = lookup(c, id);
	if (s) cb(c, &s->info, 0, u);
	cb(c, NULL, s ? 1 : -1, u);
	return &done;
}
void *pa_context_set_sink_input_volume(Context *c, uint32_t id, const Volume *v, Success cb, void *u)
{
	Stream *s = lookup(c, id);
	int ok = s && v->channels == s->info.spec.channels;
	if (ok) {
		pthread_mutex_lock(&s->lock);
		s->info.volume = *v;
		pthread_mutex_unlock(&s->lock);
	}
	return complete(c, cb, u, ok);
}

struct timeval *pa_gettimeofday(struct timeval *tv) { gettimeofday(tv, NULL); return tv; }
uint64_t pa_timeval_diff(const struct timeval *a, const struct timeval *b)
{
	return llabs((a->tv_sec - b->tv_sec) * 1000000LL + a->tv_usec - b->tv_usec);
}
enum { S16LE = 3, FLOAT32LE = 5, S32LE = 7 };
static int frame_size(const Spec *p)
{
	if (!p || !p->channels || p->channels > 2 || p->rate < 8000 || p->rate > 192000) return 0;
	if (p->format == S16LE) return 2 * p->channels;
	return (p->format == FLOAT32LE || p->format == S32LE) ? 4 * p->channels : 0;
}
size_t pa_usec_to_bytes(uint64_t us, const Spec *p)
{
	return (us * p->rate / 1000000) * frame_size(p);
}

/* Windowed-sinc interpolation with a bounded half-filter delay. Scaling
   the cutoff for downsampling prevents high-frequency aliasing. The integer
   phase accumulator has no long-run clock drift. 48 kHz bypasses the filter. */
static int converter_init(struct converter *c, unsigned rate)
{
	if (rate == OUTPUT_RATE) return 0;
	unsigned a = OUTPUT_RATE, b = rate;
	while (b) { unsigned r = a % b; a = b; b = r; }
	c->phases = OUTPUT_RATE / a; /* exact fractional phases for common sample rates */
	if (c->phases > MAX_FILTER_PHASES) c->phases = MAX_FILTER_PHASES;
	c->coeff = malloc(sizeof(double) * c->phases * FILTER_TAPS);
	if (!c->coeff) return -1;
	double cutoff = (rate > OUTPUT_RATE ? (double)OUTPUT_RATE / rate : 1.0) * .94;
	for (unsigned phase = 0; phase < c->phases; phase++) {
		double sum = 0;
		double *a = c->coeff + phase * FILTER_TAPS;
		double center = FILTER_TAPS / 2.0 - 1 + (double)phase / c->phases;
		for (unsigned k = 0; k < FILTER_TAPS; k++) {
			double x = k - center;
			double w = .42 + .5 * cos(M_PI * x / (FILTER_TAPS / 2.0)) +
			           .08 * cos(2 * M_PI * x / (FILTER_TAPS / 2.0));
			a[k] = (fabs(x) < 1e-10 ? cutoff : sin(M_PI * cutoff * x) / (M_PI * x)) * w;
			sum += a[k];
		}
		for (unsigned k = 0; k < FILTER_TAPS; k++) a[k] /= sum;
	}
	return 0;
}

static double source_sample(const void *data, int format, size_t i)
{
	if (format == S16LE) return ((const int16_t *)data)[i] / 32768.0;
	if (format == S32LE) return ((const int32_t *)data)[i] / 2147483648.0;
	double x = ((const float *)data)[i];
	return isfinite(x) ? x : 0;
}

static int32_t wide_sample(double x)
{
	if (x >= 1.0) return INT32_MAX;
	if (x <= -1.0) return INT32_MIN;
	long long v = llrint(x * 2147483648.0);
	return v > INT32_MAX ? INT32_MAX : (int32_t)v;
}

static unsigned convert(Stream *s, const void *data, unsigned frames, const double gain[2], int32_t *out)
{
	struct converter *c = &s->converter;
	Spec p = s->info.spec;
	unsigned n = 0;
	for (unsigned i = 0; i < frames; i++) {
		double l = source_sample(data, p.format, i * p.channels);
		double r = p.channels == 2 ? source_sample(data, p.format, i * p.channels + 1) : l;
		if (!c->coeff) {
			out[2 * n] = wide_sample(l * gain[0]);
			out[2 * n + 1] = wide_sample(r * gain[1]);
			n++;
			continue;
		}
		/* Extend the first sample at the left edge to avoid a startup
		   transient on a constant signal. History persists across writes. */
		if (!c->started) {
			for (unsigned k = 0; k < 2 * FILTER_TAPS; k++) c->history[k] = (pair){l, r};
			c->started = 1;
		}
		c->history[c->next] = c->history[c->next + FILTER_TAPS] = (pair){l, r};
		c->next = (c->next + 1) % FILTER_TAPS;
		c->phase += OUTPUT_RATE;
		while (c->phase >= p.rate) {
			c->phase -= p.rate;
			const double *a = c->coeff + (uint64_t)c->phase * c->phases / OUTPUT_RATE * FILTER_TAPS;
			/* Four sums side by side: none has to wait for the one before it. */
			pair s0 = {0}, s1 = {0}, s2 = {0}, s3 = {0};
			const pair *v = &c->history[c->next + FILTER_TAPS - 1];
			for (unsigned k = 0; k < FILTER_TAPS; k += 4, v -= 4) {
				s0 += v[0] * a[k];
				s1 += v[-1] * a[k + 1];
				s2 += v[-2] * a[k + 2];
				s3 += v[-3] * a[k + 3];
			}
			s0 += s1 + (s2 + s3);
			out[2 * n] = wide_sample(s0[0] * gain[0]);
			out[2 * n + 1] = wide_sample(s0[1] * gain[1]);
			n++;
		}
	}
	return n;
}

/* Only the writer touches the PCM and resampler after connection. Its
   larger ALSA buffer bridges scheduling stalls without polling when idle. */
static void *play(void *arg)
{
	Stream *s = arg;
	union { int16_t i16[INPUT_BLOCK * 2]; int32_t i32[INPUT_BLOCK * 2]; float f[INPUT_BLOCK * 2]; } input;
	int32_t output[INPUT_BLOCK * 6 * 2]; /* lowest supported rate: 8 kHz */
	pthread_mutex_lock(&s->lock);
	while (!s->stop) {
		if (s->flushing) {
			snd_pcm_drop(s->pcm);
			s->failed = snd_pcm_prepare(s->pcm) < 0;
			s->converter.started = s->converter.next = s->converter.phase = 0;
			s->flushing = s->running = s->underrun = 0;
			pthread_cond_broadcast(&s->data);
		}
		if (s->info.corked && snd_pcm_state(s->pcm) == SND_PCM_STATE_RUNNING) {
			if (!snd_pcm_pause(s->pcm, 1)) {
				snd_pcm_sframes_t delay = 0;
				if (!snd_pcm_delay(s->pcm, &delay) && delay >= 0)
					s->timing.sink_us = delay * 1000000ULL / OUTPUT_RATE;
				pa_gettimeofday(&s->timing.stamp);
			}
		}
		else if (s->info.corked && snd_pcm_state(s->pcm) == SND_PCM_STATE_XRUN) {
			snd_pcm_drop(s->pcm);
			s->failed = snd_pcm_prepare(s->pcm) < 0;
		}
		else if (!s->info.corked && snd_pcm_state(s->pcm) == SND_PCM_STATE_PAUSED) {
			if (!snd_pcm_pause(s->pcm, 0)) pa_gettimeofday(&s->timing.stamp);
		}
		if (!s->used || s->info.corked || s->failed) {
			/* Short clips may finish before ALSA's usual start threshold. */
			if (!s->used && !s->info.corked && !s->failed && snd_pcm_state(s->pcm) == SND_PCM_STATE_PREPARED) {
				snd_pcm_sframes_t delay = 0;
				if (!snd_pcm_delay(s->pcm, &delay) && delay > 0) snd_pcm_start(s->pcm);
			}
			pthread_cond_wait(&s->data, &s->lock);
			continue;
		}
		size_t n = s->capacity - s->head;
		if (n > s->used) n = s->used;
		if (n > INPUT_BLOCK * (size_t)s->frame) n = INPUT_BLOCK * (size_t)s->frame;
		memcpy(&input, s->queue + s->head, n);
		Spec p = s->info.spec;
		double gain[2];
		for (int i = 0; i < 2; i++) {
			double v = s->info.volume.value[i % p.channels] / 65536.0;
			gain[i] = v >= 1 ? 1 : v * v * v;
		}
		pthread_mutex_unlock(&s->lock);
		unsigned frames = convert(s, &input, n / s->frame, gain, output);
		unsigned consumed = 0;
		int failed = 0, underrun = 0;
		while (consumed < frames) {
			snd_pcm_sframes_t wrote = snd_pcm_writei(s->pcm, output + 2 * consumed, frames - consumed);
			if (wrote > 0) { consumed += (unsigned)wrote; continue; }
			if (wrote == -EINTR) continue;
			if (wrote < 0 && snd_pcm_recover(s->pcm, wrote, 1) == 0) { underrun = 1; continue; }
			failed = 1;
			break;
		}
		snd_pcm_sframes_t delay = 0;
		if (snd_pcm_delay(s->pcm, &delay) < 0 || delay < 0) delay = 0;
		pthread_mutex_lock(&s->lock);
		if (s->flushing) continue;
		if (failed) { s->failed = s->underrun = 1; continue; }
		s->underrun |= underrun;
		s->head = (s->head + n) % s->capacity;
		s->used -= n;
		s->timing.read += n;
		if (underrun) s->timing.since_underrun = 0;
		s->timing.since_underrun += n;
		s->timing.sink_us = delay * 1000000ULL / OUTPUT_RATE;
		pa_gettimeofday(&s->timing.stamp);
	}
	pthread_mutex_unlock(&s->lock);
	return NULL;
}

Stream *pa_stream_new(Context *c, const char *name, const Spec *spec, const void *map)
{
	if (!frame_size(spec)) return NULL;
	Stream *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	pthread_mutex_init(&s->lock, NULL);
	pthread_cond_init(&s->data, NULL);
	s->ctx = c;
	s->frame = frame_size(spec);
	s->info = (Input){ .index = ++c->next, .spec = *spec, .name = "Spotify", .driver = "vaudio",
	                   .has_volume = 1, .writable = 1 };
	s->info.map.channels = spec->channels;
	if (spec->channels == 2) { s->info.map.position[0] = 1; s->info.map.position[1] = 2; }
	pa_cvolume_set(&s->info.volume, spec->channels, 65536);
	s->next = c->streams;
	c->streams = s;
	return s;
}
Stream *pa_stream_new_with_proplist(Context *c, const char *name, const Spec *p, const void *map, void *props)
{
	return pa_stream_new(c, name, p, map);
}
void pa_stream_set_state_callback(Stream *s, Notify cb, void *u) { s->notify = cb; s->user = u; }
void pa_stream_set_started_callback(Stream *s, Notify cb, void *u) { s->started = cb; s->start_user = u; }
void pa_stream_set_underflow_callback(Stream *s, Notify cb, void *u) { s->underflow = cb; s->under_user = u; }
int pa_stream_get_state(Stream *s) { return s->state; }
uint32_t pa_stream_get_index(Stream *s) { return s->info.index; }
int pa_stream_is_corked(Stream *s) { return s->info.corked; }

int pa_stream_connect_playback(Stream *s, const char *dev, const uint32_t *attr, int flags,
                               const Volume *vol, Stream *sync)
{
	if (s->state) return -1;
	Spec p = s->info.spec;
	s->target = pa_usec_to_bytes(250000, &p);
	if (attr && attr[1] >= pa_usec_to_bytes(20000, &p) && attr[1] <= pa_usec_to_bytes(2000000, &p))
		s->target = attr[1] / s->frame * s->frame;
	/* The client checks writable_size for zero before sending a whole
	   block. Allow the last block to cross tlength, or a small remainder
	   can keep the stream corked forever. Bound the extra space to one
	   target length and report no room until the writer catches up. */
	s->capacity = 2 * s->target;
	s->info.corked = !!(flags & 1);
	if (vol && vol->channels == p.channels) s->info.volume = *vol;
	s->queue = malloc(s->capacity);
	if (!s->queue || converter_init(&s->converter, p.rate) ||
	    snd_pcm_open(&s->pcm, "voidix", SND_PCM_STREAM_PLAYBACK, 0) < 0 ||
	    snd_pcm_set_params(s->pcm, SND_PCM_FORMAT_S32_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, OUTPUT_RATE, 0, 200000) < 0 ||
	    pthread_create(&s->writer, NULL, play, s)) {
		if (s->pcm) snd_pcm_close(s->pcm);
		s->pcm = NULL;
		s->state = 3;
		return -1;
	}
	s->state = 2; /* PA_STREAM_READY */
	if (s->notify) s->notify(s, s->user);
	return 0;
}
int pa_stream_disconnect(Stream *s)
{
	if (s->pcm) {
		pthread_mutex_lock(&s->lock);
		s->stop = 1;
		pthread_cond_signal(&s->data);
		pthread_mutex_unlock(&s->lock);
		pthread_join(s->writer, NULL);
		snd_pcm_close(s->pcm);
		s->pcm = NULL;
	}
	s->state = 4;
	return 0;
}
void pa_stream_unref(Stream *s)
{
	pa_stream_disconnect(s);
	Stream **link = &s->ctx->streams;
	while (*link != s) link = &(*link)->next;
	*link = s->next;
	pthread_cond_destroy(&s->data);
	pthread_mutex_destroy(&s->lock);
	free(s->queue);
	free(s->converter.coeff);
	free(s);
}
size_t pa_stream_writable_size(Stream *s)
{
	pthread_mutex_lock(&s->lock);
	size_t n = s->used < s->target ? s->target - s->used : 0;
	int under = s->underrun;
	s->underrun = 0;
	if (s->failed || !s->pcm) n = SIZE_MAX;
	pthread_mutex_unlock(&s->lock);
	if (under && s->underflow) s->underflow(s, s->under_user);
	return n;
}
int pa_stream_write(Stream *s, const void *data, size_t n, void (*release)(void *), int64_t offset, int seek)
{
	if (!s->pcm || !data || n % s->frame || offset || seek) return -1;
	pthread_mutex_lock(&s->lock);
	if (s->failed || s->used >= s->target || n > s->capacity - s->used) {
		pthread_mutex_unlock(&s->lock);
		return -1;
	}
	size_t tail = (s->head + s->used) % s->capacity;
	size_t first = s->capacity - tail;
	if (first > n) first = n;
	memcpy(s->queue + tail, data, first);
	memcpy(s->queue, (const uint8_t *)data + first, n - first);
	s->used += n;
	s->timing.written += n;
	int start = !s->info.corked && !s->running && n;
	if (start) s->running = 1;
	pthread_cond_signal(&s->data);
	pthread_mutex_unlock(&s->lock);
	if (release) release((void *)data);
	if (start && s->started) s->started(s, s->start_user);
	return 0;
}
void *pa_stream_cork(Stream *s, int pause, Success cb, void *u)
{
	pthread_mutex_lock(&s->lock);
	struct timeval now;
	pa_gettimeofday(&now);
	if (s->running && !s->info.corked) {
		uint64_t elapsed = pa_timeval_diff(&now, &s->timing.stamp);
		s->timing.sink_us = elapsed < s->timing.sink_us ? s->timing.sink_us - elapsed : 0;
	}
	s->timing.stamp = now;
	s->info.corked = !!pause;
	int buffered = s->used || s->timing.sink_us;
	int start = !pause && !s->running && buffered;
	s->running = !pause && buffered;
	pthread_cond_signal(&s->data);
	pthread_mutex_unlock(&s->lock);
	if (start && s->started) s->started(s, s->start_user);
	return complete(s, cb, u, 1);
}
void *pa_stream_flush(Stream *s, Success cb, void *u)
{
	if (!s->pcm) return NULL;
	pthread_mutex_lock(&s->lock);
	s->head = s->used = 0;
	s->flushing = 1;
	pthread_cond_signal(&s->data);
	while (s->flushing) pthread_cond_wait(&s->data, &s->lock);
	s->timing.read = s->timing.written;
	s->timing.since_underrun = 0;
	s->timing.sink_us = 0;
	pa_gettimeofday(&s->timing.stamp);
	int ok = !s->failed;
	pthread_mutex_unlock(&s->lock);
	return complete(s, cb, u, ok);
}
const Timing *pa_stream_get_timing_info(Stream *s)
{
	static _Thread_local Timing result;
	pthread_mutex_lock(&s->lock);
	result = s->timing;
	result.playing = s->running && !s->failed;
	pthread_mutex_unlock(&s->lock);
	struct timeval now;
	pa_gettimeofday(&now);
	uint64_t elapsed = pa_timeval_diff(&now, &result.stamp);
	if (result.playing) result.sink_us = elapsed < result.sink_us ? result.sink_us - elapsed : 0;
	result.stamp = now;
	result.synced = 1;
	return &result;
}
void *pa_stream_update_timing_info(Stream *s, Success cb, void *u) { return complete(s, cb, u, 1); }
