#include "files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

uint8_t *files_read(const char *path, size_t max_bytes, size_t *size_bytes)
{
	struct stat info;
	if (stat(path, &info) != 0)
		return NULL;
	FILE *const file = fopen(path, "rb");
	if (!file)
		return NULL;
	uint8_t *bytes = NULL;
	if (fseek(file, 0, SEEK_END) == 0) {
		const long size = ftell(file);
		if (size > 0 && (size_t)size <= max_bytes && fseek(file, 0, SEEK_SET) == 0) {
			bytes = malloc((size_t)size);
			if (bytes && fread(bytes, 1, (size_t)size, file) != (size_t)size) {
				free(bytes);
				bytes = NULL;
			}
			*size_bytes = (size_t)size;
		}
	}
	fclose(file);
	return bytes;
}

bool files_keep(const char *path, const uint8_t *bytes, size_t size_bytes)
{
	char part[FILES_PATH_MAX + 8];
	if (strlen(path) >= FILES_PATH_MAX)
		return false;
	(void)snprintf(part, sizeof part, "%s.part", path);
	FILE *const file = fopen(part, "wb");
	if (!file)
		return false;
	bool kept = fwrite(bytes, 1, size_bytes, file) == size_bytes;
	kept = fclose(file) == 0 && kept;
	kept = kept && rename(part, path) == 0;
	if (!kept)
		(void)remove(part);
	return kept;
}

void files_make_folders(const char *path)
{
	char folder[FILES_PATH_MAX];
	const size_t length = strlen(path);
	if (length >= sizeof folder)
		return;
	memcpy(folder, path, length + 1);
	// Each folder from the top, the first being the one after the drive's root, then the whole path.
	char *at = strchr(folder, '/');
	at = at ? strchr(at + 1, '/') : NULL;
	for (;;) {
		if (at)
			*at = 0;
		struct stat info;
		if (stat(folder, &info) != 0)
			(void)mkdir(folder, 0777);
		if (!at)
			break;
		*at = '/';
		at = strchr(at + 1, '/');
	}
}
