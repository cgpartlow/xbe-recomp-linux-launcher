/* Finds a file in the root of an Xbox disc image, or beside the given file. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
bool is_iso(const char *path);
/* The whole file, malloc'd; NULL if path is no Xbox disc image or has no such file. */
unsigned char *disc_read(const char *iso, const char *name, size_t *len);
