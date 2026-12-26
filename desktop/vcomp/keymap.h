#ifndef VCOMP_KEYMAP_H
#define VCOMP_KEYMAP_H
/* The text of the keyboard map (xkb_v1 format) sent to every app; the size includes the final zero byte. */
extern const char vcomp_keymap[];
extern const unsigned long vcomp_keymap_size;
/* The US map into out (vcomp_keymap_size bytes and 200 more are enough); returns its size with the final zero byte. */
unsigned long vcomp_keymap_us(char *out);
#endif
