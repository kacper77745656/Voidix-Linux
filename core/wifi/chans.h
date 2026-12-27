/* The channels where saved networks were last heard. A search of all channels takes over 3 seconds; listening on these few
   takes about 0.2 s each and sends nothing, so that is tried first (vwifi.c, search). */
#ifndef VOIDIX_CHANS_H
#define VOIDIX_CHANS_H
#include <stdint.h>

#define CHANS_NET   4                   /* remembered for each network */
#define CHANS_QUICK 5                   /* listened to in one quick look, for all networks together */

struct chans {
	uint32_t f[CHANS_NET];          /* MHz, the best first */
	int n;
	unsigned used;                  /* the higher, the more recently this network was joined (0 = not known) */
};

/* The network was heard on these channels now, the best first: they go to the front. The older ones stay behind them as long as
   there is room: a search can miss a channel (often one shared with radar, where the card may only listen). */
void chans_learn(struct chans *c, const uint32_t *heard, int n);
/* What a quick look listens to: the channels of the network used last, then those of the one before, and so on. */
int chans_quick(const struct chans *const *c, int n, uint32_t *out, int max);
/* Good enough to join without searching all channels? Strong, and not on 2.4 GHz when the network also has a faster band. */
#define CHANS_STRONG (-72)       /* dBm: from here on 5 GHz is faster than 2.4 GHz can be */
int chans_good(const struct chans *c, uint32_t freq, int signal);

#endif
