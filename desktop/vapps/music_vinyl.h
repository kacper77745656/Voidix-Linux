#ifndef VMUSIC_VINYL_H
#define VMUSIC_VINYL_H
#include <math.h>
#include <stdint.h>

#define VINYL_RADIANS_PER_US (2. * M_PI / 1.8e6)
#define VINYL_PIVOT_X .87
#define VINYL_PIVOT_Y -.86
#define VINYL_ARM_LENGTH 1.12

struct vinyl_clock { double time, shown; int ready; };

/* Advance by elapsed monotonic time between audio reports. Correct small
   differences gradually, and stop advancing if the output clock stalls. */
static double vinyl_position(struct vinyl_clock *clock,double now,int64_t heard,
                             int64_t duration,double tempo,int running)
{
	double target=fmax(0,(double)heard);
	double dt=now-clock->time;
	if (!running || !clock->ready || dt<0 || dt>.25) clock->shown=target;
	else if (dt>0) {
		double advance=dt*tempo*1e6;
		double error=target-clock->shown;
		double correction=fmax(-advance*.12,fmin(advance*.12,error*.08));
		double next=fmin(target+tempo*50000,clock->shown+advance+correction);
		clock->shown=fmax(clock->shown,next);
	}
	clock->time=now;
	clock->ready=running;
	if (duration>0) clock->shown=fmin(clock->shown,duration);
	return clock->shown;
}

struct vinyl_arm { double x,y; };

/* Intersect a circle centered on the spindle (the current groove) with
   the fixed-length tonearm's circle centered on its pivot. */
static struct vinyl_arm vinyl_arm_at(double fraction)
{
	double groove=.95-.59*fmax(0,fmin(1,fraction));
	double distance=hypot(VINYL_PIVOT_X,VINYL_PIVOT_Y);
	double axis=atan2(-VINYL_PIVOT_Y,-VINYL_PIVOT_X);
	double offset=acos((distance*distance+VINYL_ARM_LENGTH*VINYL_ARM_LENGTH-groove*groove)/
	                   (2*distance*VINYL_ARM_LENGTH));
	double angle=axis-offset;
	return (struct vinyl_arm){VINYL_PIVOT_X+VINYL_ARM_LENGTH*cos(angle),
	                          VINYL_PIVOT_Y+VINYL_ARM_LENGTH*sin(angle)};
}
#endif
