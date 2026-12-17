#include "look.h"
#include "vk.h"
#include <stdio.h>

int main(int argc, char **argv)
{
	if (argc != 2) return 1;
	for (int index = 0; index < WP_COUNT; index++) {
		const char *id = look_wallpapers[index].id;
		char path[512], error[160];
		snprintf(path, sizeof path, "wallpapers/%s.png", id);
		struct vk_image *image = vk_png_load(path, error, sizeof error);
		if (!image) {
			fprintf(stderr, "%s: %s\n", path, error);
			return 1;
		}
		struct vk_image *small = vk_image_scaled(image, 304, 190);
		snprintf(path, sizeof path, "%s/%s.thumb", argv[1], id);
		if (!small || look_picture_write(path, small->pix, small->w, small->h)) return 1;
		vk_image_free(small);
		snprintf(path, sizeof path, "%s/%s", argv[1], id);
		if (look_picture_write(path, image->pix, image->w, image->h)) return 1;
		vk_image_free(image);
	}
	return 0;
}
