// Whole files beside the .xex, for the threads that keep what they fetched. xsdk writes a line in the log for every
// open that fails and every folder made twice, so each call here asks first whether the file or folder is there.
// No xsdk call in it.

#ifndef APP_FILES_H
#define APP_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	// The longest path taken, with its end.
	FILES_PATH_MAX = 128,
};

// A whole file of 1 to max_bytes bytes, from malloc, or NULL: it isn't there, is empty or larger, or can't be read.
uint8_t *files_read(const char *path, size_t max_bytes, size_t *size_bytes);
// Writes a whole file as path with ".part" after it, then renames that to path, so a file cut short is never read
// as a whole one. False if it wasn't kept.
bool files_keep(const char *path, const uint8_t *bytes, size_t size_bytes);
// Makes a folder, and those above it below the drive's root, that aren't there yet: "game:/cache/s2/3".
void files_make_folders(const char *path);

#endif
