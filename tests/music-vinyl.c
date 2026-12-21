/* The vinyl follows a sampled audio clock at the refresh rate. */
#include "music_vinyl.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
	for (int speed=50;speed<=200;speed+=50) {
		struct vinyl_clock clock={0};
		double tempo=speed*.01,previous=0;
		for (int i=0;i<=240;i++) {
			double now=i/120.;
			int64_t heard=floor(now/.08)*80000*tempo;
			double shown=vinyl_position(&clock,now,heard,3000000,tempo,1);
			assert(shown>=previous && shown<=3000000);
			assert(shown<=heard+50000*tempo+1);
			previous=shown;
		}
		/* A stalled stream can only advance a bounded distance. */
		int64_t stopped=previous;
		for (int i=241;i<=300;i++)
			assert(vinyl_position(&clock,i/120.,stopped,3000000,tempo,1)<=stopped+50000*tempo+1);
		assert(vinyl_position(&clock,3,1000000,3000000,tempo,0)==1000000);
		assert(vinyl_position(&clock,3.1,1000000,3000000,tempo,0)==1000000);
		clock.ready=0;
		assert(vinyl_position(&clock,3.2,2500000,3000000,tempo,1)==2500000);
	}
	for (int i=0;i<=100;i++) {
		double fraction=i/100.;
		struct vinyl_arm arm=vinyl_arm_at(fraction);
		assert(fabs(hypot(arm.x,arm.y)-(.95-.59*fraction))<1e-9);
		assert(fabs(hypot(arm.x-VINYL_PIVOT_X,arm.y-VINYL_PIVOT_Y)-VINYL_ARM_LENGTH)<1e-9);
	}
	puts("Vinyl clock, pause, seek and tonearm geometry passed");
}
