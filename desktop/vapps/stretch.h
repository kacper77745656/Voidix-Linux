#ifndef VOIDIX_STRETCH_H
#define VOIDIX_STRETCH_H
#ifdef __cplusplus
extern "C" {
#endif
struct stretch;
typedef int (*stretch_sink)(void *,float *,int);
typedef int (*protected_sink)(void *,const double *,int);
struct stretch *stretch_open(int channels,int rate,double speed,double pitch,int formants);
int stretch_play(struct stretch *,const float *,int,stretch_sink,void *);
int stretch_finish(struct stretch *,stretch_sink,void *);
/* Apply after effects and overlap. Drain with a null buffer at the end. */
int stretch_output(struct stretch *,const double *,int,protected_sink,void *);
int stretch_pending(const struct stretch *);
void stretch_close(struct stretch *);
#ifdef __cplusplus
}
#endif
#endif
