/* The Screen Recorder's video encoder (2026-12-19): the GPU's H.264 encoder through VA-API (libva, the driver's interface;
   the encoding is done by the graphics chip). Our code makes the buffers the compositor draws the screen into (B, G, R, X),
   has the GPU's video processor turn each picture into YUV 4:2:0 (BT.709, limited range), and gives the encoder our own
   headers (rec_h264.c). One picture is encoded while the next is drawn: rv_frame hands back the picture before.

   Quality: a constant quantiser (QP 20: screen text stays sharp), an IDR picture about every two seconds (at most 250
   pictures apart), P pictures in between. */
#ifndef REC_VIDEO_H
#define REC_VIDEO_H
#include <stddef.h>
#include <stdint.h>

#define RV_MAX_BUF 8

struct rv;
struct rv_buffer { int fd; uint32_t stride, offset; uint64_t modifier; };

/* The coded picture (NAL units with start codes), taken at t_us. */
typedef void (*rv_put)(void *ud, const uint8_t *data, size_t len, int idr, uint64_t t_us);

/* An encoder for w x h pictures at up to fps a second, with nbuf buffers to draw into (their dma-buf files in bufs: the
   caller sends them to the compositor and closes them). NULL on failure, with the reason in why. */
struct rv *rv_open(int w, int h, double fps, int nbuf, struct rv_buffer *bufs, char *why, size_t whylen);
/* Buffer `index` holds a picture taken at t_us: it is sent to the GPU, and the picture before (if any) is finished and
   handed to put. Returns the buffer that is free again (-1: none yet), -2 if the GPU failed. */
int rv_frame(struct rv *v, int index, uint64_t t_us, rv_put put, void *ud);
/* The last picture: finished and handed to put. Returns the buffer that is free again (-1: none). */
int rv_finish(struct rv *v, rv_put put, void *ud);
void rv_close(struct rv *v);
const char *rv_driver(const struct rv *v);     /* the driver's name, for the log */

#endif
