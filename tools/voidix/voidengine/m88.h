#ifndef VOIDIX_STRETCH_H
#define VOIDIX_STRETCH_H
#ifdef __cplusplus
extern "C" {
#endif
struct stretch;
struct stretch *stretch_open(int channels,int rate,double speed,double pitch,int formants);
struct stretch *stretch_player(int channels,int rate,double speed,double pitch,int formants);
int stretch_play(struct stretch *s,const float *samples,int frames,int (*sink)(void *,float *,int),void *context);
int stretch_feed(struct stretch *s,const float *samples,int frames);
int stretch_finish(struct stretch *s,int (*sink)(void *,float *,int),void *context);
void stretch_close(struct stretch *s);
#ifdef __cplusplus
}
#endif
#endif
