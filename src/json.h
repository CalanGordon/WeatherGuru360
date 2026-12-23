// Reads JSON where it lies, with no copy of it made and no tree built: a value is the place its text starts and the
// place the whole text ends. Enough for the tile sets and meshes of src/earth.c. No xsdk call in it.
#ifndef APP_JSON_H
#define APP_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
	const char *at;
	const char *end;
} Json;

// The value a text holds, past the blanks before it. `at` is `end` if the text holds none.
Json json_text(const char *text, size_t size_bytes);
// What a value is, by its first character: '{', '[', '"', 't', 'f', 'n', a digit or '-'; 0 if there is none.
char json_kind(Json value);
// The place after a value's last character, or NULL if its text is cut short or isn't JSON.
const char *json_after(Json value);
// An object's member of this name; false if the value is no object or has none.
bool json_member(Json object, const char *name, Json *value);
// An array's first element; false if the value is no array or the array is empty.
bool json_first(Json array, Json *element);
// The element after one of an array's; false after the last.
bool json_next(Json *element);
// How many elements an array has; 0 if the value is no array.
size_t json_count(Json array);
bool json_number(Json value, double *number);
// A string's characters, as many as there is room for with a 0 after them, the escapes \" \\ and \/ undone and any
// other kept as it is written. False, with an empty string, if the value is no string or doesn't fit.
bool json_string(Json value, char *text, size_t room);

#endif
