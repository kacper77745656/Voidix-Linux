#include "vbase.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
	struct vbase *db = vb_new();
	assert(db);
	struct vb_table *table = &db->t[0];
	assert(table->nf == 1);
	for (int i = 0; i < 2000; i++) assert(vb_add_record(table) >= 0);
	assert(vb_set(table, 10, 0, "hello") == 0);
	assert(vb_add_field(table, "second", VT_TEXT) == 1);
	assert(!strcmp(table->rec[10][0], "hello"));
	assert(!strcmp(table->rec[10][1], ""));
	assert(vb_set(table, 10, 1, "world") == 0);

	struct vb_field fields[2] = { table->f[1], table->f[0] };
	int original[2] = { 1, 0 };
	assert(vb_reshape(table, fields, original, 2) == 0);
	assert(!strcmp(table->rec[10][0], "world"));
	assert(!strcmp(table->rec[10][1], "hello"));

	size_t length;
	char *saved = vb_save(db, &length);
	assert(saved);
	struct vbase *loaded = vb_new();
	char error[256];
	assert(loaded);
	assert(vb_load(loaded, saved, length, error, sizeof error) == 0);
	assert(!strcmp(loaded->t[0].rec[10][0], "world"));
	vb_del_record(table, 10);
	vb_free(db);
	vb_free(loaded);
	free(saved);
	puts("database add, reshape, save, load and delete passed");
	return 0;
}
